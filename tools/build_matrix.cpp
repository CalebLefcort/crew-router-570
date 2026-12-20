// Builds the drive-time tables for an instance and reports a summary.

#include <omp.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <memory>

#include "args.hpp"
#include "drive_matrix.hpp"
#include "graph.hpp"
#include "instance.hpp"
#include "traffic.hpp"

int main(int argc, char** argv) {
    const Args args(argc, argv,
                    "usage: build_matrix GRAPH INSTANCE --out FILE [--traffic PROFILE.csv] [--threads N]\n"
                    "         [--schedule dynamic|static]\n"
                    "  --traffic    one table per profile hour instead of a single free-flow table\n"
                    "  --threads 0  runs the serial version\n");
    const std::string out = args.get("out", "");
    if (out.empty()) args.die("--out is required");
    const int threads = args.get_int("threads", omp_get_max_threads());
    const std::string sched = args.get("schedule", "dynamic");
    if (sched != "dynamic" && sched != "static") args.die("--schedule must be dynamic or static");

    try {
        const RoadGraph g = load_graph(args.positional(0));
        const Instance inst = load_instance(args.positional(1));
        const auto nodes = inst.nodes();
        std::unique_ptr<TrafficProfile> traffic;
        if (const std::string path = args.get("traffic", ""); !path.empty())
            traffic = std::make_unique<TrafficProfile>(load_traffic_profile(path));

        const auto t0 = std::chrono::steady_clock::now();
        const DriveMatrix m =
            threads == 0 ? build_drive_matrix_serial(g, nodes, traffic.get())
                         : build_drive_matrix_parallel(g, nodes, threads,
                                                       sched == "static" ? Schedule::Static : Schedule::Dynamic,
                                                       traffic.get());
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        save_matrix(m, out);

        std::cout << std::fixed << std::setprecision(2) << "points " << m.n << ", tables " << m.slots << ", threads "
                  << (threads == 0 ? "serial" : std::to_string(threads)) << ", built in " << secs << " s\n";
        for (uint32_t s = 0; s < m.slots; ++s) {
            size_t unreachable = 0, pairs = 0;
            double total = 0.0;
            for (uint32_t i = 0; i < m.n; ++i)
                for (uint32_t j = 0; j < m.n; ++j) {
                    if (i == j) continue;
                    const float v = m.at(s, i, j);
                    if (std::isinf(v)) ++unreachable;
                    else total += v, ++pairs;
                }
            if (m.slots > 1) {
                const int start = m.first_slot_min + static_cast<int>(s) * m.slot_len_min;
                std::cout << "  " << std::setw(2) << std::setfill('0') << start / 60 << ":" << std::setw(2)
                          << start % 60 << std::setfill(' ') << "  ";
            }
            std::cout << "mean drive " << (pairs ? total / pairs / 60.0 : 0.0) << " min, unreachable pairs "
                      << unreachable << "\n";
        }
        std::cout << "wrote " << out << "\n";
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
