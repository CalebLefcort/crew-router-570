#include "reschedule.hpp"

#include <algorithm>
#include <cmath>
#include <random>
#include <stdexcept>

#include "decompose.hpp"
#include "moves.hpp"
#include "search.hpp"

namespace {

double since(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

// Takes a job out of the plan altogether (cancelled, or already done).
void drop_job(Solution& s, uint32_t job) {
    if (s.route_of[job] >= 0) throw std::logic_error("drop_job: job is still in a route");
    const int32_t pos = s.unscheduled_pos[job];
    if (pos >= 0) {
        const uint32_t last = s.unscheduled.back();
        s.unscheduled[pos] = last;
        s.unscheduled_pos[last] = pos;
        s.unscheduled.pop_back();
        s.unscheduled_pos[job] = -1;
    }
    s.route_of[job] = Solution::kOutOfScope;
}

// Takes a scheduled job out of its route; it waits in the backlog.
void take_out(const Problem& p, Solution& s, uint32_t job) {
    const uint32_t r = static_cast<uint32_t>(s.route_of[job]);
    const auto& stops = s.routes[r].stops;
    const uint32_t pos = static_cast<uint32_t>(std::find(stops.begin(), stops.end(), job) - stops.begin());
    apply_move(p, s, Move{0.0, MoveType::Remove, 0, r, pos, 0});
}

// Fills freed time on the touched routes with jobs planned for later days,
// one relocation at a time, while doing so lowers the cost. Only jobs whose
// own cost falls by moving earlier qualify, so pinned and promised jobs stay.
// The routes jobs came from are added to `touched`.
void pull_forward(const Problem& p, Solution& s, std::vector<int>& touched) {
    const std::vector<int> targets = touched;
    for (int round = 0; round < 500; ++round) {
        Move best;
        for (int r : targets) {
            if (s.route_locked[r]) continue;
            const Route& R = s.routes[r];
            const int day = s.route_day[r];
            const uint32_t m = static_cast<uint32_t>(R.stops.size());
            for (uint32_t j = 1; j < s.job_end; ++j) {
                const int32_t from = s.route_of[j];
                if (from < 0 || s.route_locked[from] || s.route_day[from] <= day || !can_do(p, j, R)) continue;
                const double gain = p.job_cost(j, day) - p.job_cost(j, s.route_day[from]);
                if (gain >= 0.0) continue;
                const Route& F = s.routes[from];
                const uint32_t k = static_cast<uint32_t>(std::find(F.stops.begin(), F.stops.end(), j) - F.stops.begin());
                const RouteEval out = eval_route(p, F, k, nullptr, 0, k + 1);
                if (!fits_shift(p, F, out.end_s)) continue;
                for (uint32_t pos = 0; pos <= m; ++pos) {
                    const RouteEval in = eval_route(p, R, pos, &j, 1, pos);
                    if (!fits_shift(p, R, in.end_s)) continue;
                    const double delta =
                        gain + s.drive_weight * ((out.drive_s - F.drive_s) + (in.drive_s - R.drive_s));
                    const Move mv{delta, MoveType::Relocate, static_cast<uint32_t>(from), k, static_cast<uint32_t>(r),
                                  pos};
                    if (better(mv, best)) best = mv;
                }
            }
        }
        if (!best.found() || best.delta > -1e-6) return;
        apply_move(p, s, best);
        if (std::find(touched.begin(), touched.end(), static_cast<int>(best.a)) == touched.end())
            touched.push_back(static_cast<int>(best.a));
    }
}

// Makes room for a job on a day in [first, last] when no single insert or
// exchange can: on the crew-day that needs the fewest jobs bumped (then the
// cheapest), takes out the stops that free the most time until the job fits.
// Only jobs that can wait are bumped: never one pinned to its day or due by
// it. Returns the route used, or -1; bumped jobs are left waiting in `bumped`.
int make_room(const Problem& p, Solution& s, uint32_t job, int first, int last, std::vector<uint32_t>& bumped) {
    int best_route = -1;
    std::vector<uint32_t> best_bumped;
    double best_cost = kNever;
    for (int day = std::max(first, 0); day <= std::min(last, p.days() - 1); ++day)
        for (int c = 0; c < p.crews(); ++c) {
            const int r = day * p.crews() + c;
            if (s.route_locked[r] || !can_do(p, job, s.routes[r])) continue;
            Route R = s.routes[r];
            std::vector<uint32_t> out;
            double drive = kNever;
            while (true) {
                for (uint32_t pos = 0; pos <= R.stops.size(); ++pos) {
                    const RouteEval e = eval_route(p, R, pos, &job, 1, pos);
                    if (fits_shift(p, R, e.end_s)) drive = std::min(drive, e.drive_s);
                }
                if (drive < kNever || R.stops.empty() || out.size() >= 8) break;
                // Prefer jobs that can wait past the plan's last day: bumping
                // them breaks no rule even if no later day has room.
                int drop = -1;
                bool drop_free = false;
                double earliest_end = kNever;
                for (uint32_t i = 0; i < R.stops.size(); ++i) {
                    const uint32_t x = R.stops[i];
                    if (p.pinned(x) >= 0 || p.deadline(x) <= day) continue;
                    const bool free = !p.must_do(x) && p.promised(x) < 0;
                    const double end = eval_route(p, R, i, nullptr, 0, i + 1).end_s;
                    if (drop < 0 || (free && !drop_free) || (free == drop_free && end < earliest_end))
                        earliest_end = end, drop = static_cast<int>(i), drop_free = free;
                }
                if (drop < 0) break;
                out.push_back(R.stops[drop]);
                R.stops.erase(R.stops.begin() + drop);
                refresh_route(p, R);
            }
            if (drive == kNever) continue;
            const double cost = p.job_cost(job, day) + p.drive_weight() * drive;
            if (best_route < 0 || out.size() < best_bumped.size() ||
                (out.size() == best_bumped.size() && cost < best_cost)) {
                best_route = r;
                best_bumped = out;
                best_cost = cost;
            }
        }
    if (best_route < 0) return -1;
    if (s.route_of[job] >= 0) take_out(p, s, job);
    for (uint32_t x : best_bumped) take_out(p, s, x);
    bumped.insert(bumped.end(), best_bumped.begin(), best_bumped.end());
    const Route& R = s.routes[best_route];
    Move m;
    for (uint32_t pos = 0; pos <= R.stops.size(); ++pos) {
        const RouteEval e = eval_route(p, R, pos, &job, 1, pos);
        if (fits_shift(p, R, e.end_s) && e.drive_s < m.delta)
            m = Move{e.drive_s, MoveType::Insert, job, static_cast<uint32_t>(best_route), pos, 0};
    }
    apply_move(p, s, m);
    return best_route;
}

// Overrun: cuts every crew's day 0 at now_s. Stops a crew has set off for are
// started; they leave the plan, and the rest of the day starts from the last
// of them when the crew is free there. The late crew drops stops it can no
// longer fit, which are returned.
std::vector<uint32_t> cut_day0(const Problem& p, Solution& s, const Event& ev,
                               std::vector<std::vector<uint32_t>>& started) {
    const int32_t late_route = s.route_of[ev.job];
    if (late_route < 0 || s.route_day[late_route] != 0) throw std::invalid_argument("the overrun job is not on day 1");
    started.assign(p.crews(), {});
    std::vector<uint32_t> displaced;
    for (int c = 0; c < p.crews(); ++c) {
        Route& R = s.routes[c];
        const size_t m = R.stops.size();
        size_t k = 0;
        while (k < m && R.leave_s[k] <= ev.now_s) ++k;
        const bool late = c == late_route;
        if (late && (k == 0 || R.stops[k - 1] != ev.job))
            throw std::invalid_argument(
                "at that time the crew is " +
                (k == 0 ? std::string("not under way yet") : "at (or driving to) job " + std::to_string(R.stops[k - 1])) +
                ", not job " + std::to_string(ev.job));
        if (k == 0) continue;  // not under way yet
        started[c].assign(R.stops.begin(), R.stops.begin() + k);

        Route rest;
        rest.stops.assign(R.stops.begin() + k, R.stops.end());
        rest.start_point = R.stops[k - 1];
        rest.end_point = R.end_point;
        rest.skills = R.skills;
        rest.latest_end_s = R.latest_end_s;
        rest.work_rate = R.work_rate;
        rest.start_s = R.leave_s[k];
        rest.lunch_done = R.break_done[k];
        if (late) {
            rest.start_s += ev.extra_s;
            if (!rest.lunch_done && p.break_len_s() > 0.0 && rest.start_s >= p.break_start_s()) {
                rest.start_s += p.break_len_s();  // the job now ends after lunch is due
                rest.lunch_done = true;
            }
        }
        refresh_route(p, rest);
        // The late crew gives up the stops whose removal saves the most time
        // until the rest of its day fits.
        while (!rest.stops.empty() && !fits_shift(p, rest, rest.end_s)) {
            uint32_t drop = 0;
            double earliest_end = kNever;
            for (uint32_t i = 0; i < rest.stops.size(); ++i) {
                const double end = eval_route(p, rest, i, nullptr, 0, i + 1).end_s;
                if (end < earliest_end) earliest_end = end, drop = i;
            }
            displaced.push_back(rest.stops[drop]);
            rest.stops.erase(rest.stops.begin() + drop);
            refresh_route(p, rest);
        }
        if (rest.stops.empty()) {  // the crew heads home; nothing else fits after a very late finish
            rest.start_s = std::min(rest.start_s, latest_end(p, rest));
            refresh_route(p, rest);
        }
        R = std::move(rest);
        for (uint32_t x : started[c]) s.route_of[x] = Solution::kOutOfScope;
    }
    for (uint32_t x : displaced) mark_unscheduled(s, x);
    refresh_totals(p, s);
    return displaced;
}

}  // namespace

std::vector<double> arrival_times(const Problem& p, const Solution& s) {
    std::vector<double> at(p.num_points(), std::nan(""));
    for (const Route& R : s.routes) {
        uint32_t prev = R.start_point;
        for (size_t k = 0; k < R.stops.size(); ++k) {
            const uint32_t x = R.stops[k];
            at[x] = R.leave_s[k] + p.travel(prev, x, R.leave_s[k]);
            prev = x;
        }
    }
    return at;
}

std::vector<Change> plan_changes(const Problem& p, const Solution& before, const Solution& after, double notice_s) {
    const std::vector<double> t0 = arrival_times(p, before), t1 = arrival_times(p, after);
    auto day_crew = [&](const Solution& s, uint32_t j) -> std::pair<int, int> {
        const int32_t r = s.route_of[j];
        if (r < 0) return {-1, -1};
        return {s.route_day[r], r % p.crews()};
    };
    std::vector<Change> out;
    for (uint32_t j = 1; j < p.job_end(); ++j) {
        if (after.route_of[j] == Solution::kOutOfScope) continue;
        const auto [d0, c0] = day_crew(before, j);
        const auto [d1, c1] = day_crew(after, j);
        const bool moved = d0 != d1 || c0 != c1;
        const bool retimed = d1 >= 0 && !moved && std::fabs(t1[j] - t0[j]) > notice_s;
        if (moved || retimed) out.push_back({j, d0, c0, d1, c1, t0[j], t1[j]});
    }
    return out;
}

RepairResult repair(const Problem& p, const Solution& plan, const Event& ev, const RepairOptions& opt,
                    std::vector<std::vector<uint32_t>>* day0_started) {
    const Clock::time_point t0 = Clock::now();
    if (plan.routes.size() != static_cast<size_t>(p.num_routes()))
        throw std::invalid_argument("repair needs a full plan");
    const bool job_event = ev.kind != EventKind::CrewOut;
    if (job_event && (ev.job == 0 || ev.job >= p.job_end())) throw std::invalid_argument("no such job");
    if (job_event && plan.route_of[ev.job] == Solution::kOutOfScope)
        throw std::invalid_argument("the job is no longer in the plan");
    if ((ev.kind == EventKind::MoveDate || ev.kind == EventKind::CrewOut) && (ev.day < 0 || ev.day >= p.days()))
        throw std::invalid_argument("that day is outside the plan");

    RepairResult res;
    res.cost_before = plan.cost();
    Solution s = plan;
    std::vector<int>& touched = res.touched_routes;
    auto touch = [&](int r) {
        if (!s.route_locked[r] && std::find(touched.begin(), touched.end(), r) == touched.end()) touched.push_back(r);
    };
    // `touched` starts as the crew-days that lost work or must be re-planned;
    // `candidates` are the crew-days that may take on the displaced jobs.
    std::vector<int> candidates;
    auto candidate = [&](int r) {
        if (!s.route_locked[r] && std::find(candidates.begin(), candidates.end(), r) == candidates.end())
            candidates.push_back(r);
    };
    std::vector<uint32_t> displaced;
    bool fill_from_backlog = true;  // offer waiting jobs for freed time

    switch (ev.kind) {
    case EventKind::Cancel:
        if (s.route_of[ev.job] >= 0) {
            touch(s.route_of[ev.job]);
            candidate(s.route_of[ev.job]);
            take_out(p, s, ev.job);
        }
        drop_job(s, ev.job);
        refresh_totals(p, s);
        break;
    case EventKind::MoveDate:
        if (p.pinned(ev.job) != ev.day) throw std::invalid_argument("pin the job to its new day in the problem first");
        if (s.route_of[ev.job] >= 0) {
            touch(s.route_of[ev.job]);  // its old crew-day gets the freed time filled
            take_out(p, s, ev.job);
        }
        displaced.push_back(ev.job);
        for (int c = 0; c < p.crews(); ++c) candidate(ev.day * p.crews() + c);
        fill_from_backlog = false;
        break;
    case EventKind::CrewOut: {
        if (ev.crew < 0 || ev.crew >= p.crews()) throw std::invalid_argument("no such crew");
        const int r = ev.day * p.crews() + ev.crew;
        Route& R = s.routes[r];
        for (uint32_t x : R.stops) displaced.push_back(x);
        R.stops.clear();
        refresh_route(p, R);
        for (uint32_t x : displaced) mark_unscheduled(s, x);
        s.route_locked[r] = 1;
        touched.push_back(r);  // emptied and locked: nothing else may change it
        refresh_totals(p, s);
        for (int c = 0; c < p.crews(); ++c) candidate(ev.day * p.crews() + c);
        fill_from_backlog = false;
        break;
    }
    case EventKind::Overrun: {
        std::vector<std::vector<uint32_t>> started;
        // Day 0 is under way: its routes may change even if they were frozen overnight.
        for (int c = 0; c < p.crews(); ++c) s.route_locked[c] = !p.route_available(c);
        displaced = cut_day0(p, s, ev, started);
        for (int c = 0; c < p.crews(); ++c)
            if (std::find(started[c].begin(), started[c].end(), ev.job) != started[c].end()) touch(c);
        if (day0_started) *day0_started = std::move(started);
        for (int c = 0; c < p.crews(); ++c) candidate(c);
        fill_from_backlog = false;  // no surprise same-day visits
        break;
    }
    case EventKind::NewJob: {
        if (s.route_of[ev.job] != -1) throw std::invalid_argument("the job is already in the plan");
        const Move m = best_insertion(p, s, ev.job);
        if (m.found()) {
            apply_move(p, s, m);
            touch(static_cast<int>(m.b));
        }
        fill_from_backlog = false;  // a quote changes one crew-day and nothing else
        break;
    }
    }
    auto waiting_jobs = [&]() {
        if (fill_from_backlog) return s.unscheduled;
        std::vector<uint32_t> w;
        for (uint32_t x : displaced)
            if (s.route_of[x] == -1) w.push_back(x);
        return w;
    };

    // 1. Place displaced jobs (after a cancellation, backlog jobs) on the
    //    candidate crew-days: inserts, and exchanges that bump a job whose
    //    lateness costs less. Crew-days that change join `touched`.
    if (!candidates.empty()) {
        Solution piece = make_piece(p, s, candidates, waiting_jobs());
        const uint32_t fill = mask_of(MoveType::Insert) | mask_of(MoveType::Exchange);
        for (Move m = best_move(p, piece, 1, fill); m.found() && m.delta < -1e-6; m = best_move(p, piece, 1, fill))
            apply_move(p, piece, m);
        for (size_t i = 0; i < candidates.size(); ++i)
            if (piece.routes[i].stops != s.routes[candidates[i]].stops) touch(candidates[i]);
        merge_pieces(p, s, {candidates}, {piece});
    }
    std::vector<uint32_t> bumped;
    if (ev.kind == EventKind::MoveDate && s.day_of_job(ev.job) != ev.day) {
        const int r = make_room(p, s, ev.job, ev.day, ev.day, bumped);
        if (r >= 0) touch(r);
    }

    // 2. Re-optimize the touched crew-days together; nothing else moves.
    if (!touched.empty() && ev.kind != EventKind::NewJob) {
        Solution piece = make_piece(p, s, touched, waiting_jobs());
        std::mt19937_64 rng(opt.seed);
        const Clock::time_point deadline = Clock::now() + std::chrono::hours(1);
        const Solution best = improve(p, piece, opt.iterations, 0.0, 1, rng, deadline);
        merge_pieces(p, s, {touched}, {best});
    }
    if (ev.kind == EventKind::Cancel || ev.kind == EventKind::MoveDate) pull_forward(p, s, touched);

    // Anything that was in the plan and no longer fits where it was goes to
    // its cheapest place anywhere (usually the next day with room). If that
    // would break its pinned day or must-do deadline, room is made for it in
    // time by bumping jobs that can wait, which then find places themselves.
    std::vector<uint32_t> homeless = displaced;
    homeless.insert(homeless.end(), bumped.begin(), bumped.end());
    for (uint32_t j = 1; j < p.job_end(); ++j)
        if (plan.route_of[j] >= 0 && s.route_of[j] == -1) homeless.push_back(j);
    int escalations = 4 * static_cast<int>(homeless.size()) + 4;
    for (size_t i = 0; i < homeless.size(); ++i) {
        const uint32_t j = homeless[i];
        if (s.route_of[j] != -1) continue;
        const Move m = best_insertion(p, s, j);
        const int day = m.found() ? s.route_day[m.b] : -1;
        const int due = p.pinned(j) >= 0 ? p.pinned(j) : p.deadline(j);
        const bool breaks_rule = due < p.days() && (day < 0 || (p.pinned(j) >= 0 ? day != due : day > due));
        if (breaks_rule && escalations-- > 0) {
            const int r = make_room(p, s, j, p.pinned(j) >= 0 ? due : 0, due, homeless);
            if (r >= 0) {
                touch(r);
                continue;
            }
        }
        if (!m.found() || m.delta >= 0.0) continue;
        apply_move(p, s, m);
        touch(static_cast<int>(m.b));
    }

    const std::string why = validate(p, s);
    if (!why.empty()) throw std::logic_error("repair produced an invalid plan: " + why);
    res.seconds = since(t0);
    res.cost_after = s.cost();
    res.changes = plan_changes(p, plan, s);
    res.plan = std::move(s);
    return res;
}
