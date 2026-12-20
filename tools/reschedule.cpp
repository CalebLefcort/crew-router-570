// Repairs a saved multi-day plan after one thing changes: a cancellation, a
// customer moving their date, a crew out for a day, a job running long during
// the day, or a new sale. Only the crew-days the event touches are
// re-optimized; the report lists every job whose day, crew or arrival time
// changed, and how long the repair took.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <iostream>

#include "args.hpp"
#include "decompose.hpp"
#include "drive_matrix.hpp"
#include "instance.hpp"
#include "plan_io.hpp"
#include "problem.hpp"
#include "reschedule.hpp"

namespace {

std::string clock_time(double s) {
    if (std::isnan(s)) return "--:--";
    const int m = static_cast<int>(std::lround(s / 60.0));
    char buf[16];
    std::snprintf(buf, sizeof buf, "%02d:%02d", m / 60, m % 60);
    return buf;
}

double parse_clock(const std::string& hhmm) {
    const size_t colon = hhmm.find(':');
    if (colon == std::string::npos) throw std::invalid_argument("times look like 13:45");
    return (std::stoi(hhmm.substr(0, colon)) * 60 + std::stoi(hhmm.substr(colon + 1))) * 60.0;
}

std::string where(int day, int crew, double at) {
    if (day < 0) return "backlog";
    return "day " + std::to_string(day + 1) + " crew " + std::to_string(crew + 1) + " " + clock_time(at);
}

void print_changes(const std::vector<Change>& changes, size_t limit) {
    std::cout << changes.size() << " job(s) changed day, crew, or arrival by more than 30 min\n";
    for (size_t i = 0; i < changes.size() && i < limit; ++i) {
        const Change& c = changes[i];
        std::cout << "  job " << std::setw(4) << c.job << ": " << where(c.old_day, c.old_crew, c.old_arrive_s)
                  << "  ->  " << where(c.new_day, c.new_crew, c.new_arrive_s) << "\n";
    }
    if (changes.size() > limit) std::cout << "  ... and " << changes.size() - limit << " more\n";
}

// Jobs past their must-do deadline (or left out while due), off their pinned
// day, and off their promised day.
struct RuleBreaks {
    int late = 0, unpinned = 0, unpromised = 0;
};

RuleBreaks rule_breaks(const Problem& p, const Solution& s) {
    RuleBreaks b;
    for (uint32_t j = 1; j < p.job_end(); ++j) {
        if (s.route_of[j] == Solution::kOutOfScope) continue;
        const int d = s.day_of_job(j);
        b.late += (d < 0 && p.must_do(j)) || d > p.deadline(j);
        b.unpinned += p.pinned(j) >= 0 && d != p.pinned(j);
        b.unpromised += p.promised(j) >= 0 && d != p.promised(j);
    }
    return b;
}

void print_route(const Problem& p, const Solution& s, int r) {
    const Route& R = s.routes[r];
    const std::vector<double> at = arrival_times(p, s);
    std::cout << "  day " << s.route_day[r] + 1 << " crew " << r % p.crews() + 1 << ": free at "
              << clock_time(R.start_s) << " at point " << R.start_point;
    for (uint32_t x : R.stops) std::cout << " -> job " << x << " " << clock_time(at[x]);
    std::cout << " -> back " << clock_time(R.end_s) << "\n";
}

}  // namespace

