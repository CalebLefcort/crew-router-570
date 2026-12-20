#include "moves.hpp"

#include <algorithm>
#include <tuple>
#include <vector>

namespace {

// The work is split into items: one per waiting job (inserting or exchanging
// it) and one per scheduled job (removing, relocating, swapping it, or
// reversing a stretch of its route that starts at it). Items are independent,
// so a thread team can score them in any order.
//
// Every candidate is priced by eval_route, which re-drives the changed part of
// the route. With traffic, a change early in the day shifts every later
// departure into different traffic, so the rest of the route is re-driven too.
// A move that changes which day a job is done on also changes its job_cost.
// Locked routes are never touched: their jobs stay put and nothing is added.
class Scorer {
public:
    Scorer(const Problem& p, const Solution& s, uint32_t allowed)
        : p_(p), s_(s), allowed_(allowed), w_(p.drive_weight()), prune_(!p.has_windows()) {
        for (uint32_t r = 0; r < s.routes.size(); ++r)
            if (!s.route_locked[r])
                for (uint32_t i = 0; i < s.routes[r].stops.size(); ++i) slots_.push_back({r, i});
    }

    int64_t num_items() const { return static_cast<int64_t>(s_.unscheduled.size() + slots_.size()); }

    void score_item(int64_t item, Move& best) const {
        const int64_t waiting = static_cast<int64_t>(s_.unscheduled.size());
        if (item < waiting) score_waiting(s_.unscheduled[item], best);
        else score_scheduled(slots_[item - waiting].route, slots_[item - waiting].pos, best);
    }

    void score_one_waiting(uint32_t job, Move& best) const { score_waiting(job, best); }

private:
    struct Slot {
        uint32_t route, pos;
    };

    bool allows(MoveType t) const { return allowed_ & mask_of(t); }
    bool locked(uint32_t r) const { return s_.route_locked[r]; }

    // job_cost of `job` if it were in route r (-1: left out of the plan).
    double cost_in(uint32_t job, int64_t r) const { return p_.job_cost(job, r >= 0 ? s_.route_day[r] : -1); }

    // Time left before the crew must be back, once the route's current day is done.
    double spare(const Route& R) const { return latest_end(p_, R) - R.end_s; }
    // Shortcut: adding `extra` seconds of work cannot fit. Only safe when no
    // stop has an appointment window, since waiting time can absorb new work.
    // `extra` is in standard job time; the route works at its own rate.
    bool too_long(double extra, const Route& R) const { return prune_ && extra / R.work_rate > spare(R) + 1e-6; }

    static void consider(Move& best, double delta, MoveType t, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
        if (delta > best.delta) return;
        const Move m{delta, t, a, b, c, d};
        if (better(m, best)) best = m;
    }

    void score_waiting(uint32_t u, Move& best) const {
        if (!allows(MoveType::Insert) && !allows(MoveType::Exchange)) return;
        const double su = p_.service(u), out_u = cost_in(u, -1);
        for (uint32_t r = 0; r < s_.routes.size(); ++r) {
            const Route& R = s_.routes[r];
            if (locked(r) || !can_do(p_, u, R)) continue;
            const uint32_t m = static_cast<uint32_t>(R.stops.size());
            const double in_u = cost_in(u, r) - out_u;  // job-cost change of doing u in route r
            if (allows(MoveType::Insert) && !too_long(su, R))
                for (uint32_t q = 0; q <= m; ++q) {
                    const RouteEval e = eval_route(p_, R, q, &u, 1, q);
                    if (fits_shift(p_, R, e.end_s))
                        consider(best, w_ * (e.drive_s - R.drive_s) + in_u, MoveType::Insert, u, r, q, 0);
                }
            if (allows(MoveType::Exchange))
                for (uint32_t q = 0; q < m; ++q) {
                    const uint32_t x = R.stops[q];
                    if (too_long(su - p_.service(x), R)) continue;
                    const RouteEval e = eval_route(p_, R, q, &u, 1, q + 1);
                    if (fits_shift(p_, R, e.end_s))
                        consider(best, w_ * (e.drive_s - R.drive_s) + in_u + cost_in(x, -1) - cost_in(x, r),
                                 MoveType::Exchange, u, r, q, 0);
                }
        }
    }

