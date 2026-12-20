// Generates a synthetic instance: a yard plus jobs placed on the road graph.

#include <iostream>

#include "args.hpp"
#include "graph.hpp"
#include "instance.hpp"

int main(int argc, char** argv) {
    const Args args(argc, argv,
                    "usage: make_instance GRAPH --out FILE [--jobs 100] [--crews 15] [--seed 1]\n"
                    "         [--yard-lat 47.58] [--yard-lon -122.335] [--min-duration 30] [--max-duration 150]\n"
                    "         [--max-days-waiting 30]\n"
                    "  optional constraints (all off by default):\n"
                    "  --windows 0.3      share of jobs with a 3-hour morning or afternoon appointment window\n"
                    "  --skills 2 [--skill-share 0.25]  special skills; that share of jobs needs one,\n"
                    "                     each crew has each skill with probability 1/2\n"
                    "  --big-jobs 0.15 [--big-crews 0.5]  share of jobs needing a two-person crew\n"
                    "  --from-home 1      crews start and end at a home within ~15 km of their yard\n"
                    "  --extra-yards 2    more yards spread over the area; crews split between yards\n"
                    "  --lunch 1          a 30-minute break after the first job ending at or after 11:30\n");
    const std::string out = args.get("out", "");
    if (out.empty()) args.die("--out is required");

    InstanceOptions opt;
    opt.jobs = args.get_int("jobs", opt.jobs);
    opt.crews = args.get_int("crews", opt.crews);
    opt.seed = static_cast<uint64_t>(args.get_int("seed", static_cast<int>(opt.seed)));
    opt.yard_lat = args.get_double("yard-lat", opt.yard_lat);
    opt.yard_lon = args.get_double("yard-lon", opt.yard_lon);
    opt.min_duration_min = args.get_int("min-duration", opt.min_duration_min);
    opt.max_duration_min = args.get_int("max-duration", opt.max_duration_min);
    opt.max_days_waiting = args.get_int("max-days-waiting", opt.max_days_waiting);
    opt.window_share = args.get_double("windows", 0.0);
    opt.skill_kinds = args.get_int("skills", 0);
    opt.skill_share = args.get_double("skill-share", opt.skill_kinds > 0 ? 0.25 : 0.0);
    opt.big_job_share = args.get_double("big-jobs", 0.0);
    opt.big_crew_share = args.get_double("big-crews", opt.big_crew_share);
    opt.crews_from_home = args.get_int("from-home", 0) != 0;
    opt.extra_yards = args.get_int("extra-yards", 0);
    opt.lunch = args.get_int("lunch", 0) != 0;

    try {
        const RoadGraph g = load_graph(args.positional(0));
        const Instance inst = generate_instance(g, opt);
        save_instance(inst, out);
        int windows = 0, skilled = 0;
        for (uint32_t j = 1; j < inst.job_end(); ++j) {
            windows += inst.points[j].earliest_min >= 0;
            skilled += inst.points[j].skills != 0;
        }
        std::cout << "wrote " << out << ": " << inst.num_jobs() << " jobs (" << windows << " with windows, " << skilled
                  << " needing skills), " << inst.crews << " crews, " << inst.points.size() - inst.job_end()
                  << " extra yards/homes; main yard at node " << inst.points[0].node << " (" << inst.points[0].lat
                  << ", " << inst.points[0].lon << ")\n";
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