int main(int argc, char** argv) {
    const Args args(argc, argv,
                    "usage: reschedule INSTANCE MATRIX PLAN EVENT ... --days N [--save-plan new.txt]\n"
                    "  events (days and crews count from 1, as in solve's output):\n"
                    "    cancel JOB                  the customer cancels\n"
                    "    move JOB DAY                the customer wants the job on DAY (it is pinned there)\n"
                    "    crew-out CREW DAY           a crew cannot work on DAY\n"
                    "    overrun JOB HH:MM MINUTES   on day 1 at HH:MM, JOB will take MINUTES longer\n"
                    "    new JOB                     a job in the backlog was just sold: quote it a date\n"
                    "  [--iterations 20]  improvement rounds on the touched crew-days\n"
                    "  [--compare-full SECONDS --workers 8]  also re-plan everything for comparison\n"
                    "  [--lambda 2] [--drive-weight 0.1] [--must-do-days 30] [--promised-penalty 60]\n"
                    "  [--show 40]  changed jobs to list\n");
    ObjectiveParams obj;
    obj.days = args.get_int("days", 1);
    obj.lambda = args.get_double("lambda", obj.lambda);
    obj.drive_weight = args.get_double("drive-weight", obj.drive_weight);
    obj.must_do_days = args.get_int("must-do-days", obj.must_do_days);
    obj.move_promised_min = args.get_double("promised-penalty", obj.move_promised_min);
    RepairOptions ropt;
    ropt.iterations = args.get_int("iterations", static_cast<int>(ropt.iterations));
    ropt.seed = static_cast<uint64_t>(args.get_int("seed", 1));

    try {
        const Instance inst0 = load_instance(args.positional(0));
        const DriveMatrix matrix = load_matrix(args.positional(1));
        const Problem p0(inst0, matrix, obj);
        const Solution plan = load_plan(p0, args.positional(2));
        if (const std::string why = validate(p0, plan); !why.empty())
            throw std::runtime_error("the plan is not valid for this instance: " + why);

        // The event, and what it changes about the problem itself.
        const std::string kind = args.positional(3);
        auto num = [&](size_t i) { return std::stoi(args.positional(i)); };
        Instance inst = inst0;
        Event ev;
        if (kind == "cancel") {
            ev.kind = EventKind::Cancel;
            ev.job = num(4);
        } else if (kind == "move") {
            ev.kind = EventKind::MoveDate;
            ev.job = num(4);
            ev.day = num(5) - 1;
            if (ev.job == 0 || ev.job >= inst.job_end()) throw std::invalid_argument("no such job");
            inst.points[ev.job].pinned_day = ev.day;
            inst.points[ev.job].promised_day = ev.day;  // the date the customer asked for is the new promise
        } else if (kind == "crew-out") {
            ev.kind = EventKind::CrewOut;
            ev.crew = num(4) - 1;
            ev.day = num(5) - 1;
            if (ev.crew < 0 || ev.crew >= inst.crews) throw std::invalid_argument("no such crew");
            while (inst.crew_info.size() < static_cast<size_t>(inst.crews)) inst.crew_info.push_back(Crew{});
            inst.crew_info[ev.crew].days_off.push_back(ev.day);
        } else if (kind == "overrun") {
            ev.kind = EventKind::Overrun;
            ev.job = num(4);
            ev.now_s = parse_clock(args.positional(5));
            ev.extra_s = std::stod(args.positional(6)) * 60.0;
        } else if (kind == "new") {
            ev.kind = EventKind::NewJob;
            ev.job = num(4);
        } else {
            args.die("unknown event: " + kind);
        }
        const Problem p(inst, matrix, obj);
        Solution before = plan;
        refresh_totals(p, before);  // the old plan, priced under the new rules

        std::vector<std::vector<uint32_t>> started;
        const RepairResult res = repair(p, before, ev, ropt, &started);

        std::cout << std::fixed << std::setprecision(1) << "repair: " << res.seconds * 1000.0 << " ms, "
                  << res.touched_routes.size() << " of " << p.num_routes() << " crew-days touched; cost "
                  << res.cost_before / 60.0 << " -> " << res.cost_after / 60.0 << " work-minutes; "
                  << res.plan.num_scheduled() << " jobs in the plan\n";
        const RuleBreaks b0 = rule_breaks(p, before), b1 = rule_breaks(p, res.plan);
        std::cout << "  past must-do deadline " << b0.late << " -> " << b1.late << "; off pinned day " << b0.unpinned
                  << " -> " << b1.unpinned << "; off promised day " << b0.unpromised << " -> " << b1.unpromised
                  << "\n";
        if (ev.kind == EventKind::NewJob && res.plan.route_of[ev.job] < 0)
            std::cout << "no crew-day in the " << p.days() << "-day plan has room for job " << ev.job
                      << "; it waits in the backlog\n";
        print_changes(res.changes, static_cast<size_t>(args.get_int("show", 40)));
        if (ev.kind == EventKind::Overrun) {
            size_t n = 0;
            for (const auto& c : started) n += c.size();
            std::cout << "day 1 so far: " << n << " stops started; rest of the day for the late crew:\n";
            for (int c = 0; c < p.crews(); ++c)
                if (std::find(started[c].begin(), started[c].end(), ev.job) != started[c].end())
                    print_route(p, res.plan, c);
        }

        if (const double full_s = args.get_double("compare-full", 0.0); full_s > 0.0) {
            DecompOptions d;
            d.workers = args.get_int("workers", d.workers);
            d.days_per_piece = args.get_int("days-per-piece", d.days_per_piece);
            d.crews_per_piece = args.get_int("crews-per-piece", d.crews_per_piece);
            d.time_limit_s = full_s;
            d.seed = ropt.seed;
            const DecompResult full = solve_decomposed(p, d, &res.plan);
            const std::vector<Change> churn = plan_changes(p, before, full.search.best);
            std::cout << std::setprecision(1) << "full re-plan (" << d.workers << " workers, " << full.search.seconds
                      << " s): cost " << full.search.best.cost() / 60.0 << " work-minutes, " << churn.size()
                      << " job(s) changed vs the original plan (repair: " << res.changes.size() << ")\n";
        }

        if (const std::string out = args.get("save-plan", ""); !out.empty()) {
            save_plan(res.plan, out);
            std::cout << "wrote " << out << "\n";
        }
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
