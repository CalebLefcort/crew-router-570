// Solver checks on small random problems, with and without traffic:
//  - every move type's predicted cost change matches the real change,
//  - plans stay valid (no job twice, no crew past the end of the shift),
//  - parallel move scoring picks exactly the same moves as serial,
//  - leaving later never means arriving earlier,
//  - the search finds the optimal route on a tiny problem.

#include <algorithm>
#include <cmath>
#include <iostream>
#include <numeric>
#include <random>
#include <vector>

#include "decompose.hpp"
#include "moves.hpp"
#include "problem.hpp"
#include "search.hpp"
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

const MoveType kTypes[] = {MoveType::Insert, MoveType::Exchange, MoveType::Remove,
                           MoveType::Relocate, MoveType::Swap, MoveType::TwoOpt};

// Waiting for windows, missing them, and lunch, on hand-checked numbers.
void test_route_timing_rules() {
    World w = make_world(3, 1, 3, 1, 60, 60);
    w.inst.points[1].earliest_min = 10 * 60;  // opens at 10:00
    w.inst.points[1].latest_min = 12 * 60;
    w.inst.break_start_min = 11 * 60 + 30;
    w.inst.break_len_min = 30;
    const Problem p(w.inst, w.matrix, ObjectiveParams{});
    CHECK(!p.simple() && p.has_windows());
    Solution s = empty_solution(p);
    Route& R = s.routes[0];
    R.stops = {1, 2};
    refresh_route(p, R);
    const double arrive1 = p.start_s() + p.travel(0, 1, p.start_s());
    CHECK(arrive1 < 10 * 3600.0);
    // Waits until 10:00, works 60 minutes to 11:00 (before 11:30, so no lunch yet).
    CHECK(std::fabs(R.leave_s[1] - 11 * 3600.0) < 1e-6 && R.break_done[1] == 0);
    // Job 2 ends after 11:30, so lunch comes right after it.
    const double end2 = R.leave_s[1] + p.travel(1, 2, R.leave_s[1]) + 3600.0;
    CHECK(end2 >= 11.5 * 3600.0);
    CHECK(std::fabs(R.leave_s[2] - (end2 + 1800.0)) < 1e-6 && R.break_done[2] == 1);
    // A window that closes before the crew can get there makes the route infeasible.
    World late = w;
    late.inst.points[1].latest_min = 8 * 60;
    const Problem pl(late.inst, late.matrix, ObjectiveParams{});
    Solution sl = empty_solution(pl);
    sl.routes[0].stops = {1};
    refresh_route(pl, sl.routes[0]);
    CHECK(!fits_shift(pl, sl.routes[0], sl.routes[0].end_s));
}

void test_constrained_world(uint32_t slots) {
    int applied[6] = {0, 0, 0, 0, 0, 0};
    for (uint64_t seed = 1; seed <= 12; ++seed) {
        const int days = 3;
        const World w = make_constrained_world(40, 4, seed, slots, days);
        ObjectiveParams obj;
        obj.days = days;
        const Problem p(w.inst, w.matrix, obj);
        CHECK(p.job_end() == 41 && !p.route_available(1 * 4 + 0));
        Solution s = empty_solution(p);
        CHECK(s.route_locked[4] == 1);  // crew 0 is off on day 1
        std::mt19937_64 rng(seed), perturb_state(seed);
        for (int step = 0; step < 250; ++step) {
            const int pick = std::uniform_int_distribution<int>(0, 7)(rng);
            const uint32_t mask = pick < 6 ? mask_of(kTypes[pick]) : kAllMoves;
            const Move m = best_move(p, s, 1, mask);
            if (!m.found()) {
                if (pick == 6) perturb(p, s, perturb_state);
                continue;
            }
            const double before = s.cost();
            apply_move(p, s, m);
            ++applied[static_cast<int>(m.type)];
            CHECK(std::fabs(s.cost() - (before + m.delta)) <= 1e-6 * (1.0 + std::fabs(before)));
            const std::string why = validate(p, s);
            if (!why.empty()) {
                std::cerr << "constrained world invalid after move type " << static_cast<int>(m.type) << ": " << why << "\n";
                ++failures;
                return;
            }
        }
        CHECK(s.routes[4].stops.empty());
        // Parallel scoring still agrees with serial.
        const Move a = best_move(p, s, 1), b = best_move(p, s, 4);
        CHECK(a.delta == b.delta && a.type == b.type && a.a == b.a && a.b == b.b && a.c == b.c && a.d == b.d);
    }
    for (int t = 0; t < 6; ++t) {
        if (applied[t] == 0) std::cerr << "constrained world: move type " << t << " never applied\n";
        CHECK(applied[t] > 0);
    }
}

