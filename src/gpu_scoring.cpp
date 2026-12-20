// Host side of the GPU scorer (see gpu_scoring.hpp); the kernel is in
// gpu_kernels.cu.

#include "gpu_scoring.hpp"

#include <cuda_runtime_api.h>

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "gpu_kernels.cuh"

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();

void check(cudaError_t e, const char* what) {
    if (e != cudaSuccess) throw std::runtime_error(std::string("CUDA ") + what + ": " + cudaGetErrorString(e));
}

// A device buffer and its pinned host staging copy, grown as needed.
template <typename T>
struct Buffer {
    T* dev = nullptr;
    T* host = nullptr;
    size_t cap = 0;

    void reserve(size_t n) {
        if (n <= cap) return;
        release();
        cap = std::max<size_t>(n, 2 * cap);
        check(cudaMalloc(reinterpret_cast<void**>(&dev), cap * sizeof(T)), "cudaMalloc");
        check(cudaMallocHost(reinterpret_cast<void**>(&host), cap * sizeof(T)), "cudaMallocHost");
    }
    void upload(size_t n, cudaStream_t s) {
        if (n) check(cudaMemcpyAsync(dev, host, n * sizeof(T), cudaMemcpyHostToDevice, s), "upload");
    }
    void release() {
        if (dev) cudaFree(dev);
        if (host) cudaFreeHost(host);
        dev = nullptr;
        host = nullptr;
        cap = 0;
    }
    ~Buffer() { release(); }
};

template <typename T>
T* to_device(const std::vector<T>& v) {
    T* d = nullptr;
    check(cudaMalloc(reinterpret_cast<void**>(&d), v.size() * sizeof(T)), "cudaMalloc");
    check(cudaMemcpy(d, v.data(), v.size() * sizeof(T), cudaMemcpyHostToDevice), "copy");
    return d;
}

}  // namespace

bool gpu_available() {
    int n = 0;
    return cudaGetDeviceCount(&n) == cudaSuccess && n > 0;
}

struct GpuScorer::Impl {
    const Problem& p;
    GpuParams P{};
    cudaStream_t stream{};
    std::vector<void*> fixed;  // problem data on the GPU
    Buffer<int> route_off, route_day;
    Buffer<unsigned> stops, waiting, route_start_point, route_end_point, route_skills;
    Buffer<double> leave, drive_at, route_drive, route_end, route_latest, route_rate;
    Buffer<unsigned char> locked, break_done;
    Buffer<DMove> block_best;
    int blocks = 0;

    explicit Impl(const Problem& prob) : p(prob) {
        if (!gpu_available()) throw std::runtime_error("no CUDA GPU found");
        check(cudaStreamCreate(&stream), "stream");
        const unsigned n = p.num_points();
        std::vector<float> tables(p.tables(), p.tables() + static_cast<size_t>(p.slots()) * n * n);
        std::vector<double> service(n), unscheduled(n), earliest(n), latest(n);
        std::vector<int> deadline(n), promised(n), pinned(n);
        std::vector<unsigned> skills(n);
        for (unsigned j = 0; j < n; ++j) {
            service[j] = p.service(j);
            earliest[j] = p.earliest(j);
            latest[j] = p.latest(j);
            skills[j] = p.job_skills(j);
            unscheduled[j] = p.unscheduled_cost(j);
            deadline[j] = p.deadline(j);
            promised[j] = p.promised(j);
            pinned[j] = p.pinned(j);
        }
        P.tables = to_device(tables);
        P.n = n;
        P.slots = p.slots();
        P.first_mid_s = p.first_mid_s();
        P.slot_len_s = p.slot_len_s();
        P.start_s = p.start_s();
        P.end_s = p.end_s();
        P.w = p.drive_weight();
        P.lambda_s = p.lambda_s();
        P.move_promised_s = p.move_promised_s();
        P.must_do_s = Problem::kMustDoPenaltyS;
        P.break_start_s = p.break_start_s();
        P.break_len_s = p.break_len_s();
        P.simple = p.simple() ? 1 : 0;
        P.prune = p.has_windows() ? 0 : 1;
        P.service = to_device(service);
        P.earliest = to_device(earliest);
        P.latest = to_device(latest);
        P.skills = to_device(skills);
        P.unscheduled = to_device(unscheduled);
        P.deadline = to_device(deadline);
        P.promised = to_device(promised);
        P.pinned = to_device(pinned);
        fixed = {const_cast<float*>(P.tables),     const_cast<double*>(P.service),  const_cast<double*>(P.earliest),
                 const_cast<double*>(P.latest),     const_cast<unsigned*>(P.skills), const_cast<double*>(P.unscheduled),
                 const_cast<int*>(P.deadline),      const_cast<int*>(P.promised),    const_cast<int*>(P.pinned)};
    }

    ~Impl() {
        cudaStreamSynchronize(stream);
        for (void* d : fixed) cudaFree(d);
        cudaStreamDestroy(stream);
    }

