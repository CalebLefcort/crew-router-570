#pragma once

#include <cstdint>
#include <vector>

#include "problem.hpp"
#include "search.hpp"

// Multi-week planning by decomposition: the plan's crew-days are split into
// pieces, every piece is improved by its own worker thread with nothing
// shared, and a barrier ends each round. The main thread then merges the
// pieces and re-splits with the boundaries shifted, so jobs can cross between
// neighboring days (and crew groups) that were in different pieces before.
//
// Each piece gets its own random stream seeded by (seed, round, piece), so
// with a round limit the result is the same for any number of workers.
struct DecompOptions {
    int workers = 8;               // Pthreads, including the main thread
    int days_per_piece = 2;
    int crews_per_piece = 0;       // 0 = every crew in one group
    long iterations_per_round = 30;  // per piece
    long max_rounds = -1;          // -1 = run until the time limit
    double time_limit_s = 60.0;
    uint64_t seed = 1;
    double temp_start = 30.0;      // annealing, work-minutes (see SearchOptions)
    double temp_end = 0.3;

    // Load balancing. Pieces differ a lot in size, so with a fixed budget the
    // big ones finish last while the other workers wait at the barrier.
    bool largest_first = true;     // hand out pieces in order of estimated work
    bool balance_budget = true;    // scale each piece's iterations so pieces take about equally long
};

struct DecompStats {
    long rounds = 0;
    long pieces = 0;          // summed over rounds
    double serial_s = 0.0;    // main thread splitting and merging between barriers
    double parallel_s = 0.0;  // wall time between the barriers
    double busy_s = 0.0;      // worker time spent improving pieces, summed over workers
};

struct DecompResult {
    SearchResult search;
    DecompStats stats;
};

// Starts from `start` when given (for example yesterday's plan, with locked
// routes kept as they are), otherwise from an empty plan.
DecompResult solve_decomposed(const Problem& p, const DecompOptions& opt, const Solution* start = nullptr);

// Rough cost of one search iteration on a piece: every in-scope job is scored
// against every place it could go.
double piece_work(const Solution& piece);

// One round's pieces: each is a list of route indices of the full plan.
std::vector<std::vector<int>> split_routes(const Problem& p, const DecompOptions& opt, long round);

// A piece of `full` holding `routes` and the waiting jobs in `waiting`; every
// other job is out of scope.
Solution make_piece(const Problem& p, const Solution& full, const std::vector<int>& routes,
                    const std::vector<uint32_t>& waiting);

// Writes pieces back into `full` (routes listed as in split_routes) and
// rebuilds its bookkeeping. Jobs not in any piece route end up waiting.
void merge_pieces(const Problem& p, Solution& full, const std::vector<std::vector<int>>& routes,
                  const std::vector<Solution>& pieces);
