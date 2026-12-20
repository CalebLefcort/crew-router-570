// Plans one day: which jobs each crew does, in what order, and when.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <iostream>

#include <vector>

#include "args.hpp"
#include "decompose.hpp"
#include "drive_matrix.hpp"
#include "instance.hpp"
#include "plan_io.hpp"
#include "problem.hpp"
#include "search.hpp"

namespace {

void print_summary(const Problem& p, const Solution& s) {
    const Instance& inst = p.instance();
    int crew_days_used = 0;
    double working = 0.0, waited_done = 0.0, waited_left = 0.0;
    std::vector<int> jobs_by_day(p.days(), 0);
    int promises_kept = 0, promises_moved = 0, promises_dropped = 0, past_deadline = 0;
    for (size_t r = 0; r < s.routes.size(); ++r) {
        const Route& R = s.routes[r];
        if (R.stops.empty()) continue;
        ++crew_days_used;
        working += R.service_s;
        jobs_by_day[s.route_day[r]] += static_cast<int>(R.stops.size());
        for (uint32_t x : R.stops) {
            waited_done += inst.points[x].days_waiting + s.route_day[r];
            if (s.route_day[r] > p.deadline(x)) ++past_deadline;
            const int promised = inst.points[x].promised_day;
            if (promised >= 0) (promised == s.route_day[r] ? promises_kept : promises_moved)++;
        }
    }
    int must_do_left = 0;
    for (uint32_t j : s.unscheduled) {
        waited_left += inst.points[j].days_waiting;
        if (p.must_do(j)) ++must_do_left;
        if (inst.points[j].promised_day >= 0) ++promises_dropped;
    }
    // Every crew is paid for the whole shift; whatever is not work or driving is idle.
    const double paid = p.num_routes() * p.shift_s();
    const double idle = paid - working - s.drive_s;
    const size_t done = s.num_scheduled(), left = s.unscheduled.size();
    auto pct = [&](double x) { return 100.0 * x / paid; };
    std::cout << std::fixed << std::setprecision(1) << "scheduled " << done << " of " << done + left << " jobs on "
              << crew_days_used << " of " << p.num_routes() << " crew-days (" << p.days() << " day(s) x "
              << p.crews() << " crews"
              << (p.time_dependent() ? ", time-of-day traffic)" : ", free-flow drive times)") << "\n"
              << "crew time: working " << pct(working) << "%, driving " << pct(s.drive_s) << "%, idle " << pct(idle)
              << "%  (" << working / 3600.0 << " h billed, " << s.drive_s / 3600.0 << " h driving)\n"
              << "days waited when done: avg " << (done ? waited_done / done : 0.0)
              << "; jobs left out have waited avg " << (left ? waited_left / left : 0.0) << "\n"
              << "must-do limit (" << "jobs waiting too long): " << must_do_left << " left out, " << past_deadline
              << " scheduled too late\n";
    if (p.days() > 1) {
        std::cout << "jobs per day:";
        for (int n : jobs_by_day) std::cout << ' ' << n;
        std::cout << "\n";
    }
    if (promises_kept + promises_moved + promises_dropped > 0)
        std::cout << "promised dates: " << promises_kept << " kept, " << promises_moved << " moved, "
                  << promises_dropped << " dropped\n";
}

// Drives the same routes with a different set of drive-time tables (say, a
// plan made without traffic, driven in traffic) and reports who runs late.
void replay(const Solution& s, const Problem& driven_with) {
    int late = 0, crews = 0;
    double worst = 0.0, drive = 0.0;
    for (const Route& r : s.routes) {
        if (r.stops.empty()) continue;
        ++crews;
        Route again = r;
        refresh_route(driven_with, again);
        drive += again.drive_s;
        const double over = again.end_s - latest_end(driven_with, again);
        if (over > 0.0) {
            ++late;
            worst = std::max(worst, over);
        }
    }
    std::cout << std::fixed << std::setprecision(1) << "replayed with the --replay tables: " << late << " of "
              << crews << " crews finish late (worst by " << worst / 60.0 << " min); driving "
              << drive / 3600.0 << " h instead of the planned " << s.drive_s / 3600.0 << " h\n";
}

}  // namespace

