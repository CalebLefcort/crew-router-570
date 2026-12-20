// Checks the drive-time table against Floyd-Warshall on small random road
// graphs, and the file formats by round-tripping them.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include "drive_matrix.hpp"
#include "graph.hpp"
#include "instance.hpp"

namespace {

int failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::cerr << __FILE__ << ":" << __LINE__ << ": FAILED: " #cond "\n"; \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

// A rows x cols street grid with random drive times and some one-way streets,
// plus one isolated node at the end that nothing can reach or leave.
RoadGraph make_grid(int rows, int cols, uint64_t seed) {
    std::mt19937_64 rng(seed);
    std::uniform_real_distribution<float> secs(5.0f, 120.0f);
    std::bernoulli_distribution one_way(0.2);

    const int n = rows * cols + 1;
    std::vector<std::vector<std::pair<uint32_t, float>>> adj(n);
    auto street = [&](int a, int b) {
        const bool drop_ab = one_way(rng), drop_ba = !drop_ab && one_way(rng);
        if (!drop_ab) adj[a].push_back({static_cast<uint32_t>(b), secs(rng)});
        if (!drop_ba) adj[b].push_back({static_cast<uint32_t>(a), secs(rng)});
    };
    for (int r = 0; r < rows; ++r)
        for (int c = 0; c < cols; ++c) {
            const int v = r * cols + c;
            if (c + 1 < cols) street(v, v + 1);
            if (r + 1 < rows) street(v, v + cols);
        }

    std::uniform_int_distribution<int> cls(0, kNumRoadClasses - 1);
    RoadGraph g;
    g.offsets.push_back(0);
    for (int v = 0; v < n; ++v) {
        g.lat.push_back(47.5 + 0.001 * (v / cols));
        g.lon.push_back(-122.3 + 0.001 * (v % cols));
        for (auto [t, s] : adj[v]) {
            g.targets.push_back(t);
            g.seconds.push_back(s);
            g.road_class.push_back(static_cast<uint8_t>(cls(rng)));
        }
        g.offsets.push_back(g.targets.size());
    }
    return g;
}

// All-pairs drive times with each edge's time divided by its class's factor.
std::vector<double> floyd_warshall(const RoadGraph& g, const float* factor = nullptr) {
    const size_t n = g.num_nodes();
    std::vector<double> d(n * n, INFINITY);
    for (size_t v = 0; v < n; ++v) {
        d[v * n + v] = 0.0;
        for (uint64_t e = g.offsets[v]; e < g.offsets[v + 1]; ++e) {
            const double w = factor ? g.seconds[e] / factor[g.road_class[e]] : g.seconds[e];
            d[v * n + g.targets[e]] = std::min(d[v * n + g.targets[e]], w);
        }
    }
    for (size_t k = 0; k < n; ++k)
        for (size_t i = 0; i < n; ++i)
            for (size_t j = 0; j < n; ++j) d[i * n + j] = std::min(d[i * n + j], d[i * n + k] + d[k * n + j]);
    return d;
}

void test_matrix_against_floyd_warshall(uint64_t seed) {
    const RoadGraph g = make_grid(12, 15, seed);
    const uint32_t isolated = g.num_nodes() - 1;
    const auto ref = floyd_warshall(g);

    std::mt19937_64 rng(seed + 100);
    std::uniform_int_distribution<uint32_t> pick(0, isolated - 1);
    std::vector<uint32_t> nodes;
    for (int i = 0; i < 40; ++i) nodes.push_back(pick(rng));
    nodes.push_back(nodes[3]);  // two points on the same node
    nodes.push_back(isolated);

    const DriveMatrix serial = build_drive_matrix_serial(g, nodes);
    CHECK(serial.n == nodes.size());
    for (uint32_t i = 0; i < serial.n; ++i)
        for (uint32_t j = 0; j < serial.n; ++j) {
            const double expect = ref[static_cast<size_t>(nodes[i]) * g.num_nodes() + nodes[j]];
            const float got = serial.at(i, j);
            if (std::isinf(expect)) CHECK(std::isinf(got));
            else CHECK(std::fabs(got - expect) <= 1e-3 * (1.0 + expect));
        }
    const uint32_t iso = serial.n - 1;
    CHECK(serial.at(iso, iso) == 0.0f);
    CHECK(std::isinf(serial.at(0, iso)));
    CHECK(std::isinf(serial.at(iso, 0)));

    for (int threads : {1, 2, 3, 8})
        for (Schedule s : {Schedule::Static, Schedule::Dynamic})
            CHECK(build_drive_matrix_parallel(g, nodes, threads, s).seconds == serial.seconds);
}

void test_traffic_tables(uint64_t seed) {
    const RoadGraph g = make_grid(10, 12, seed);
    std::mt19937_64 rng(seed + 200);
    std::uniform_real_distribution<float> factor(0.4f, 1.0f);
    TrafficProfile prof;
    prof.first_hour = 7;
    for (int h = 0; h < 3; ++h) {
        std::array<float, kNumRoadClasses> f{};
        for (float& x : f) x = factor(rng);
        prof.factor.push_back(f);
    }

    std::uniform_int_distribution<uint32_t> pick(0, g.num_nodes() - 2);
    std::vector<uint32_t> nodes;
    for (int i = 0; i < 30; ++i) nodes.push_back(pick(rng));

    const DriveMatrix m = build_drive_matrix_serial(g, nodes, &prof);
    CHECK(m.slots == 3 && m.first_slot_min == 7 * 60 && m.slot_len_min == 60);
    for (uint32_t s = 0; s < 3; ++s) {
        const auto ref = floyd_warshall(g, prof.factor[s].data());
        for (uint32_t i = 0; i < m.n; ++i)
            for (uint32_t j = 0; j < m.n; ++j) {
                const double expect = ref[static_cast<size_t>(nodes[i]) * g.num_nodes() + nodes[j]];
                const float got = m.at(s, i, j);
                if (std::isinf(expect)) CHECK(std::isinf(got));
                else CHECK(std::fabs(got - expect) <= 1e-3 * (1.0 + expect));
            }
    }
    CHECK(build_drive_matrix_parallel(g, nodes, 4, Schedule::Dynamic, &prof).seconds == m.seconds);

    const std::string path = "/tmp/crew_router_traffic.mat";
    save_matrix(m, path);
    const DriveMatrix back = load_matrix(path);
    CHECK(back.slots == 3 && back.first_slot_min == 420 && back.slot_len_min == 60 && back.seconds == m.seconds);
    std::remove(path.c_str());
}

void test_round_trips() {
    const RoadGraph g = make_grid(20, 20, 7);
    const std::string graph_path = "/tmp/crew_router_test.graph";
    save_graph(g, graph_path);
    const RoadGraph g2 = load_graph(graph_path);
    CHECK(g2.offsets == g.offsets && g2.targets == g.targets && g2.seconds == g.seconds && g2.lat == g.lat &&
          g2.road_class == g.road_class);

    InstanceOptions opt;
    opt.jobs = 50;
    opt.seed = 3;
    opt.yard_lat = 47.505;
    opt.yard_lon = -122.295;
    Instance inst = generate_instance(g, opt);
    CHECK(inst.num_jobs() == 50);
    CHECK(inst.points[0].node == g.nearest_node(opt.yard_lat, opt.yard_lon));
    std::vector<bool> seen(g.num_nodes(), false);
    for (const Point& p : inst.points) {
        CHECK(!seen[p.node]);  // the yard and every job sit on distinct nodes
        seen[p.node] = true;
    }
    for (size_t i = 1; i < inst.points.size(); ++i) {
        const Point& p = inst.points[i];
        CHECK(p.duration_min >= opt.min_duration_min && p.duration_min <= opt.max_duration_min &&
              p.duration_min % opt.duration_step_min == 0);
        CHECK(p.days_waiting >= 0 && p.days_waiting <= opt.max_days_waiting);
    }

    inst.crew_info.assign(inst.crews, Crew{});
    inst.crew_info[1].end_min = 15 * 60 + 30;  // one crew with shorter hours
    inst.crew_info[2].work_rate = 1.25;         // and one faster crew
    const std::string inst_path = "/tmp/crew_router_test.csv";
    save_instance(inst, inst_path);
    const Instance inst2 = load_instance(inst_path);
    CHECK(inst2.crews == inst.crews && inst2.shift_start_min == 480 && inst2.shift_end_min == 1020);
    CHECK(inst2.nodes() == inst.nodes());
    CHECK(inst2.points[7].duration_min == inst.points[7].duration_min);
    CHECK(inst2.points[7].days_waiting == inst.points[7].days_waiting);
    CHECK(inst2.crew_info.size() == inst.crew_info.size() && inst2.crew_info[1].end_min == 930 &&
          inst2.crew_info[0].end_min == -1 && inst2.crew_info[2].work_rate == 1.25 &&
          inst2.crew_info[0].work_rate == 1.0);

    const DriveMatrix m = build_drive_matrix_serial(g, inst.nodes());
    const std::string mat_path = "/tmp/crew_router_test.mat";
    save_matrix(m, mat_path);
    CHECK(load_matrix(mat_path).seconds == m.seconds);

    std::remove(graph_path.c_str());
    std::remove(inst_path.c_str());
    std::remove(mat_path.c_str());
}

}  // namespace

int main() {
    for (uint64_t seed = 1; seed <= 5; ++seed) test_matrix_against_floyd_warshall(seed);
    for (uint64_t seed = 1; seed <= 3; ++seed) test_traffic_tables(seed);
    test_round_trips();
    if (failures) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "all tests passed\n";
    return 0;
}