// With days > 1: about a fifth of the jobs carry a promised day, and day 0's
// routes each get one job and are then locked.
void test_move_deltas(uint32_t slots, int days = 1) {
    int applied[6] = {0, 0, 0, 0, 0, 0};
    for (uint64_t seed = 1; seed <= 25; ++seed) {
        World w = make_world(days > 1 ? 45 : 30, days > 1 ? 3 : 4, seed, slots);
        std::mt19937_64 rng(seed);
        if (days > 1)
            for (size_t j = 1; j < w.inst.points.size(); ++j)
                if (std::uniform_int_distribution<int>(0, 4)(rng) == 0)
                    w.inst.points[j].promised_day = std::uniform_int_distribution<int>(0, days - 1)(rng);
        ObjectiveParams obj;
        obj.days = days;
        const Problem p(w.inst, w.matrix, obj);
        Solution s = empty_solution(p);
        std::vector<std::vector<uint32_t>> frozen;
        if (days > 1) {
            for (uint32_t r = 0; r < static_cast<uint32_t>(p.crews()); ++r) {
                apply_move(p, s, Move{0.0, MoveType::Insert, r + 1, r, 0, 0});
                s.route_locked[r] = 1;
                frozen.push_back(s.routes[r].stops);
            }
            CHECK(validate(p, s).empty());
        }
        std::mt19937_64 perturb_state(seed);
        for (int step = 0; step < 300; ++step) {
            // Mostly one move type at a time, so non-improving moves get applied too.
            const int pick = std::uniform_int_distribution<int>(0, 7)(rng);
            const uint32_t mask = pick < 6 ? mask_of(kTypes[pick]) : kAllMoves;
            const Move m = best_move(p, s, 1, mask);
            if (!m.found()) {
                if (pick == 6) perturb(p, s, perturb_state);
                continue;
            }
            const double before = s.cost();
            apply_move(p, s, m);
            ++applied[static_cast<int>(m.type)];
            CHECK(std::fabs(s.cost() - (before + m.delta)) <= 1e-6 * (1.0 + std::fabs(before)));
            const std::string why = validate(p, s);
            if (!why.empty()) {
                std::cerr << "invalid after move type " << static_cast<int>(m.type) << ": " << why << "\n";
                ++failures;
                return;
            }
        }
        for (size_t r = 0; r < frozen.size(); ++r) CHECK(s.routes[r].stops == frozen[r]);  // locked days untouched
    }
    for (int t = 0; t < 6; ++t) {
        if (applied[t] == 0)
            std::cerr << "move type " << t << " was never applied (slots " << slots << ", days " << days << ")\n";
        CHECK(applied[t] > 0);
    }
}

void test_split_covers_every_route() {
    World w = make_world(10, 5, 3);
    ObjectiveParams obj;
    obj.days = 7;
    const Problem p(w.inst, w.matrix, obj);
    for (int g : {1, 2, 3, 7})
        for (int cg : {0, 2, 5})
            for (long round = 0; round < 5; ++round) {
                DecompOptions opt;
                opt.days_per_piece = g;
                opt.crews_per_piece = cg;
                std::vector<int> seen(p.num_routes(), 0);
                for (const auto& piece : split_routes(p, opt, round)) {
                    CHECK(!piece.empty());
                    for (int r : piece) ++seen[r];
                }
                CHECK(std::all_of(seen.begin(), seen.end(), [](int c) { return c == 1; }));
            }
    // The day boundaries move between consecutive rounds.
    DecompOptions two;
    CHECK(split_routes(p, two, 0).front().size() != split_routes(p, two, 1).front().size());
}