    // Uploads this step's plan and starts the kernel; does not wait for it.
    void launch(const Solution& s) {
        const int R = static_cast<int>(s.routes.size()), U = static_cast<int>(s.unscheduled.size());
        size_t S = 0;
        for (const Route& r : s.routes) S += r.stops.size();
        route_off.reserve(R + 1);
        route_day.reserve(R + 1);
        stops.reserve(S + 1);
        waiting.reserve(U + 1);
        leave.reserve(S + R + 1);
        drive_at.reserve(S + R + 1);
        break_done.reserve(S + R + 1);
        route_drive.reserve(R + 1);
        route_end.reserve(R + 1);
        route_latest.reserve(R + 1);
        route_rate.reserve(R + 1);
        route_start_point.reserve(R + 1);
        route_end_point.reserve(R + 1);
        route_skills.reserve(R + 1);
        locked.reserve(R + 1);
        int off = 0;
        for (int r = 0; r < R; ++r) {
            const Route& rt = s.routes[r];
            route_off.host[r] = off;
            for (size_t k = 0; k < rt.stops.size(); ++k) stops.host[off + k] = rt.stops[k];
            for (size_t k = 0; k <= rt.stops.size(); ++k) {
                leave.host[off + r + k] = rt.leave_s[k];
                drive_at.host[off + r + k] = rt.drive_at_s[k];
                break_done.host[off + r + k] = rt.break_done[k];
            }
            route_drive.host[r] = rt.drive_s;
            route_end.host[r] = rt.end_s;
            route_latest.host[r] = latest_end(p, rt);
            route_rate.host[r] = rt.work_rate;
            route_day.host[r] = s.route_day[r];
            route_start_point.host[r] = rt.start_point;
            route_end_point.host[r] = rt.end_point;
            route_skills.host[r] = rt.skills;
            locked.host[r] = s.route_locked[r];
            off += static_cast<int>(rt.stops.size());
        }
        route_off.host[R] = off;
        for (int i = 0; i < U; ++i) waiting.host[i] = s.unscheduled[i];

        route_off.upload(R + 1, stream);
        route_day.upload(R, stream);
        stops.upload(S, stream);
        waiting.upload(U, stream);
        leave.upload(S + R, stream);
        drive_at.upload(S + R, stream);
        break_done.upload(S + R, stream);
        route_drive.upload(R, stream);
        route_end.upload(R, stream);
        route_latest.upload(R, stream);
        route_rate.upload(R, stream);
        route_start_point.upload(R, stream);
        route_end_point.upload(R, stream);
        route_skills.upload(R, stream);
        locked.upload(R, stream);

        P.R = R;
        P.U = U;
        P.route_off = route_off.dev;
        P.stops = stops.dev;
        P.leave = leave.dev;
        P.drive_at = drive_at.dev;
        P.break_done = break_done.dev;
        P.route_start_point = route_start_point.dev;
        P.route_end_point = route_end_point.dev;
        P.route_skills = route_skills.dev;
        P.route_drive = route_drive.dev;
        P.route_end = route_end.dev;
        P.route_latest = route_latest.dev;
        P.route_rate = route_rate.dev;
        P.route_day = route_day.dev;
        P.locked = locked.dev;
        P.waiting = waiting.dev;

        const long long work = static_cast<long long>(U) * R;
        blocks = static_cast<int>((work + kGpuBlock - 1) / kGpuBlock);
        if (blocks == 0) return;
        block_best.reserve(blocks);
        check(launch_score_waiting(P, blocks, block_best.dev, stream), "kernel launch");
        check(cudaMemcpyAsync(block_best.host, block_best.dev, blocks * sizeof(DMove), cudaMemcpyDeviceToHost,
                              stream),
              "download");
    }

    // Waits for the kernel and reduces the blocks' answers.
    Move finish() {
        Move m;
        if (blocks == 0) return m;
        check(cudaStreamSynchronize(stream), "kernel");
        DMove best{kInf, 0, 0, 0, 0, 0};
        for (int b = 0; b < blocks; ++b)
            if (dmove_better(block_best.host[b], best)) best = block_best.host[b];
        if (best.delta == kInf) return m;
        m.delta = best.delta;
        m.type = static_cast<MoveType>(best.type);
        m.a = static_cast<uint32_t>(best.a);
        m.b = static_cast<uint32_t>(best.b);
        m.c = static_cast<uint32_t>(best.c);
        m.d = static_cast<uint32_t>(best.d);
        return m;
    }
};

GpuScorer::GpuScorer(const Problem& p) : impl_(std::make_unique<Impl>(p)) {}
GpuScorer::~GpuScorer() = default;

Move GpuScorer::best_waiting_move(const Solution& s) {
    impl_->launch(s);
    return impl_->finish();
}

Move GpuScorer::best_move(const Solution& s, int cpu_threads) {
    impl_->launch(s);  // the GPU works on waiting jobs...
    const uint32_t others = kAllMoves & ~mask_of(MoveType::Insert) & ~mask_of(MoveType::Exchange);
    const Move cpu = ::best_move(impl_->p, s, cpu_threads, others);  // ...while the CPU does the rest
    const Move gpu = impl_->finish();
    return better(gpu, cpu) ? gpu : cpu;
}