    void score_scheduled(uint32_t r, uint32_t i, Move& best) const {
        const Route& R = s_.routes[r];
        const uint32_t m = static_cast<uint32_t>(R.stops.size());
        const uint32_t x = R.stops[i];
        const double sx = p_.service(x);
        // The route with x taken out. Removing a stop never makes a day longer
        // than the shift allows... except with traffic, so check it anyway.
        const RouteEval without = eval_route(p_, R, i, nullptr, 0, i + 1);
        const double cut = without.drive_s - R.drive_s;

        const double here_x = cost_in(x, r);
        if (allows(MoveType::Remove) && fits_shift(p_, R, without.end_s))
            consider(best, w_ * cut + cost_in(x, -1) - here_x, MoveType::Remove, 0, r, i, 0);

        std::vector<uint32_t> buf;
        buf.reserve(m + 1);

        if (allows(MoveType::Relocate)) {
            if (fits_shift(p_, R, without.end_s))
                for (uint32_t r2 = 0; r2 < s_.routes.size(); ++r2) {
                    if (r2 == r || locked(r2)) continue;
                    const Route& R2 = s_.routes[r2];
                    if (!can_do(p_, x, R2) || too_long(sx, R2)) continue;
                    const double day_change = cost_in(x, r2) - here_x;
                    for (uint32_t q = 0; q <= R2.stops.size(); ++q) {
                        const RouteEval e = eval_route(p_, R2, q, &x, 1, q);
                        if (fits_shift(p_, R2, e.end_s))
                            consider(best, w_ * (cut + e.drive_s - R2.drive_s) + day_change, MoveType::Relocate, r,
                                     i, r2, q);
                    }
                }
            // Within the route: q is a position in the route with x taken out.
            for (uint32_t q = 0; q < m; ++q) {
                if (q == i) continue;  // puts x back where it was
                buf.clear();
                RouteEval e;
                if (q < i) {  // ... stops[q-1], x, stops[q .. i-1], stops[i+1] ...
                    buf.push_back(x);
                    buf.insert(buf.end(), R.stops.begin() + q, R.stops.begin() + i);
                    e = eval_route(p_, R, q, buf.data(), static_cast<uint32_t>(buf.size()), i + 1);
                } else {  // ... stops[i-1], stops[i+1 .. q], x, stops[q+1] ...
                    buf.insert(buf.end(), R.stops.begin() + i + 1, R.stops.begin() + q + 1);
                    buf.push_back(x);
                    e = eval_route(p_, R, i, buf.data(), static_cast<uint32_t>(buf.size()), q + 1);
                }
                if (fits_shift(p_, R, e.end_s)) consider(best, w_ * (e.drive_s - R.drive_s), MoveType::Relocate, r, i, r, q);
            }
        }

        if (allows(MoveType::Swap))
            for (uint32_t r2 = r + 1; r2 < s_.routes.size(); ++r2) {
                if (locked(r2)) continue;
                const Route& R2 = s_.routes[r2];
                if (!can_do(p_, x, R2)) continue;
                const double x_moves = cost_in(x, r2) - here_x;
                for (uint32_t j = 0; j < R2.stops.size(); ++j) {
                    const uint32_t y = R2.stops[j];
                    const double sy = p_.service(y);
                    if (!can_do(p_, y, R) || too_long(sy - sx, R) || too_long(sx - sy, R2)) continue;
                    const RouteEval e1 = eval_route(p_, R, i, &y, 1, i + 1);
                    if (!fits_shift(p_, R, e1.end_s)) continue;
                    const RouteEval e2 = eval_route(p_, R2, j, &x, 1, j + 1);
                    if (!fits_shift(p_, R2, e2.end_s)) continue;
                    consider(best,
                             w_ * (e1.drive_s - R.drive_s + e2.drive_s - R2.drive_s) + x_moves + cost_in(y, r) -
                                 cost_in(y, r2),
                             MoveType::Swap, r, i, r2, j);
                }
            }

        if (allows(MoveType::TwoOpt)) {
            buf.assign(1, x);  // stops[i .. j] reversed, built up one stop at a time
            for (uint32_t j = i + 1; j < m; ++j) {
                buf.insert(buf.begin(), R.stops[j]);
                const RouteEval e = eval_route(p_, R, i, buf.data(), static_cast<uint32_t>(buf.size()), j + 1);
                if (fits_shift(p_, R, e.end_s)) consider(best, w_ * (e.drive_s - R.drive_s), MoveType::TwoOpt, r, i, j, 0);
            }
        }
    }