void test_decomposition() {
    World w = make_world(160, 4, 17, 12);
    ObjectiveParams obj;
    obj.days = 6;
    const Problem p(w.inst, w.matrix, obj);

    // Splitting a plan into pieces and merging them back changes nothing.
    SearchOptions quick;
    quick.max_iterations = 5;
    quick.time_limit_s = 60.0;
    const Solution plan = solve(p, quick).best;
    DecompOptions opt;
    const auto routes = split_routes(p, opt, 1);
    std::vector<Solution> pieces;
    double total = 0.0;
    for (size_t k = 0; k < routes.size(); ++k) {
        pieces.push_back(make_piece(p, plan, routes[k], k == 0 ? plan.unscheduled : std::vector<uint32_t>{}));
        CHECK(validate(p, pieces.back()).empty());
        total += pieces.back().cost();
    }
    CHECK(std::fabs(total - plan.cost()) < 1e-6 * (1.0 + plan.cost()));  // the pieces' costs add up
    Solution merged = plan;
    merge_pieces(p, merged, routes, pieces);
    CHECK(validate(p, merged).empty());
    CHECK(std::fabs(merged.cost() - plan.cost()) < 1e-6 * (1.0 + plan.cost()));

    // With a round limit the result does not depend on the number of workers.
    opt.max_rounds = 6;
    opt.iterations_per_round = 8;
    opt.time_limit_s = 120.0;
    opt.workers = 1;
    const DecompResult one = solve_decomposed(p, opt);
    opt.workers = 3;
    const DecompResult three = solve_decomposed(p, opt);
    CHECK(validate(p, one.search.best).empty());
    CHECK(one.stats.rounds == 6 && three.stats.rounds == 6);
    CHECK(one.search.best.cost() == three.search.best.cost());
    for (size_t r = 0; r < one.search.best.routes.size(); ++r)
        CHECK(one.search.best.routes[r].stops == three.search.best.routes[r].stops);
    for (size_t i = 1; i < one.search.trace.size(); ++i)
        CHECK(one.search.trace[i].cost < one.search.trace[i - 1].cost);
    CHECK(one.search.best.num_scheduled() > 0);
}

// Across days, a waiting job should land on its promised day when that is
// free, and old jobs should come before new ones.
void test_multi_day_preferences() {
    World w = make_world(60, 2, 21, 1, 30, 60);
    for (size_t j = 1; j < w.inst.points.size(); ++j) w.inst.points[j].days_waiting = 0;
    w.inst.points[5].promised_day = 3;
    w.inst.points[6].days_waiting = 25;  // must be done by day 5
    ObjectiveParams obj;
    obj.days = 8;
    const Problem p(w.inst, w.matrix, obj);
    CHECK(p.deadline(6) == 5 && p.must_do(6) && !p.must_do(7));
    SearchOptions opt;
    opt.time_limit_s = 60.0;
    opt.max_iterations = 100;
    const SearchResult res = solve(p, opt);
    CHECK(validate(p, res.best).empty());
    CHECK(res.best.day_of_job(5) == 3);
    CHECK(res.best.day_of_job(6) >= 0 && res.best.day_of_job(6) <= 5);
}

void test_parallel_scoring_matches_serial(uint32_t slots) {
    const World w = make_world(200, 10, 42, slots);
    const Problem p(w.inst, w.matrix, ObjectiveParams{});
    Solution s = empty_solution(p);
    std::mt19937_64 perturb_state(9);
    for (int step = 0; step < 150; ++step) {
        const Move serial = best_move(p, s, 1);
        for (int threads : {2, 4, 7}) {
            const Move par = best_move(p, s, threads);
            CHECK(par.found() == serial.found());
            CHECK(par.delta == serial.delta && par.type == serial.type && par.a == serial.a && par.b == serial.b &&
                  par.c == serial.c && par.d == serial.d);
        }
        if (!serial.found() || serial.delta > -1e-6) perturb(p, s, perturb_state);
        else apply_move(p, s, serial);
    }
}

void test_leaving_later_never_arrives_earlier() {
    const World w = make_world(40, 3, 5, 12);
    const Problem p(w.inst, w.matrix, ObjectiveParams{});
    std::mt19937_64 rng(1);
    std::uniform_int_distribution<uint32_t> pt(0, p.num_points() - 1);
    std::uniform_real_distribution<double> clock(6 * 3600.0, 20 * 3600.0), later(0.0, 1800.0);
    for (int k = 0; k < 20000; ++k) {
        const uint32_t i = pt(rng), j = pt(rng);
        const double t1 = clock(rng), t2 = t1 + later(rng);
        CHECK(t1 + p.travel(i, j, t1) <= t2 + p.travel(i, j, t2) + 1e-9);
    }
}

