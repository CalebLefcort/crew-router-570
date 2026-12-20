// Local repair: every event leaves a valid plan, changes only the crew-days it
// reports touching, does what the event asks, and repeats exactly.

#include <algorithm>
#include <iostream>

#include "decompose.hpp"
#include "moves.hpp"
#include "reschedule.hpp"
#include "test_worlds.hpp"

namespace {

int failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::cerr << __FILE__ << ":" << __LINE__ << ": FAILED: " #cond "\n"; \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

constexpr int kDays = 4;

Solution make_plan(const Problem& p, uint64_t seed) {
    DecompOptions d;
    d.workers = 2;
    d.max_rounds = 4;
    d.iterations_per_round = 10;
    d.time_limit_s = 60.0;
    d.seed = seed;
    return solve_decomposed(p, d).search.best;
}

// Routes the repair did not report touching must be exactly as they were.
void check_untouched(const Solution& before, const RepairResult& res, const char* what = "") {
    for (size_t r = 0; r < before.routes.size(); ++r) {
        const bool touched =
            std::find(res.touched_routes.begin(), res.touched_routes.end(), static_cast<int>(r)) !=
            res.touched_routes.end();
        if (!touched && before.routes[r].stops != res.plan.routes[r].stops) {
            std::cerr << what << ": route " << r << " changed but is not listed as touched\n";
            ++failures;
        }
    }
}

// The first day-`day` job of a route with at least `min_stops` stops.
int route_with(const Problem& p, const Solution& s, int day, size_t min_stops) {
    for (int c = 0; c < p.crews(); ++c) {
        const int r = day * p.crews() + c;
        if (s.routes[r].stops.size() >= min_stops) return r;
    }
    return -1;
}

void run_events(const World& w, uint64_t seed) {
    ObjectiveParams obj;
    obj.days = kDays;
    const Problem p(w.inst, w.matrix, obj);
    const Solution plan = make_plan(p, seed);
    CHECK(validate(p, plan).empty());
    RepairOptions opt;
    opt.seed = seed;

    // Cancel: the job leaves the plan and nothing else outside the touched days moves.
    {
        const int r = route_with(p, plan, 1, 2);
        CHECK(r >= 0);
        Event ev;
        ev.kind = EventKind::Cancel;
        ev.job = plan.routes[r].stops[0];
        const RepairResult res = repair(p, plan, ev, opt);
        CHECK(validate(p, res.plan).empty());
        CHECK(res.plan.route_of[ev.job] == Solution::kOutOfScope);
        check_untouched(plan, res, "cancel");
        for (const Change& c : res.changes) CHECK(c.job != ev.job);
        // Same inputs, same repair.
        const RepairResult again = repair(p, plan, ev, opt);
        for (size_t k = 0; k < res.plan.routes.size(); ++k) CHECK(res.plan.routes[k].stops == again.plan.routes[k].stops);
        // A cancelled job stays out through a later full re-plan.
        DecompOptions d;
        d.workers = 2;
        d.max_rounds = 2;
        d.iterations_per_round = 5;
        const Solution later = solve_decomposed(p, d, &res.plan).search.best;
        CHECK(validate(p, later).empty());
        CHECK(later.route_of[ev.job] == Solution::kOutOfScope);
    }

    // Move date: a day-3 job pinned to day 1 ends up on day 1.
    {
        const int r = route_with(p, plan, 2, 1);
        CHECK(r >= 0);
        const uint32_t job = plan.routes[r].stops[0];
        Instance inst = w.inst;
        inst.points[job].pinned_day = 0;
        const Problem moved(inst, w.matrix, obj);
        Solution before = plan;
        refresh_totals(moved, before);
        Event ev;
        ev.kind = EventKind::MoveDate;
        ev.job = job;
        ev.day = 0;
        const RepairResult res = repair(moved, before, ev, opt);
        CHECK(validate(moved, res.plan).empty());
        // On day 1, unless no day-1 crew would have room even after giving up
        // every job that can be bumped (not pinned, not due that day).
        if (res.plan.day_of_job(job) != 0)
            for (int c = 0; c < p.crews(); ++c) {
                Route R = res.plan.routes[c];
                if (res.plan.route_locked[c] || !can_do(moved, job, R)) continue;
                std::vector<uint32_t> keep;
                for (uint32_t x : R.stops)
                    if (moved.pinned(x) >= 0 || moved.deadline(x) <= 0) keep.push_back(x);
                R.stops = keep;
                refresh_route(moved, R);
                for (uint32_t pos = 0; pos <= R.stops.size(); ++pos)
                    CHECK(!fits_shift(moved, R, eval_route(moved, R, pos, &job, 1, pos).end_s));
            }
        check_untouched(plan, res, "move");
    }

    // Crew out: its day is emptied and locked; its jobs go elsewhere.
    {
        const int r = route_with(p, plan, 1, 1);
        CHECK(r >= 0);
        Event ev;
        ev.kind = EventKind::CrewOut;
        ev.crew = r % p.crews();
        ev.day = 1;
        const RepairResult res = repair(p, plan, ev, opt);
        CHECK(validate(p, res.plan).empty());
        CHECK(res.plan.routes[r].stops.empty() && res.plan.route_locked[r] == 1);
        check_untouched(plan, res, "crew-out");
        for (uint32_t x : plan.routes[r].stops) {
            const bool listed = std::any_of(res.changes.begin(), res.changes.end(),
                                            [&](const Change& c) { return c.job == x; });
            CHECK(listed);
        }
    }

    // Overrun: the crew's second day-1 job runs 90 minutes long.
    {
        const int r = route_with(p, plan, 0, 3);
        if (r >= 0) {
            const Route& R = plan.routes[r];
            Event ev;
            ev.kind = EventKind::Overrun;
            ev.job = R.stops[1];
            ev.now_s = R.leave_s[1] + 60.0;  // just after the crew set off for it
            ev.extra_s = 90.0 * 60.0;
            std::vector<std::vector<uint32_t>> started;
            const RepairResult res = repair(p, plan, ev, opt, &started);
            CHECK(validate(p, res.plan).empty());
            CHECK(started[r].size() == 2 && started[r][1] == ev.job);
            for (const auto& c : started)
                for (uint32_t x : c) CHECK(res.plan.route_of[x] == Solution::kOutOfScope);
            const Route& rest = res.plan.routes[r];
            CHECK(rest.start_point == ev.job);
            CHECK(rest.start_s >= R.leave_s[2] + ev.extra_s - 1e-6);
            // Every day-1 route loses the stops already started; beyond that,
            // only touched routes change.
            Solution cut = plan;
            for (int c = 0; c < p.crews(); ++c) {
                auto& stops = cut.routes[c].stops;
                stops.erase(stops.begin(), stops.begin() + static_cast<long>(started[c].size()));
            }
            check_untouched(cut, res, "overrun");
            // Crews the repair left alone keep their times for the rest of the day.
            for (const Change& c : res.changes)
                if (c.old_day == 0 && c.new_day == 0 && c.old_crew == c.new_crew)
                    CHECK(std::find(res.touched_routes.begin(), res.touched_routes.end(), c.old_crew) !=
                          res.touched_routes.end());
        }
    }

    // New sale: one crew-day changes at most.
    if (!plan.unscheduled.empty()) {
        Event ev;
        ev.kind = EventKind::NewJob;
        ev.job = plan.unscheduled[0];
        const RepairResult res = repair(p, plan, ev, opt);
        CHECK(validate(p, res.plan).empty());
        CHECK(res.touched_routes.size() <= 1);
        check_untouched(plan, res, "new");
    }
}

}  // namespace

int main() {
    try {
        for (uint64_t seed : {1u, 2u}) {
            run_events(make_world(150, 5, seed, 1), seed);
            run_events(make_world(150, 5, seed, 12), seed);
            run_events(make_constrained_world(150, 5, seed, 12, kDays), seed);
        }
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
    if (failures) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "all reschedule tests passed\n";
    return 0;
}
