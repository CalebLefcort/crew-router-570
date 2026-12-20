#include "graph.hpp"

#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace {

const char kMagicV1[8] = {'C', 'R', 'G', 'R', 'A', 'P', 'H', '1'};
const char kMagicV2[8] = {'C', 'R', 'G', 'R', 'A', 'P', 'H', '2'};

template <typename T>
void read_array(std::ifstream& in, std::vector<T>& v, uint64_t count, const std::string& path) {
    v.resize(count);
    in.read(reinterpret_cast<char*>(v.data()), static_cast<std::streamsize>(count * sizeof(T)));
    if (!in) throw std::runtime_error("truncated graph file: " + path);
}

template <typename T>
void write_array(std::ofstream& out, const std::vector<T>& v) {
    out.write(reinterpret_cast<const char*>(v.data()), static_cast<std::streamsize>(v.size() * sizeof(T)));
}

}  // namespace

uint32_t RoadGraph::nearest_node(double qlat, double qlon) const {
    // Equirectangular approximation: accurate enough to snap a point to a road
    // within a metro area.
    const double kx = std::cos(qlat * 3.14159265358979323846 / 180.0);
    uint32_t best = 0;
    double best_d2 = std::numeric_limits<double>::infinity();
    for (uint32_t v = 0; v < num_nodes(); ++v) {
        const double dx = (lon[v] - qlon) * kx;
        const double dy = lat[v] - qlat;
        const double d2 = dx * dx + dy * dy;
        if (d2 < best_d2) {
            best_d2 = d2;
            best = v;
        }
    }
    return best;
}

RoadGraph load_graph(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open graph file: " + path);

    char magic[8];
    in.read(magic, sizeof magic);
    const bool v2 = in && std::memcmp(magic, kMagicV2, sizeof magic) == 0;
    if (!v2 && (!in || std::memcmp(magic, kMagicV1, sizeof magic) != 0))
        throw std::runtime_error("not a crew-router graph file: " + path);

    uint64_t n = 0, m = 0;
    in.read(reinterpret_cast<char*>(&n), sizeof n);
    in.read(reinterpret_cast<char*>(&m), sizeof m);
    if (!in || n == 0 || n > std::numeric_limits<uint32_t>::max())
        throw std::runtime_error("bad graph header: " + path);

    RoadGraph g;
    read_array(in, g.lat, n, path);
    read_array(in, g.lon, n, path);
    read_array(in, g.offsets, n + 1, path);
    read_array(in, g.targets, m, path);
    read_array(in, g.seconds, m, path);
    if (v2) read_array(in, g.road_class, m, path);
    else g.road_class.assign(m, Local);

    if (g.offsets.front() != 0 || g.offsets.back() != m)
        throw std::runtime_error("bad CSR offsets: " + path);
    for (uint64_t u = 0; u < n; ++u)
        if (g.offsets[u] > g.offsets[u + 1]) throw std::runtime_error("CSR offsets not sorted: " + path);
    for (uint64_t e = 0; e < m; ++e) {
        if (g.targets[e] >= n) throw std::runtime_error("edge target out of range: " + path);
        if (!(g.seconds[e] >= 0.0f)) throw std::runtime_error("negative or NaN edge time: " + path);
        if (g.road_class[e] >= kNumRoadClasses) throw std::runtime_error("bad road class: " + path);
    }
    return g;
}

void save_graph(const RoadGraph& g, const std::string& path) {
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("cannot write graph file: " + path);
    const uint64_t n = g.num_nodes(), m = g.num_edges();
    if (g.road_class.size() != m) throw std::invalid_argument("road_class must have one entry per edge");
    out.write(kMagicV2, sizeof kMagicV2);
    out.write(reinterpret_cast<const char*>(&n), sizeof n);
    out.write(reinterpret_cast<const char*>(&m), sizeof m);
    write_array(out, g.lat);
    write_array(out, g.lon);
    write_array(out, g.offsets);
    write_array(out, g.targets);
    write_array(out, g.seconds);
    write_array(out, g.road_class);
    if (!out) throw std::runtime_error("failed writing graph file: " + path);
}
