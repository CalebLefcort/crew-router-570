// The GPU scorer must agree with the CPU: along a search trajectory, with and
// without traffic, over one day and over several days with locked routes and
// promised dates, and in a world with every optional constraint (homes, skills,
// windows, lunch, days off, pinned days). Skipped (passes) when there is no GPU.

#include <cmath>
#include <iostream>
#include <random>
#include <vector>

#include "gpu_scoring.hpp"
#include "moves.hpp"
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

int compared = 0, differed = 0;

void agree(const char* what, const Move& cpu, const Move& gpu) {
    ++compared;
    CHECK(cpu.found() == gpu.found());
    if (!cpu.found() || !gpu.found()) return;
    const bool same = cpu.delta == gpu.delta && cpu.type == gpu.type && cpu.a == gpu.a && cpu.b == gpu.b &&
                      cpu.c == gpu.c && cpu.d == gpu.d;
    // Identical arithmetic should give the identical move; allow a different
    // move only if it costs the same to rounding.
    if (!same) {
        ++differed;
        std::cerr << what << ": GPU picked a different move (delta " << gpu.delta << " vs " << cpu.delta << ")\n";
        CHECK(std::fabs(cpu.delta - gpu.delta) <= 1e-6 * (1.0 + std::fabs(cpu.delta)));
    }
}

void trajectory(const World& w, int days, bool lock_day0, uint64_t seed) {
    ObjectiveParams obj;
    obj.days = days;
    const Problem p(w.inst, w.matrix, obj);
    GpuScorer gpu(p);
    Solution s = empty_solution(p);
    if (lock_day0) {  // give each of day 0's routes a job it can do, then lock them
        for (uint32_t r = 0; r < static_cast<uint32_t>(p.crews()); ++r) {
            const Move m = best_insertion(p, s, r + 1);
            if (m.found() && m.b == r) apply_move(p, s, m);
            s.route_locked[r] = 1;
        }
    }
    std::mt19937_64 rng(seed);
    const uint32_t waiting_moves = mask_of(MoveType::Insert) | mask_of(MoveType::Exchange);
    for (int step = 0; step < 120; ++step) {
        agree("waiting moves", best_move(p, s, 1, waiting_moves), gpu.best_waiting_move(s));
        const Move full = best_move(p, s, 4);
        agree("full step", full, gpu.best_move(s, 4));
        if (!full.found() || full.delta > -1e-6) perturb(p, s, rng);
        else apply_move(p, s, full);
    }
}

}  // namespace

int main() {
    if (!gpu_available()) {
        std::cout << "no GPU: GPU tests skipped\n";
        return 0;
    }
    try {
        for (uint32_t slots : {1u, 12u})
            for (uint64_t seed : {1u, 2u}) {
                trajectory(make_world(200, 10, seed, slots), 1, false, seed);
                World multi = make_world(120, 4, seed, slots);
                for (size_t j = 1; j < multi.inst.points.size(); j += 7) multi.inst.points[j].promised_day = j % 3;
                trajectory(multi, 3, true, seed);
                trajectory(make_constrained_world(120, 4, seed, slots, 3), 3, false, seed);
            }
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
    if (failures) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "all GPU tests passed: " << compared << " comparisons, " << differed << " different moves\n";
    return 0;
}
