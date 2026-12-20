#pragma once

#include <memory>

#include "moves.hpp"
#include "problem.hpp"

// GPU move scoring (the project's CUDA stretch goal).
//
// Inserting or exchanging a waiting job is by far the largest group of
// candidate moves: every waiting job against every position of every route.
// The GPU scores that group, one thread per (waiting job, route) pair, with
// a shared-memory reduction per block; meanwhile the CPU scores the other
// move types (remove, relocate, swap, 2-opt) with OpenMP, and the better of
// the two answers wins. The drive-time tables are copied to the GPU once;
// each step uploads only the routes and the waiting list.
//
// The GPU uses the same double-precision formulas as the CPU (with fused
// multiply-add contraction off), so it picks a move of the same cost; when
// two moves tie within floating-point rounding it may pick the other one.
bool gpu_available();

class GpuScorer {
public:
    explicit GpuScorer(const Problem& p);  // throws if no GPU or not built with CUDA
    ~GpuScorer();
    GpuScorer(const GpuScorer&) = delete;
    GpuScorer& operator=(const GpuScorer&) = delete;

    // Best Insert or Exchange move, scored on the GPU only.
    Move best_waiting_move(const Solution& s);

    // A full step: waiting moves on the GPU while `cpu_threads` OpenMP
    // threads score the other move types; returns the better move.
    Move best_move(const Solution& s, int cpu_threads);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
