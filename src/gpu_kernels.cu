// The GPU scoring kernel. The device functions mirror Problem::travel,
// Problem::job_cost, eval_route (with its drive_to step) and the Scorer in
// moves.cpp line for line, so the GPU and CPU compute the same numbers.

#include "gpu_kernels.cuh"

namespace {

constexpr double kTimeSlackS = 1e-6;

__device__ inline double table(const GpuParams& P, unsigned s, unsigned i, unsigned j) {
    return P.tables[(static_cast<size_t>(s) * P.n + i) * P.n + j];
}

__device__ double travel(const GpuParams& P, unsigned i, unsigned j, double t) {
    if (P.slots == 1) return table(P, 0, i, j);
    const double x = (t - P.first_mid_s) / P.slot_len_s;
    if (x <= 0.0) return table(P, 0, i, j);
    if (x >= P.slots - 1) return table(P, P.slots - 1, i, j);
    const unsigned k = static_cast<unsigned>(x);
    const double f = x - k;
    return (1.0 - f) * table(P, k, i, j) + f * table(P, k + 1, i, j);
}

__device__ double job_cost(const GpuParams& P, unsigned p, int day) {
    if (day < 0) return P.unscheduled[p];
    double c = P.lambda_s * day;
    if (P.promised[p] >= 0 && P.promised[p] != day) c += P.move_promised_s;
    if (day > P.deadline[p]) c += P.must_do_s;
    if (P.pinned[p] >= 0 && P.pinned[p] != day) c += P.must_do_s;
    return c;
}

// One stop: drive from prev (leaving at t) into x, wait for its window, work,
// take lunch if due. False if x's window closes first.
__device__ inline bool drive_to(const GpuParams& P, unsigned prev, unsigned x, double rate, double& t, double& drive,
                                unsigned char& lunch) {
    const double leg = travel(P, prev, x, t);
    drive += leg;
    const double arrive = t + leg;
    if (arrive > P.latest[x] + kTimeSlackS) return false;
    t = (arrive > P.earliest[x] ? arrive : P.earliest[x]) + P.service[x] / rate;
    if (!lunch && P.break_len_s > 0.0 && t >= P.break_start_s) {
        t += P.break_len_s;
        lunch = 1;
    }
    return true;
}

// eval_route with a one-job middle: keep stops[0 .. keep), visit u, resume at stops[resume ..].
__device__ void eval_one(const GpuParams& P, int r, unsigned keep, unsigned u, unsigned resume, double& drive_out,
                         double& end_out) {
    const double never = __longlong_as_double(0x7ff0000000000000LL);
    const int off = P.route_off[r], m = P.route_off[r + 1] - off, lo = off + r;
    unsigned prev = keep == 0 ? P.route_start_point[r] : P.stops[off + keep - 1];
    double t = P.leave[lo + keep];
    double drive = P.drive_at[lo + keep];
    unsigned char lunch = P.break_done[lo + keep];
    if (!drive_to(P, prev, u, P.route_rate[r], t, drive, lunch)) {
        drive_out = drive;
        end_out = never;
        return;
    }
    prev = u;
    if (resume < static_cast<unsigned>(m)) {
        const unsigned x = P.stops[off + resume];
        if (!drive_to(P, prev, x, P.route_rate[r], t, drive, lunch)) {
            drive_out = drive;
            end_out = never;
            return;
        }
        if (P.simple) {  // the rest of the route takes exactly as long as before
            drive_out = drive + (P.route_drive[r] - P.drive_at[lo + resume + 1]);
            end_out = t + (P.route_end[r] - P.leave[lo + resume + 1]);
            return;
        }
        prev = x;
        for (int k = resume + 1; k < m; ++k) {
            const unsigned y = P.stops[off + k];
            if (!drive_to(P, prev, y, P.route_rate[r], t, drive, lunch)) {
                drive_out = drive;
                end_out = never;
                return;
            }
            prev = y;
        }
    }
    const double home = travel(P, prev, P.route_end_point[r], t);
    drive_out = drive + home;
    end_out = t + home;
}

__device__ inline void consider(DMove& best, double delta, int type, int a, int b, int c) {
    if (delta > best.delta) return;
    const DMove m{delta, type, a, b, c, 0};
    if (dmove_better(m, best)) best = m;
}

__global__ void score_waiting(GpuParams P, DMove* block_best) {
    __shared__ DMove sh[kGpuBlock];
    DMove best{__longlong_as_double(0x7ff0000000000000LL), 0, 0, 0, 0, 0};  // +infinity
    const long long idx = static_cast<long long>(blockIdx.x) * blockDim.x + threadIdx.x;
    if (idx < static_cast<long long>(P.U) * P.R) {
        const int r = static_cast<int>(idx / P.U);  // threads of a warp share a route
        const unsigned u = P.waiting[idx % P.U];
        if (!P.locked[r] && (P.skills[u] & ~P.route_skills[r]) == 0) {
            const int off = P.route_off[r], m = P.route_off[r + 1] - off;
            const int day = P.route_day[r];
            const double su = P.service[u];
            const double in_u = job_cost(P, u, day) - job_cost(P, u, -1);
            const double latest = P.route_latest[r];
            const double spare = latest - P.route_end[r];
            const double rate = P.route_rate[r];
            double drive, end;
            if (!(P.prune && su / rate > spare + 1e-6))  // Insert (MoveType 0)
                for (int q = 0; q <= m; ++q) {
                    eval_one(P, r, q, u, q, drive, end);
                    if (end <= latest + 1e-6) consider(best, P.w * (drive - P.route_drive[r]) + in_u, 0, u, r, q);
                }
            for (int q = 0; q < m; ++q) {  // Exchange (MoveType 1)
                const unsigned x = P.stops[off + q];
                if (P.prune && (su - P.service[x]) / rate > spare + 1e-6) continue;
                eval_one(P, r, q, u, q + 1, drive, end);
                if (end <= latest + 1e-6)
                    consider(best,
                             P.w * (drive - P.route_drive[r]) + in_u + job_cost(P, x, -1) - job_cost(P, x, day), 1,
                             u, r, q);
            }
        }
    }
    sh[threadIdx.x] = best;
    __syncthreads();
    for (int stride = blockDim.x / 2; stride > 0; stride /= 2) {
        if (threadIdx.x < stride && dmove_better(sh[threadIdx.x + stride], sh[threadIdx.x]))
            sh[threadIdx.x] = sh[threadIdx.x + stride];
        __syncthreads();
    }
    if (threadIdx.x == 0) block_best[blockIdx.x] = sh[0];
}

}  // namespace

cudaError_t launch_score_waiting(const GpuParams& params, int blocks, DMove* block_best, cudaStream_t stream) {
    score_waiting<<<blocks, kGpuBlock, 0, stream>>>(params, block_best);
    return cudaGetLastError();
}
