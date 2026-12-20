#include "search.hpp"

#include <pthread.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include <memory>

#include "gpu_scoring.hpp"
#include "moves.hpp"

namespace {

constexpr double kImprovement = 1e-6;  // seconds; smaller changes count as ties

double elapsed(Clock::time_point start) { return std::chrono::duration<double>(Clock::now() - start).count(); }

// The best plan any island has found, guarded by a mutex.
struct SharedBest {
    pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    Solution best;
    bool has_best = false;
    std::vector<TracePoint> trace;
    long iterations = 0;
};

struct Island {
    const Problem* problem;
    const SearchOptions* opt;
    SharedBest* shared;
    Clock::time_point start;
    Clock::time_point deadline;
    uint64_t seed;
};

// Offers a plan to the shared best; returns true if it was taken.
bool publish(SharedBest& sh, const Solution& s, Clock::time_point start) {
    pthread_mutex_lock(&sh.lock);
    const bool taken = !sh.has_best || s.cost() < sh.best.cost() - kImprovement;
    if (taken) {
        sh.best = s;
        sh.has_best = true;
        sh.trace.push_back({elapsed(start), s.cost()});
    }
    pthread_mutex_unlock(&sh.lock);
    return taken;
}

// How far through the run we are, 0 to 1.
double progress(const Island& isl, long it) {
    const SearchOptions& opt = *isl.opt;
    if (opt.max_iterations > 0) return std::min(1.0, static_cast<double>(it) / opt.max_iterations);
    return opt.time_limit_s > 0.0 ? std::min(1.0, elapsed(isl.start) / opt.time_limit_s) : 1.0;
}

// Temperature in cost units (seconds), falling geometrically.
double temperature(const SearchOptions& opt, double f) { return 60.0 * temperature_at(opt, f); }

void* run_island(void* arg) {
    const Island& isl = *static_cast<Island*>(arg);
    const Problem& p = *isl.problem;
    const SearchOptions& opt = *isl.opt;
    std::mt19937_64 rng(isl.seed);
    std::uniform_real_distribution<double> coin(0.0, 1.0);
    std::unique_ptr<GpuScorer> gpu;
    if (opt.use_gpu) gpu = std::make_unique<GpuScorer>(p);

    Solution current = empty_solution(p);
    local_search(p, current, opt.eval_threads, isl.deadline, gpu.get());
    Solution best = current;
    publish(*isl.shared, best, isl.start);

    long it = 0, last_new_best = 0;
    while (Clock::now() < isl.deadline && (opt.max_iterations < 0 || it < opt.max_iterations)) {
        Solution candidate = current;
        perturb(p, candidate, rng);
        local_search(p, candidate, opt.eval_threads, isl.deadline, gpu.get());
        ++it;

        const double worse = candidate.cost() - current.cost();
        const double temp = temperature(opt, progress(isl, it));
        if (worse <= kImprovement || (temp > 0.0 && coin(rng) < std::exp(-worse / temp)))
            current = std::move(candidate);

        if (current.cost() < best.cost() - kImprovement) {
            best = current;
            last_new_best = it;
            publish(*isl.shared, best, isl.start);
        } else if (it - last_new_best >= opt.restart_after) {
            current = best;  // wandered too long without progress
            last_new_best = it;
        }

        if (opt.share_best && it % opt.share_every == 0) {
            pthread_mutex_lock(&isl.shared->lock);
            if (isl.shared->best.cost() < best.cost() - kImprovement) {
                best = isl.shared->best;
                current = best;
                last_new_best = it;
            }
            pthread_mutex_unlock(&isl.shared->lock);
        }
    }

    pthread_mutex_lock(&isl.shared->lock);
    isl.shared->iterations += it;
    pthread_mutex_unlock(&isl.shared->lock);
    return nullptr;
}

void remove_job(const Problem& p, Solution& s, uint32_t job) {
    const uint32_t r = static_cast<uint32_t>(s.route_of[job]);
    const auto& stops = s.routes[r].stops;
    const uint32_t pos = static_cast<uint32_t>(std::find(stops.begin(), stops.end(), job) - stops.begin());
    apply_move(p, s, Move{0.0, MoveType::Remove, 0, r, pos, 0});
}

}  // namespace

double temperature_at(const SearchOptions& opt, double f) {
    if (opt.temp_start <= 0.0) return 0.0;
    const double end = std::max(opt.temp_end, 1e-9);
    return opt.temp_start * std::pow(end / opt.temp_start, f);
}