// The no-traffic shortcut in eval_route must agree with re-driving the route.
void test_route_shortcut_matches_full_drive() {
    World flat = make_world(25, 3, 77, 1);
    World same = flat;  // three identical hourly tables: time-dependent, but no real traffic
    same.matrix.slots = 3;
    same.matrix.first_slot_min = 7 * 60;
    same.matrix.slot_len_min = 60;
    same.matrix.seconds.clear();
    for (int s = 0; s < 3; ++s)
        same.matrix.seconds.insert(same.matrix.seconds.end(), flat.matrix.seconds.begin(), flat.matrix.seconds.end());
    const Problem pf(flat.inst, flat.matrix, ObjectiveParams{});
    const Problem ps(same.inst, same.matrix, ObjectiveParams{});
    CHECK(!pf.time_dependent() && ps.time_dependent());

    std::mt19937_64 rng(3);
    for (int trial = 0; trial < 2000; ++trial) {
        Route rf, rs;
        std::vector<uint32_t> jobs(25);
        std::iota(jobs.begin(), jobs.end(), 1u);
        std::shuffle(jobs.begin(), jobs.end(), rng);
        const uint32_t m = std::uniform_int_distribution<uint32_t>(0, 8)(rng);
        rf.stops.assign(jobs.begin(), jobs.begin() + m);
        rs.stops = rf.stops;
        refresh_route(pf, rf);
        refresh_route(ps, rs);
        CHECK(std::fabs(rf.drive_s - rs.drive_s) < 1e-6 && std::fabs(rf.end_s - rs.end_s) < 1e-6);

        const uint32_t keep = std::uniform_int_distribution<uint32_t>(0, m)(rng);
        const uint32_t resume = std::uniform_int_distribution<uint32_t>(keep, m)(rng);
        const uint32_t mid_len = std::uniform_int_distribution<uint32_t>(0, 3)(rng);
        const std::vector<uint32_t> middle(jobs.begin() + 10, jobs.begin() + 10 + mid_len);
        const RouteEval ef = eval_route(pf, rf, keep, middle.data(), mid_len, resume);
        const RouteEval es = eval_route(ps, rs, keep, middle.data(), mid_len, resume);
        CHECK(std::fabs(ef.drive_s - es.drive_s) < 1e-6 && std::fabs(ef.end_s - es.end_s) < 1e-6);
    }
}

void test_search_is_deterministic_across_thread_counts(uint32_t slots) {
    const World w = make_world(120, 6, 7, slots);
    const Problem p(w.inst, w.matrix, ObjectiveParams{});
    SearchOptions opt;
    opt.time_limit_s = 120.0;
    opt.max_iterations = 40;
    const SearchResult one = solve(p, opt);
    opt.eval_threads = 4;
    const SearchResult four = solve(p, opt);
    CHECK(validate(p, one.best).empty());
    CHECK(one.best.cost() == four.best.cost());
    for (size_t r = 0; r < one.best.routes.size(); ++r) CHECK(one.best.routes[r].stops == four.best.routes[r].stops);
}

void test_finds_optimal_single_route() {
    // Six short jobs, one crew, plenty of time, every job mandatory: the best
    // plan is the shortest yard-to-yard tour.
    for (uint64_t seed = 1; seed <= 5; ++seed) {
        const World w = make_world(6, 1, seed, 1, 10, 10);
        ObjectiveParams obj;
        obj.must_do_days = 0;
        const Problem p(w.inst, w.matrix, obj);

        std::vector<uint32_t> order(6);
        std::iota(order.begin(), order.end(), 1u);
        double optimum = 1e300;
        do {
            Route r;
            r.stops = order;
            refresh_route(p, r);
            optimum = std::min(optimum, r.drive_s);
        } while (std::next_permutation(order.begin(), order.end()));

        SearchOptions opt;
        opt.time_limit_s = 60.0;
        opt.max_iterations = 200;
        opt.seed = seed;
        const SearchResult res = solve(p, opt);
        CHECK(res.best.num_scheduled() == 6);
        CHECK(std::fabs(res.best.drive_s - optimum) < 1e-6);
    }
}

void test_islands() {
    const World w = make_world(150, 8, 11, 12);
    const Problem p(w.inst, w.matrix, ObjectiveParams{});
    for (bool share : {true, false}) {
        SearchOptions opt;
        opt.islands = 4;
        opt.share_best = share;
        opt.share_every = 5;
        opt.time_limit_s = 60.0;
        opt.max_iterations = 30;
        const SearchResult res = solve(p, opt);
        CHECK(validate(p, res.best).empty());
        CHECK(res.iterations == 4 * 30);
        CHECK(!res.trace.empty());
        for (size_t i = 1; i < res.trace.size(); ++i) CHECK(res.trace[i].cost < res.trace[i - 1].cost);
        CHECK(res.trace.back().cost == res.best.cost());
    }
}

}  // namespace

int main() {
    for (uint32_t slots : {1u, 12u}) {
        test_move_deltas(slots);
        test_move_deltas(slots, 4);
        test_parallel_scoring_matches_serial(slots);
        test_search_is_deterministic_across_thread_counts(slots);
    }
    test_route_timing_rules();
    for (uint32_t slots : {1u, 12u}) test_constrained_world(slots);
    test_multi_day_preferences();
    test_split_covers_every_route();
    test_decomposition();
    test_leaving_later_never_arrives_earlier();
    test_route_shortcut_matches_full_drive();
    test_finds_optimal_single_route();
    test_islands();
    if (failures) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "all solver tests passed\n";
    return 0;
}
