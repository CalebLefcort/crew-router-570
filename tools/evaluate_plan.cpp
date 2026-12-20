// Scores a plan file (see src/plan_io.hpp) with this project's objective and
// rules, whoever made it. Used to judge PyVRP's routes by the same yardstick
// as our own (experiment E5).

#include <fstream>
#include <iomanip>
#include <iostream>

#include "args.hpp"
#include "drive_matrix.hpp"
#include "instance.hpp"
#include "plan_io.hpp"
#include "problem.hpp"

int main(int argc, char** argv) {
    const Args args(argc, argv,
                    "usage: evaluate_plan INSTANCE MATRIX PLAN [--days 1] [--crews N] [--lambda 2]\n"
                    "         [--drive-weight 0.1] [--must-do-days 30] [--stats runs.csv --tag NAME --seconds S]\n"
                    "         [--out plan.csv]\n"
                    "  --stats  append a row in the same format as solve --stats\n"
                    "  --out    write every stop with its arrival and departure times\n");
    ObjectiveParams obj;
    obj.days = args.get_int("days", 1);
    obj.lambda = args.get_double("lambda", obj.lambda);
    obj.drive_weight = args.get_double("drive-weight", obj.drive_weight);
    obj.must_do_days = args.get_int("must-do-days", obj.must_do_days);
    try {
        Instance inst = load_instance(args.positional(0));
        inst.crews = args.get_int("crews", inst.crews);
        const DriveMatrix matrix = load_matrix(args.positional(1));
        const Problem p(inst, matrix, obj);
        const Solution s = load_plan(p, args.positional(2));
        const std::string why = validate(p, s);
        double billed = 0.0;
        for (const Route& r : s.routes) billed += r.service_s;
        std::cout << std::fixed << std::setprecision(1) << "plan " << (why.empty() ? "valid" : "INVALID: " + why)
                  << "; cost " << s.cost() / 60.0 << " work-minutes; " << s.num_scheduled() << " jobs; "
                  << billed / 3600.0 << " h billed; " << s.drive_s / 3600.0 << " h driving\n";
        if (const std::string out = args.get("out", ""); !out.empty()) write_plan_csv(p, s, out);
        if (const std::string stats = args.get("stats", ""); !stats.empty()) {
            const bool fresh = !std::ifstream(stats).good();
            std::ofstream f(stats, std::ios::app);
            if (fresh)
                f << "tag,mode,islands,threads,workers,days_per_piece,crews_per_piece,days,crews,jobs,tables,seed,"
                     "time_limit_s,seconds,cost_wm,billed_h,drive_h,scheduled,iterations,rounds,busy_pct\n";
            f << std::setprecision(6) << args.get("tag", "") << ",external,0,1,0,0,0," << p.days() << ','
              << p.crews() << ',' << p.job_end() - 1 << ',' << matrix.slots << ',' << args.get("seed", "0") << ','
              << args.get("seconds", "0") << ',' << args.get("seconds", "0") << ',' << s.cost() / 60.0 << ','
              << billed / 3600.0 << ',' << s.drive_s / 3600.0 << ',' << s.num_scheduled() << ",0,0,0\n";
        }
        return why.empty() ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
}
