#include "decompose.hpp"

#include <pthread.h>

#include <algorithm>
#include <atomic>
#include <random>
#include <stdexcept>

namespace {

double since(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

// splitmix64: turns (seed, round, piece) into independent random streams.
uint64_t mix(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// Cuts 0 .. n-1 into consecutive groups of `size`, the first one shortened by
// `offset` so the boundaries move when the offset changes.
std::vector<std::pair<int, int>> groups(int n, int size, int offset) {
    std::vector<std::pair<int, int>> out;
    int start = 0;
    int end = offset > 0 ? offset : size;
    while (start < n) {
        out.push_back({start, std::min(end, n)});
        start = end;
        end += size;
    }
    return out;
}

// Rebuilds route_of, the waiting list and the totals from the routes alone.
// Jobs already out of scope (cancelled, or done earlier today) stay out.
void rebuild(const Problem& p, Solution& s) {
    for (uint32_t j = 1; j < s.job_end; ++j)
        if (s.route_of[j] != Solution::kOutOfScope) s.route_of[j] = -1;
    for (uint32_t j = s.job_end; j < s.route_of.size(); ++j) s.route_of[j] = Solution::kOutOfScope;
    for (size_t r = 0; r < s.routes.size(); ++r)
        for (uint32_t x : s.routes[r].stops) s.route_of[x] = static_cast<int32_t>(r);
    s.unscheduled.clear();
    std::fill(s.unscheduled_pos.begin(), s.unscheduled_pos.end(), -1);
    for (uint32_t j = 1; j < s.job_end; ++j)
        if (s.route_of[j] == -1) mark_unscheduled(s, j);
    refresh_totals(p, s);
}

// Everything the worker threads share during one run.
struct Team {
    const Problem* problem;
    const DecompOptions* opt;
    pthread_barrier_t start, end;
    std::vector<Solution> pieces;   // filled by the main thread before each round
    std::vector<Solution> results;  // best plan found for each piece this round
    std::vector<size_t> order;      // the order pieces are handed out in
    std::vector<long> iterations;   // per piece
    std::atomic<size_t> next{0};    // next entry of `order` to take
    bool stop = false;
    long round = 0;
    double temperature = 0.0;
    Clock::time_point deadline;
    std::vector<double> busy_s;     // per worker
};

// Takes pieces off the shared counter until none are left.
void work_round(Team& team, int worker) {
    const Clock::time_point t0 = Clock::now();
    for (size_t i = team.next.fetch_add(1); i < team.order.size(); i = team.next.fetch_add(1)) {
        const size_t k = team.order[i];
        std::mt19937_64 rng(mix(team.opt->seed ^ mix(static_cast<uint64_t>(team.round) * 1000003u + k)));
        team.results[k] =
            improve(*team.problem, team.pieces[k], team.iterations[k], team.temperature, 1, rng, team.deadline);
    }
    team.busy_s[worker] += since(t0);
}

struct WorkerArg {
    Team* team;
    int worker;
};

void* worker_main(void* arg) {
    const WorkerArg a = *static_cast<WorkerArg*>(arg);
    while (true) {
        pthread_barrier_wait(&a.team->start);
        if (a.team->stop) break;
        work_round(*a.team, a.worker);
        pthread_barrier_wait(&a.team->end);
    }
    return nullptr;
}

}  // namespace

double piece_work(const Solution& piece) {
    double scheduled = 0.0;
    for (const Route& r : piece.routes) scheduled += static_cast<double>(r.stops.size());
    const double jobs = scheduled + static_cast<double>(piece.unscheduled.size());
    const double places = scheduled + static_cast<double>(piece.routes.size());
    return 1.0 + jobs * places;
}

std::vector<std::vector<int>> split_routes(const Problem& p, const DecompOptions& opt, long round) {
    const int g = std::clamp(opt.days_per_piece, 1, p.days());
    const int cg = opt.crews_per_piece <= 0 ? p.crews() : std::min(opt.crews_per_piece, p.crews());
    // Day boundaries move every round; crew boundaries every other round.
    const int day_offset = static_cast<int>(round % 2) * (g / 2);
    const int crew_offset = static_cast<int>((round / 2) % 2) * (cg / 2);
    std::vector<std::vector<int>> pieces;
    for (auto [d0, d1] : groups(p.days(), g, day_offset))
        for (auto [c0, c1] : groups(p.crews(), cg, crew_offset)) {
            std::vector<int> routes;
            for (int d = d0; d < d1; ++d)
                for (int c = c0; c < c1; ++c) routes.push_back(d * p.crews() + c);
            pieces.push_back(std::move(routes));
        }
    return pieces;
}

Solution make_piece(const Problem& p, const Solution& full, const std::vector<int>& routes,
                    const std::vector<uint32_t>& waiting) {
    Solution s;
    s.drive_weight = full.drive_weight;
    s.job_end = full.job_end;
    s.route_of.assign(full.route_of.size(), Solution::kOutOfScope);
    s.unscheduled_pos.assign(full.route_of.size(), -1);
    for (int g : routes) {
        const uint32_t local = static_cast<uint32_t>(s.routes.size());
        s.routes.push_back(full.routes[g]);
        s.route_day.push_back(full.route_day[g]);
        s.route_locked.push_back(full.route_locked[g]);
        for (uint32_t x : full.routes[g].stops) s.route_of[x] = static_cast<int32_t>(local);
    }
    for (uint32_t j : waiting) mark_unscheduled(s, j);
    refresh_totals(p, s);
    return s;
}

void merge_pieces(const Problem& p, Solution& full, const std::vector<std::vector<int>>& routes,
                  const std::vector<Solution>& pieces) {
    for (size_t k = 0; k < pieces.size(); ++k)
        for (size_t i = 0; i < routes[k].size(); ++i) full.routes[routes[k][i]] = pieces[k].routes[i];
    rebuild(p, full);
}

DecompResult solve_decomposed(const Problem& p, const DecompOptions& opt, const Solution* start_plan) {
    if (opt.workers < 1 || opt.iterations_per_round < 0) throw std::invalid_argument("bad decomposition options");
    if (start_plan) {
        const std::string why = validate(p, *start_plan);
        if (!why.empty() || start_plan->routes.size() != static_cast<size_t>(p.num_routes()))
            throw std::invalid_argument("starting plan is not a valid full plan: " + why);
    }

    const Clock::time_point start = Clock::now();
    Team team;
    team.problem = &p;
    team.opt = &opt;
    team.deadline = start + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(opt.time_limit_s));
    team.busy_s.assign(opt.workers, 0.0);
    pthread_barrier_init(&team.start, nullptr, opt.workers);
    pthread_barrier_init(&team.end, nullptr, opt.workers);

    std::vector<pthread_t> threads(opt.workers - 1);
    std::vector<WorkerArg> args(opt.workers);
    for (int w = 1; w < opt.workers; ++w) {
        args[w] = WorkerArg{&team, w};
        if (pthread_create(&threads[w - 1], nullptr, worker_main, &args[w]) != 0)
            throw std::runtime_error("pthread_create failed");
    }

    SearchOptions temps;  // only its annealing schedule is used
    temps.temp_start = opt.temp_start;
    temps.temp_end = opt.temp_end;

    DecompResult res;
    Solution full = start_plan ? *start_plan : empty_solution(p);
    Solution best = full;
    res.search.trace.push_back({0.0, best.cost()});

    for (long round = 0; opt.max_rounds < 0 || round < opt.max_rounds; ++round) {
        if (Clock::now() >= team.deadline) break;

        // Split: each piece gets its routes and a share of the waiting jobs.
        Clock::time_point t = Clock::now();
        const auto routes = split_routes(p, opt, round);
        std::vector<int> first_day(routes.size()), piece_of_day(p.days(), -1);
        for (size_t k = 0; k < routes.size(); ++k) {
            first_day[k] = full.route_day[routes[k].front()];
            for (int r : routes[k])
                if (piece_of_day[full.route_day[r]] < 0) piece_of_day[full.route_day[r]] = static_cast<int>(k);
        }
        std::vector<std::vector<uint32_t>> waiting(routes.size());
        std::mt19937_64 rng(mix(opt.seed ^ mix(0x5EEDull + static_cast<uint64_t>(round))));
        std::uniform_real_distribution<double> coin(0.0, 1.0);
        for (uint32_t j : full.unscheduled) {
            // Usually a promised job goes to a piece with its promised day.
            const int promised = p.instance().points[j].promised_day;
            if (promised >= 0 && promised < p.days() && coin(rng) < 0.75) {
                waiting[piece_of_day[promised]].push_back(j);
                continue;
            }
            // Otherwise any piece that can still meet the job's deadline.
            std::vector<size_t> ok;
            for (size_t k = 0; k < routes.size(); ++k)
                if (first_day[k] <= p.deadline(j)) ok.push_back(k);
            const size_t k = ok.empty() ? std::uniform_int_distribution<size_t>(0, routes.size() - 1)(rng)
                                        : ok[std::uniform_int_distribution<size_t>(0, ok.size() - 1)(rng)];
            waiting[k].push_back(j);
        }
        team.pieces.clear();
        for (size_t k = 0; k < routes.size(); ++k) team.pieces.push_back(make_piece(p, full, routes[k], waiting[k]));
        team.results.assign(routes.size(), Solution{});

        // Balance the round: equal-time budgets, biggest pieces handed out first.
        std::vector<double> work(routes.size());
        double mean_work = 0.0;
        for (size_t k = 0; k < routes.size(); ++k) mean_work += (work[k] = piece_work(team.pieces[k]));
        mean_work /= static_cast<double>(routes.size());
        team.iterations.assign(routes.size(), opt.iterations_per_round);
        if (opt.balance_budget && opt.iterations_per_round > 0)
            for (size_t k = 0; k < routes.size(); ++k)
                team.iterations[k] = std::clamp(
                    std::lround(opt.iterations_per_round * mean_work / work[k]), 1L, 4 * opt.iterations_per_round);
        team.order.resize(routes.size());
        for (size_t k = 0; k < routes.size(); ++k) team.order[k] = k;
        if (opt.largest_first)
            std::stable_sort(team.order.begin(), team.order.end(), [&](size_t a, size_t b) {
                return work[a] * team.iterations[a] > work[b] * team.iterations[b];
            });
        team.next.store(0);
        team.round = round;
        const double f = opt.max_rounds > 0 ? static_cast<double>(round) / opt.max_rounds
                                            : std::min(1.0, since(start) / opt.time_limit_s);
        team.temperature = temperature_at(temps, f);
        res.stats.serial_s += since(t);

        // Improve every piece in parallel; the main thread works too.
        t = Clock::now();
        pthread_barrier_wait(&team.start);
        work_round(team, 0);
        pthread_barrier_wait(&team.end);
        res.stats.parallel_s += since(t);

        // Merge, and keep the best full plan seen.
        t = Clock::now();
        merge_pieces(p, full, routes, team.results);
        res.stats.rounds++;
        res.stats.pieces += static_cast<long>(routes.size());
        for (long it : team.iterations) res.search.iterations += it;
        if (full.cost() < best.cost() - 1e-6) {
            best = full;
            res.search.trace.push_back({since(start), best.cost()});
        }
        res.stats.serial_s += since(t);
    }

    team.stop = true;
    pthread_barrier_wait(&team.start);
    for (pthread_t th : threads) pthread_join(th, nullptr);
    pthread_barrier_destroy(&team.start);
    pthread_barrier_destroy(&team.end);

    for (double b : team.busy_s) res.stats.busy_s += b;
    res.search.best = std::move(best);
    res.search.seconds = since(start);
    return res;
}