    const Problem& p_;
    const Solution& s_;
    uint32_t allowed_;
    double w_;
    bool prune_;
    std::vector<Slot> slots_;
};

}  // namespace

bool better(const Move& x, const Move& y) {
    if (x.delta != y.delta) return x.delta < y.delta;
    return std::make_tuple(x.type, x.a, x.b, x.c, x.d) < std::make_tuple(y.type, y.a, y.b, y.c, y.d);
}

Move best_move(const Problem& p, const Solution& s, int threads, uint32_t allowed) {
    const Scorer scorer(p, s, allowed);
    const int64_t items = scorer.num_items();
    Move best;
    if (threads <= 1) {
        for (int64_t k = 0; k < items; ++k) scorer.score_item(k, best);
        return best;
    }
#pragma omp parallel num_threads(threads)
    {
        Move local;
#pragma omp for schedule(dynamic, 8) nowait
        for (int64_t k = 0; k < items; ++k) scorer.score_item(k, local);
#pragma omp critical(crew_router_best_move)
        if (better(local, best)) best = local;
    }
    return best;
}

Move best_insertion(const Problem& p, const Solution& s, uint32_t job) {
    Move best;
    if (s.route_of[job] != -1) return best;  // already scheduled, or not in this plan
    Scorer(p, s, mask_of(MoveType::Insert)).score_one_waiting(job, best);
    return best;
}

void apply_move(const Problem& p, Solution& s, const Move& m) {
    switch (m.type) {
        case MoveType::Insert: {
            Route& R = s.routes[m.b];
            R.stops.insert(R.stops.begin() + m.c, m.a);
            mark_scheduled(s, m.a, m.b);
            refresh_route(p, R);
            break;
        }
        case MoveType::Exchange: {
            Route& R = s.routes[m.b];
            const uint32_t x = R.stops[m.c];
            R.stops[m.c] = m.a;
            mark_scheduled(s, m.a, m.b);
            mark_unscheduled(s, x);
            refresh_route(p, R);
            break;
        }
        case MoveType::Remove: {
            Route& R = s.routes[m.b];
            const uint32_t x = R.stops[m.c];
            R.stops.erase(R.stops.begin() + m.c);
            mark_unscheduled(s, x);
            refresh_route(p, R);
            break;
        }
        case MoveType::Relocate: {
            Route& from = s.routes[m.a];
            const uint32_t x = from.stops[m.b];
            from.stops.erase(from.stops.begin() + m.b);
            Route& to = s.routes[m.c];
            to.stops.insert(to.stops.begin() + m.d, x);
            s.route_of[x] = static_cast<int32_t>(m.c);
            refresh_route(p, from);
            if (m.c != m.a) refresh_route(p, to);
            break;
        }
        case MoveType::Swap: {
            Route& R1 = s.routes[m.a];
            Route& R2 = s.routes[m.c];
            std::swap(R1.stops[m.b], R2.stops[m.d]);
            s.route_of[R1.stops[m.b]] = static_cast<int32_t>(m.a);
            s.route_of[R2.stops[m.d]] = static_cast<int32_t>(m.c);
            refresh_route(p, R1);
            refresh_route(p, R2);
            break;
        }
        case MoveType::TwoOpt: {
            Route& R = s.routes[m.a];
            std::reverse(R.stops.begin() + m.b, R.stops.begin() + m.c + 1);
            refresh_route(p, R);
            break;
        }
    }
    refresh_totals(p, s);
}