int main(int argc, char** argv) {
    const Args args(argc, argv,
                    "usage: solve INSTANCE MATRIX [--out plan.csv] [--trace trace.csv] [--replay MATRIX2]\n"
                    "         [--stats runs.csv --tag NAME]  (appends one CSV row describing this run)\n"
                    "         [--save-plan FILE]  (route-per-line plan, readable by evaluate_plan)\n"
                    "         [--crews N]  (override the instance's crew count)\n"
                    "         [--time 10] [--iterations -1] [--islands 1] [--threads 1] [--share 1] [--share-every 50]\n"
                    "         [--seed 1] [--drive-weight 0.1] [--lambda 2] [--must-do-days 30]\n"
                    "         [--days 1] [--promised-penalty 60]\n"
                    "         [--decompose 1 --workers 8 --days-per-piece 2 --crews-per-piece 0 --round-iters 30\n"
                    "          --rounds -1]\n"
                    "  --decompose 1   split the plan into pieces solved in parallel by --workers Pthreads\n"
                    "  --start PLAN    begin from this plan (route per line, as --save-plan writes) instead\n"
                    "                  of an empty one; the result is never worse (needs --decompose 1)\n"
                    "  --largest-first 1 --balance 1  load balancing: hand out big pieces first, and give\n"
                    "                  each piece an iteration budget so pieces take about equally long\n"
                    "  --days          workdays in the plan (day 1 = tomorrow)\n"
                    "  --promised-penalty  work-minutes it costs to move a job off its promised day\n"
                    "  --gpu 1         score insert/exchange moves on the GPU (CUDA builds), the rest on\n"
                    "                  --threads CPU threads\n"
                    "  --islands       searches running at once (Pthreads)\n"
                    "  --threads       OpenMP threads scoring moves inside each search\n"
                    "  --share 0       islands never adopt each other's best plan\n"
                    "  --drive-weight  cost of a drive minute, in work-minutes (fuel, wear)\n"
                    "  --lambda        priority per day a job has waited, in work-minutes\n"
                    "  --replay        re-drive the finished plan with other tables (e.g. with traffic)\n"
                    "  --temp-start 30 --temp-end 0.3  how much worse (work-minutes) a plan may be and\n"
                    "                  still be explored, at the start and end of the run; 0 = only improvements\n"
                    "  --restart-after 1000  iterations without a new best before returning to it\n");

    ObjectiveParams obj;
    obj.drive_weight = args.get_double("drive-weight", obj.drive_weight);
    obj.lambda = args.get_double("lambda", obj.lambda);
    obj.must_do_days = args.get_int("must-do-days", obj.must_do_days);
    obj.days = args.get_int("days", obj.days);
    obj.move_promised_min = args.get_double("promised-penalty", obj.move_promised_min);

    SearchOptions opt;
    opt.time_limit_s = args.get_double("time", opt.time_limit_s);
    opt.max_iterations = args.get_int("iterations", -1);
    opt.islands = args.get_int("islands", opt.islands);
    opt.eval_threads = args.get_int("threads", opt.eval_threads);
    opt.share_best = args.get_int("share", 1) != 0;
    opt.share_every = args.get_int("share-every", opt.share_every);
    opt.seed = static_cast<uint64_t>(args.get_int("seed", static_cast<int>(opt.seed)));
    opt.temp_start = args.get_double("temp-start", opt.temp_start);
    opt.temp_end = args.get_double("temp-end", opt.temp_end);
    opt.restart_after = args.get_int("restart-after", static_cast<int>(opt.restart_after));
    opt.use_gpu = args.get_int("gpu", 0) != 0;

    try {
        Instance inst = load_instance(args.positional(0));
        inst.crews = args.get_int("crews", inst.crews);
        for (const Point& pt : inst.points)
            if (pt.days_waiting < 0)
                throw std::runtime_error("instance has negative days_waiting, which solve does not support");
        const DriveMatrix matrix = load_matrix(args.positional(1));
        const Problem problem(inst, matrix, obj);

        SearchResult res;
        const bool decompose = args.get_int("decompose", 0) != 0;
        DecompResult dres;
        if (decompose) {
            DecompOptions d;
            d.workers = args.get_int("workers", d.workers);
            d.days_per_piece = args.get_int("days-per-piece", d.days_per_piece);
            d.crews_per_piece = args.get_int("crews-per-piece", d.crews_per_piece);
            d.iterations_per_round = args.get_int("round-iters", static_cast<int>(d.iterations_per_round));
            d.max_rounds = args.get_int("rounds", -1);
            d.largest_first = args.get_int("largest-first", 1) != 0;
            d.balance_budget = args.get_int("balance", 1) != 0;
            d.time_limit_s = opt.time_limit_s;
            d.seed = opt.seed;
            d.temp_start = opt.temp_start;
            d.temp_end = opt.temp_end;
            Solution start;
            const std::string start_path = args.get("start", "");
            if (!start_path.empty()) {
                start = load_plan(problem, start_path);
                if (const std::string why = validate(problem, start); !why.empty())
                    throw std::runtime_error("--start plan is not valid: " + why);
            }
            dres = solve_decomposed(problem, d, start_path.empty() ? nullptr : &start);
            res = std::move(dres.search);
        } else {
            if (!args.get("start", "").empty()) throw std::runtime_error("--start needs --decompose 1");
            res = solve(problem, opt);
        }
        const std::string problem_text = validate(problem, res.best);
        if (!problem_text.empty()) {
            std::cerr << "error: solver produced an invalid plan: " << problem_text << "\n";
            return 1;
        }

        print_summary(problem, res.best);
        if (decompose) {
            const DecompStats& st = dres.stats;
            const int workers = args.get_int("workers", DecompOptions{}.workers);
            std::cout << std::setprecision(2) << "search: " << st.rounds << " rounds, " << st.pieces << " pieces, "
                      << res.iterations << " piece-iterations in " << res.seconds << " s (" << workers
                      << " workers)\n"
                      << "  time between barriers " << st.parallel_s << " s, splitting/merging " << st.serial_s
                      << " s; workers busy "
                      << (st.parallel_s > 0 ? 100.0 * st.busy_s / (st.parallel_s * workers) : 0.0) << "% of it\n";
        } else {
            std::cout << std::setprecision(2) << "search: " << res.iterations << " iterations in " << res.seconds
                      << " s (" << opt.islands << " island(s) x " << opt.eval_threads << " thread(s))\n";
        }

        if (const std::string other = args.get("replay", ""); !other.empty()) {
            const DriveMatrix replay_matrix = load_matrix(other);
            const Problem replay_problem(inst, replay_matrix, obj);
            replay(res.best, replay_problem);
        }

        const std::string out = args.get("out", "");
        if (!out.empty()) {
            write_plan_csv(problem, res.best, out);
            std::cout << "wrote " << out << "\n";
        }
        if (const std::string plan = args.get("save-plan", ""); !plan.empty()) {
            save_plan(res.best, plan);
            std::cout << "wrote " << plan << "\n";
        }
        const std::string trace = args.get("trace", "");
        if (!trace.empty()) {
            std::ofstream t(trace);
            t << "seconds,cost\n" << std::fixed << std::setprecision(4);
            for (const TracePoint& tp : res.trace) t << tp.seconds << ',' << tp.cost << '\n';
            std::cout << "wrote " << trace << "\n";
        }
        // One CSV row per run, appended, for the experiment scripts.
        if (const std::string stats = args.get("stats", ""); !stats.empty()) {
            const bool fresh = !std::ifstream(stats).good();
            std::ofstream f(stats, std::ios::app);
            if (fresh)
                f << "tag,mode,islands,threads,workers,days_per_piece,crews_per_piece,days,crews,jobs,tables,seed,"
                     "time_limit_s,seconds,cost_wm,billed_h,drive_h,scheduled,iterations,rounds,busy_pct\n";
            double billed = 0.0;
            for (const Route& r : res.best.routes) billed += r.service_s;
            const DecompStats& st = dres.stats;
            const int workers = decompose ? args.get_int("workers", DecompOptions{}.workers) : 0;
            f << std::setprecision(6) << args.get("tag", "") << ',' << (decompose ? "decompose" : "islands") << ','
              << (decompose ? 0 : opt.islands) << ',' << (decompose ? 1 : opt.eval_threads) << ',' << workers << ','
              << (decompose ? args.get_int("days-per-piece", 2) : 0) << ','
              << (decompose ? args.get_int("crews-per-piece", 0) : 0) << ',' << problem.days() << ','
              << problem.crews() << ',' << problem.job_end() - 1 << ',' << matrix.slots << ',' << opt.seed << ','
              << opt.time_limit_s << ',' << res.seconds << ',' << res.best.cost() / 60.0 << ',' << billed / 3600.0
              << ',' << res.best.drive_s / 3600.0 << ',' << res.best.num_scheduled() << ',' << res.iterations << ','
              << st.rounds << ','
              << (decompose && st.parallel_s > 0 ? 100.0 * st.busy_s / (st.parallel_s * workers) : 0.0) << '\n';
        }
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