Solution improve(const Problem& p, Solution& current, long iterations, double temperature_min, int eval_threads,
                 std::mt19937_64& rng, Clock::time_point deadline) {
    std::uniform_real_distribution<double> coin(0.0, 1.0);
    const double temp = 60.0 * temperature_min;
    local_search(p, current, eval_threads, deadline);
    Solution best = current;
    for (long it = 0; it < iterations && Clock::now() < deadline; ++it) {
        Solution candidate = current;
        perturb(p, candidate, rng);
        local_search(p, candidate, eval_threads, deadline);
        const double worse = candidate.cost() - current.cost();
        if (worse <= kImprovement || (temp > 0.0 && coin(rng) < std::exp(-worse / temp)))
            current = std::move(candidate);
        if (current.cost() < best.cost() - kImprovement) best = current;
    }
    return best;
}

long local_search(const Problem& p, Solution& s, int threads, Clock::time_point deadline, GpuScorer* gpu) {
    long moves = 0;
    while (Clock::now() < deadline) {
        const Move m = gpu ? gpu->best_move(s, threads) : best_move(p, s, threads);
        if (!m.found() || m.delta > -kImprovement) break;
        apply_move(p, s, m);
        ++moves;
    }
    return moves;
}

void perturb(const Problem& p, Solution& s, std::mt19937_64& rng) {
    std::vector<uint32_t> scheduled;  // jobs in routes that are not locked
    for (uint32_t r = 0; r < s.routes.size(); ++r)
        if (!s.route_locked[r]) scheduled.insert(scheduled.end(), s.routes[r].stops.begin(), s.routes[r].stops.end());
    if (scheduled.empty()) return;

    const double kind = std::uniform_real_distribution<double>(0.0, 1.0)(rng);
    if (kind < 0.1) {
        // One crew's whole day.
        std::vector<uint32_t> busy;
        for (uint32_t r = 0; r < s.routes.size(); ++r)
            if (!s.route_locked[r] && !s.routes[r].stops.empty()) busy.push_back(r);
        const uint32_t r = busy[std::uniform_int_distribution<size_t>(0, busy.size() - 1)(rng)];
        const std::vector<uint32_t> day = s.routes[r].stops;
        for (uint32_t y : day) remove_job(p, s, y);
        return;
    }

    const int most = std::max(2, std::min<int>(12, static_cast<int>(scheduled.size()) / 3));
    const int k = std::min<int>(static_cast<int>(scheduled.size()), std::uniform_int_distribution<int>(2, most)(rng));
    if (kind < 0.4) {
        // k jobs picked at random.
        std::shuffle(scheduled.begin(), scheduled.end(), rng);
    } else {
        // The k scheduled jobs closest (round trip) to a random one, itself included.
        const uint32_t seed_job = scheduled[std::uniform_int_distribution<size_t>(0, scheduled.size() - 1)(rng)];
        auto closeness = [&](uint32_t y) { return p.typical(seed_job, y) + p.typical(y, seed_job); };
        std::partial_sort(scheduled.begin(), scheduled.begin() + k, scheduled.end(), [&](uint32_t y, uint32_t z) {
            const double cy = closeness(y), cz = closeness(z);
            return cy < cz || (cy == cz && y < z);
        });
    }
    for (int i = 0; i < k; ++i) remove_job(p, s, scheduled[i]);
}

SearchResult solve(const Problem& p, const SearchOptions& opt) {
    if (opt.islands < 1 || opt.eval_threads < 1 || opt.share_every < 1 || opt.restart_after < 1)
        throw std::invalid_argument("islands, eval_threads, share_every and restart_after must be at least 1");

    SharedBest shared;
    const Clock::time_point start = Clock::now();
    const Clock::time_point deadline =
        start + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(opt.time_limit_s));

    std::vector<Island> islands(opt.islands);
    for (int i = 0; i < opt.islands; ++i)
        islands[i] = Island{&p, &opt, &shared, start, deadline, opt.seed * 1000003u + static_cast<uint64_t>(i)};

    if (opt.islands == 1) {
        run_island(&islands[0]);
    } else {
        std::vector<pthread_t> threads(opt.islands);
        for (int i = 0; i < opt.islands; ++i)
            if (pthread_create(&threads[i], nullptr, run_island, &islands[i]) != 0)
                throw std::runtime_error("pthread_create failed");
        for (pthread_t t : threads) pthread_join(t, nullptr);
    }

    SearchResult result;
    result.best = std::move(shared.best);
    result.trace = std::move(shared.trace);
    result.iterations = shared.iterations;
    result.seconds = elapsed(start);
    return result;
}
