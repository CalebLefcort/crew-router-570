#pragma once

// Plain data shared by the GPU kernel (gpu_kernels.cu, compiled by nvcc) and
// its C++ host code (gpu_scoring.cpp, compiled by g++). No C++ standard
// library here: nvcc 11.5 cannot parse GCC 11's <functional>.

#include <cuda_runtime_api.h>

#ifdef __CUDACC__
#define CR_HOST_DEVICE __host__ __device__
#else
#define CR_HOST_DEVICE
#endif

struct DMove {
    double delta;
    int type, a, b, c, d;
};

CR_HOST_DEVICE inline bool dmove_better(const DMove& x, const DMove& y) {
    if (x.delta != y.delta) return x.delta < y.delta;
    if (x.type != y.type) return x.type < y.type;
    if (x.a != y.a) return x.a < y.a;
    if (x.b != y.b) return x.b < y.b;
    if (x.c != y.c) return x.c < y.c;
    return x.d < y.d;
}

// Everything the kernel reads: the problem (fixed) and this step's plan.
struct GpuParams {
    // problem
    const float* tables;
    unsigned n, slots;
    double first_mid_s, slot_len_s, start_s, end_s, w, lambda_s, move_promised_s, must_do_s;
    double break_start_s, break_len_s;
    int simple;   // Problem::simple(): no traffic, windows or lunch
    int prune;    // !Problem::has_windows(): the "does it fit at all" shortcut is safe
    const double* service;
    const double* earliest;
    const double* latest;
    const unsigned* skills;
    const double* unscheduled;
    const int* deadline;
    const int* promised;
    const int* pinned;
    // this step
    int R, U;
    const int* route_off;      // R + 1: route r's stops are stops[route_off[r] .. route_off[r + 1])
    const unsigned* stops;
    const double* leave;       // route r's leave_s[k] is leave[route_off[r] + r + k]
    const double* drive_at;    // same layout
    const unsigned char* break_done;  // same layout
    const double* route_drive;
    const double* route_end;
    const double* route_latest;  // when route r's crew must be back
    const double* route_rate;    // jobs take service / rate on route r
    const int* route_day;
    const unsigned* route_start_point;
    const unsigned* route_end_point;
    const unsigned* route_skills;
    const unsigned char* locked;
    const unsigned* waiting;
};

constexpr int kGpuBlock = 256;

// Scores every Insert and Exchange of every waiting job, one thread per
// (waiting job, route); writes each block's best move to block_best.
cudaError_t launch_score_waiting(const GpuParams& params, int blocks, DMove* block_best, cudaStream_t stream);
