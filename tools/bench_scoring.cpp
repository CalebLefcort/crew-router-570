// Experiment E2: times one move-scoring step (best_move) on N OpenMP threads.
// A short search first builds a realistic mid-search plan (saved to --plan so
// later runs score the identical plan), then that plan is scored repeatedly.
// Prints one CSV row per thread count.
//
// Run one thread count per process (see scripts/exp/e2_scoring.sh): with
// OMP_WAIT_POLICY=active, idle threads of a bigger team keep spinning and
// slow down smaller teams timed later in the same process.

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>
#include <vector>

#include "args.hpp"
#include "drive_matrix.hpp"
#include "gpu_scoring.hpp"
#include "instance.hpp"
#include "moves.hpp"
#include "plan_io.hpp"
#include "problem.hpp"
#include "search.hpp"

int main(int argc, char** argv) {
    const Args args(argc, argv,
                    "usage: bench_scoring INSTANCE MATRIX [--threads 16] [--reps 20] [--warm-iters 20]\n"
                    "         [--plan FILE] [--crews N] [--days 1] [--header 1] [--gpu 0]\n"
                    "  --gpu 1      time the hybrid step: GPU insert/exchange scoring + --threads CPU threads\n"
                    "  --plan FILE  reuse the mid-search plan in FILE, or create it\n");
    std::vector<int> thread_counts;
    {
        std::stringstream ss(args.get("threads", "1,2,4,8,16"));
        std::string item;
        while (std::getline(ss, item, ',')) thread_counts.push_back(std::stoi(item));
    }
    const int reps = args.get_int("reps", 20);

    try {
        Instance inst = load_instance(args.positional(0));
        inst.crews = args.get_int("crews", inst.crews);
        const DriveMatrix matrix = load_matrix(args.positional(1));
        ObjectiveParams obj;
        obj.days = args.get_int("days", 1);
        const Problem p(inst, matrix, obj);

        const std::string plan_path = args.get("plan", "");
        Solution s;
        if (!plan_path.empty() && std::ifstream(plan_path).good()) {
            s = load_plan(p, plan_path);
            const std::string why = validate(p, s);
            if (!why.empty()) throw std::runtime_error("plan file does not fit this instance: " + why);
        } else {
            SearchOptions warm;
            warm.max_iterations = args.get_int("warm-iters", 20);
            warm.time_limit_s = 600.0;
            s = solve(p, warm).best;
            if (!plan_path.empty()) save_plan(s, plan_path);
        }
        size_t scheduled = 0;
        for (const Route& r : s.routes) scheduled += r.stops.size();

        if (args.get_int("header", 1))
            std::cout << "jobs,crews,days,tables,scheduled,waiting,table_mb,threads,reps,seconds_per_step,gpu\n";
        const double table_mb = 4.0 * matrix.slots * matrix.n * static_cast<double>(matrix.n) / 1e6;
        // With --gpu 1, a step is the GPU scoring insert/exchange moves while
        // `threads` CPU threads score the rest.
        const bool use_gpu = args.get_int("gpu", 0) != 0;
        std::unique_ptr<GpuScorer> gpu;
        if (use_gpu) gpu = std::make_unique<GpuScorer>(p);
        auto step = [&](int t) { return gpu ? gpu->best_move(s, t) : best_move(p, s, t); };
        // Thread counts are timed in turn, round after round, so drift in the
        // laptop's clock speed (turbo, power management) affects them all alike.
        // Each gets at least `reps` timings and at least 0.3 s in total; the
        // median is reported.
        const size_t k = thread_counts.size();
        std::vector<std::vector<double>> times(k);
        std::vector<double> total(k, 0.0);
        const Move reference = best_move(p, s, 1);
        for (int t : thread_counts)
            for (int w = 0; w < 3; ++w) step(t);  // warm-up: start each thread team (and the GPU)
        auto enough = [&] {
            for (size_t i = 0; i < k; ++i)
                if (static_cast<int>(times[i].size()) < reps || total[i] < 0.3) return false;
            return true;
        };
        while (!enough()) {
            for (size_t i = 0; i < k; ++i) {
                const auto t0 = std::chrono::steady_clock::now();
                const Move m = step(thread_counts[i]);
                times[i].push_back(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
                total[i] += times[i].back();
                if (m.delta != reference.delta || m.type != reference.type || m.a != reference.a ||
                    m.b != reference.b || m.c != reference.c || m.d != reference.d) {
                    std::cerr << "error: " << thread_counts[i] << " threads chose a different move\n";
                    return 1;
                }
            }
        }
        for (size_t i = 0; i < k; ++i) {
            auto& v = times[i];
            std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
            std::cout << p.job_end() - 1 << ',' << p.crews() << ',' << p.days() << ',' << matrix.slots << ','
                      << scheduled << ',' << s.unscheduled.size() << ',' << table_mb << ',' << thread_counts[i] << ','
                      << v.size() << ',' << v[v.size() / 2] << ',' << (use_gpu ? 1 : 0) << std::endl;
        }
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
