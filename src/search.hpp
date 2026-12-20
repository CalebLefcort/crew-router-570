#pragma once

#include <chrono>
#include <cstdint>
#include <random>
#include <vector>

#include "problem.hpp"

using Clock = std::chrono::steady_clock;

struct SearchOptions {
    int islands = 1;            // searches running at once, one Pthread each
    int eval_threads = 1;       // OpenMP threads scoring moves inside each search
    bool share_best = true;     // islands adopt a better plan found by another island
    int share_every = 50;       // iterations between looks at the shared best
    double time_limit_s = 10.0;
    long max_iterations = -1;   // per island; -1 means run until the time limit
    uint64_t seed = 1;

    // Simulated-annealing acceptance: a plan worse by d work-minutes is kept
    // with probability exp(-d / temperature). The temperature falls from
    // temp_start to temp_end over the run (by iteration count when
    // max_iterations is set, otherwise by time). temp_start = 0 keeps only
    // plans at least as good as the current one.
    // Defaults from scripts/tune_temp.sh on the 1,000-job Seattle instance
    // (one seed; 30 edged out 0, 3 and 10).
    double temp_start = 30.0;   // work-minutes
    double temp_end = 0.3;      // work-minutes
    // After this many iterations without a new best, go back to the best plan.
    long restart_after = 1000;
    // Score insert/exchange moves on the GPU while eval_threads CPU threads
    // score the rest (see gpu_scoring.hpp). Each island gets its own scorer.
    bool use_gpu = false;
};

class GpuScorer;

struct TracePoint {
    double seconds;  // since the search started
    double cost;     // best cost found by any island so far
};

struct SearchResult {
    Solution best;
    std::vector<TracePoint> trace;
    long iterations = 0;  // summed over islands
    double seconds = 0.0;
};

// Applies the best move until none improves the cost or the deadline passes.
// Returns the number of moves applied. With a GPU scorer, each step is scored
// by the GPU and `threads` CPU threads together.
long local_search(const Problem& p, Solution& s, int threads, Clock::time_point deadline, GpuScorer* gpu = nullptr);

// Takes some scheduled jobs back out so the next local search can rebuild
// that part of the plan differently: usually a cluster of nearby jobs,
// sometimes jobs picked at random, occasionally one crew's whole day.
void perturb(const Problem& p, Solution& s, std::mt19937_64& rng);

// Iterated local search with simulated-annealing acceptance, run as one or
// more cooperating islands.
SearchResult solve(const Problem& p, const SearchOptions& opt);

// Runs `iterations` rounds of perturb + local search from `current` at a fixed
// annealing temperature (work-minutes; 0 = keep only improvements), on a full
// plan or on one piece of a plan. `current` ends wherever the walk ended;
// returns the best plan seen, which is never worse than the starting one.
// Stops early at the deadline. Single-threaded unless eval_threads > 1.
Solution improve(const Problem& p, Solution& current, long iterations, double temperature_min, int eval_threads,
                 std::mt19937_64& rng, Clock::time_point deadline);

// The annealing temperature (work-minutes) a fraction f of the way through a run.
double temperature_at(const SearchOptions& opt, double f);
