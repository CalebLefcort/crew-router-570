// Experiment E1: times the serial and parallel drive-time table builds and
// prints one CSV row per timed run. Every parallel result is checked against
// the serial one.

#include <chrono>
#include <iostream>
#include <memory>
#include <sstream>
#include <vector>

#include "args.hpp"
#include "drive_matrix.hpp"
#include "graph.hpp"
#include "instance.hpp"

namespace {

std::vector<int> parse_list(const std::string& s) {
    std::vector<int> out;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, ',')) out.push_back(std::stoi(item));
    return out;
}

template <typename F>
double time_it(F&& f) {
    const auto t0 = std::chrono::steady_clock::now();
    f();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

}  // namespace

int main(int argc, char** argv) {
    const Args args(argc, argv,
                    "usage: bench_matrix GRAPH INSTANCE [--threads 1,2,4,8,16] [--schedules static,dynamic]\n"
                    "         [--reps 5] [--warmup 1] [--traffic PROFILE.csv]\n");
    const std::vector<int> thread_counts = parse_list(args.get("threads", "1,2,4,8,16"));
    const std::string schedules = args.get("schedules", "static,dynamic");
    const int reps = args.get_int("reps", 5);
    const int warmup = args.get_int("warmup", 1);

    try {
        const RoadGraph g = load_graph(args.positional(0));
        const Instance inst = load_instance(args.positional(1));
        const auto nodes = inst.nodes();
        std::unique_ptr<TrafficProfile> traffic;
        if (const std::string path = args.get("traffic", ""); !path.empty())
            traffic = std::make_unique<TrafficProfile>(load_traffic_profile(path));
        const int tables = traffic ? traffic->num_hours() : 1;
        std::cerr << "graph " << g.num_nodes() << " nodes, " << g.num_edges() << " edges; " << nodes.size()
                  << " points; " << tables << " table(s)\n";

        std::cout << "variant,schedule,threads,points,tables,rep,seconds\n";
        DriveMatrix reference;
        for (int r = -warmup; r < reps; ++r) {
            const double s = time_it([&] { reference = build_drive_matrix_serial(g, nodes, traffic.get()); });
            if (r >= 0)
                std::cout << "serial,none,1," << nodes.size() << ',' << tables << ',' << r << ',' << s << std::endl;
        }

        for (const char* name : {"static", "dynamic"}) {
            if (schedules.find(name) == std::string::npos) continue;
            const Schedule sched = std::string(name) == "static" ? Schedule::Static : Schedule::Dynamic;
            for (int t : thread_counts) {
                for (int r = -warmup; r < reps; ++r) {
                    DriveMatrix m;
                    const double s =
                        time_it([&] { m = build_drive_matrix_parallel(g, nodes, t, sched, traffic.get()); });
                    if (m.seconds != reference.seconds) {
                        std::cerr << "error: parallel result differs from serial (" << name << ", " << t
                                  << " threads)\n";
                        return 1;
                    }
                    if (r >= 0)
                        std::cout << "parallel," << name << ',' << t << ',' << nodes.size() << ',' << tables << ','
                                  << r << ',' << s << std::endl;
                }
            }
        }
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
