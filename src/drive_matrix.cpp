#include "drive_matrix.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <functional>
#include <stdexcept>
#include <utility>

namespace {

// For each graph node, the points sitting on it, as a linked list:
// first[node] -> next[point] -> ... -> -1. Several points may share a node.
struct PointIndex {
    std::vector<int32_t> first;
    std::vector<int32_t> next;

    PointIndex(const RoadGraph& g, const std::vector<uint32_t>& point_nodes)
        : first(g.num_nodes(), -1), next(point_nodes.size(), -1) {
        for (size_t p = 0; p < point_nodes.size(); ++p) {
            const uint32_t v = point_nodes[p];
            if (v >= g.num_nodes()) throw std::out_of_range("point node outside the road graph");
            next[p] = first[v];
            first[v] = static_cast<int32_t>(p);
        }
    }
};

// Per-thread scratch space for Dijkstra. Only the nodes a search touches are
// reset afterwards, so one search costs time proportional to what it explored.
class DijkstraWorkspace {
public:
    explicit DijkstraWorkspace(uint32_t num_nodes) : dist_(num_nodes, kUnreachable), settled_(num_nodes, 0) {}

    // weights[e] is the drive time of edge e for this search.
    void fill_row(const RoadGraph& g, const float* weights, const PointIndex& index, uint32_t source, float* row) {
        const size_t num_points = index.next.size();
        std::fill(row, row + num_points, kUnreachable);
        size_t remaining = num_points;

        visit(source, 0.0f);
        while (!heap_.empty() && remaining > 0) {
            std::pop_heap(heap_.begin(), heap_.end(), std::greater<>());
            const auto [d, u] = heap_.back();
            heap_.pop_back();
            if (settled_[u]) continue;  // stale heap entry
            settled_[u] = 1;

            for (int32_t p = index.first[u]; p != -1; p = index.next[p]) {
                row[p] = d;
                --remaining;
            }
            for (uint64_t e = g.offsets[u]; e < g.offsets[u + 1]; ++e) {
                const uint32_t v = g.targets[e];
                const float nd = d + weights[e];
                if (nd < dist_[v]) visit(v, nd);
            }
        }

        for (uint32_t v : touched_) {
            dist_[v] = kUnreachable;
            settled_[v] = 0;
        }
        touched_.clear();
        heap_.clear();
    }

private:
    void visit(uint32_t v, float d) {
        if (dist_[v] == kUnreachable) touched_.push_back(v);
        dist_[v] = d;
        heap_.emplace_back(d, v);
        std::push_heap(heap_.begin(), heap_.end(), std::greater<>());
    }

    std::vector<float> dist_;
    std::vector<uint8_t> settled_;
    std::vector<uint32_t> touched_;
    std::vector<std::pair<float, uint32_t>> heap_;
};

// Edge weights for every slot, slot-major. Without traffic there is one slot
// of free-flow times; with it, one slot per profile hour.
struct SlotWeights {
    std::vector<float> weights;
    uint32_t slots = 1;
    int first_slot_min = 0;
    int slot_len_min = 24 * 60;

    SlotWeights(const RoadGraph& g, const TrafficProfile* traffic) {
        if (!traffic) {
            weights = g.seconds;
            return;
        }
        slots = static_cast<uint32_t>(traffic->num_hours());
        first_slot_min = traffic->first_hour * 60;
        slot_len_min = 60;
        weights.resize(slots * g.num_edges());
        for (uint32_t s = 0; s < slots; ++s)
            for (uint64_t e = 0; e < g.num_edges(); ++e)
                weights[s * g.num_edges() + e] = g.seconds[e] / traffic->factor[s][g.road_class[e]];
    }

    const float* slot(const RoadGraph& g, uint32_t s) const { return &weights[s * g.num_edges()]; }
};

DriveMatrix allocate(const std::vector<uint32_t>& point_nodes, const SlotWeights& w) {
    DriveMatrix m;
    m.n = static_cast<uint32_t>(point_nodes.size());
    m.slots = w.slots;
    m.first_slot_min = w.first_slot_min;
    m.slot_len_min = w.slot_len_min;
    m.seconds.resize(static_cast<size_t>(m.slots) * m.n * m.n);
    return m;
}

}  // namespace

size_t enforce_fifo(DriveMatrix& m) {
    const size_t nn = static_cast<size_t>(m.n) * m.n;
    const float slot_s = m.slot_len_min * 60.0f;
    size_t raised = 0;
    for (uint32_t s = 1; s < m.slots; ++s) {
        const float* prev = &m.seconds[(s - 1) * nn];
        float* cur = &m.seconds[s * nn];
        for (size_t k = 0; k < nn; ++k)
            if (cur[k] < prev[k] - slot_s) {
                cur[k] = prev[k] - slot_s;
                ++raised;
            }
    }
    return raised;
}

DriveMatrix build_drive_matrix_serial(const RoadGraph& g, const std::vector<uint32_t>& point_nodes,
                                      const TrafficProfile* traffic) {
    const PointIndex index(g, point_nodes);
    const SlotWeights w(g, traffic);
    DriveMatrix m = allocate(point_nodes, w);
    DijkstraWorkspace ws(g.num_nodes());
    const size_t n = m.n;
    for (uint32_t s = 0; s < m.slots; ++s)
        for (size_t i = 0; i < n; ++i)
            ws.fill_row(g, w.slot(g, s), index, point_nodes[i], &m.seconds[(s * n + i) * n]);
    enforce_fifo(m);
    return m;
}

DriveMatrix build_drive_matrix_parallel(const RoadGraph& g, const std::vector<uint32_t>& point_nodes, int threads,
                                        Schedule schedule, const TrafficProfile* traffic) {
    const PointIndex index(g, point_nodes);
    const SlotWeights w(g, traffic);
    DriveMatrix m = allocate(point_nodes, w);
    const int64_t n = m.n;
    const int64_t rows = static_cast<int64_t>(m.slots) * n;  // one search per (slot, point)

#pragma omp parallel num_threads(threads)
    {
        DijkstraWorkspace ws(g.num_nodes());
        auto fill = [&](int64_t r) { ws.fill_row(g, w.slot(g, r / n), index, point_nodes[r % n], &m.seconds[r * n]); };
        if (schedule == Schedule::Dynamic) {
#pragma omp for schedule(dynamic, 1)
            for (int64_t r = 0; r < rows; ++r) fill(r);
        } else {
#pragma omp for schedule(static)
            for (int64_t r = 0; r < rows; ++r) fill(r);
        }
    }
    enforce_fifo(m);
    return m;
}

namespace {
const char kMagicV1[8] = {'C', 'R', 'M', 'A', 'T', 'R', 'X', '1'};
const char kMagicV2[8] = {'C', 'R', 'M', 'A', 'T', 'R', 'X', '2'};
}  // namespace

void save_matrix(const DriveMatrix& m, const std::string& path) {
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("cannot write matrix file: " + path);
    const uint64_t n = m.n;
    const uint32_t slots = m.slots;
    const int32_t first = m.first_slot_min, len = m.slot_len_min;
    out.write(kMagicV2, sizeof kMagicV2);
    out.write(reinterpret_cast<const char*>(&n), sizeof n);
    out.write(reinterpret_cast<const char*>(&slots), sizeof slots);
    out.write(reinterpret_cast<const char*>(&first), sizeof first);
    out.write(reinterpret_cast<const char*>(&len), sizeof len);
    out.write(reinterpret_cast<const char*>(m.seconds.data()),
              static_cast<std::streamsize>(m.seconds.size() * sizeof(float)));
    if (!out) throw std::runtime_error("failed writing matrix file: " + path);
}

DriveMatrix load_matrix(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open matrix file: " + path);
    char magic[8];
    uint64_t n = 0;
    in.read(magic, sizeof magic);
    in.read(reinterpret_cast<char*>(&n), sizeof n);
    const bool v2 = in && std::memcmp(magic, kMagicV2, sizeof magic) == 0;
    if (!v2 && (!in || std::memcmp(magic, kMagicV1, sizeof magic) != 0))
        throw std::runtime_error("not a matrix file: " + path);

    DriveMatrix m;
    m.n = static_cast<uint32_t>(n);
    if (v2) {
        int32_t first = 0, len = 0;
        in.read(reinterpret_cast<char*>(&m.slots), sizeof m.slots);
        in.read(reinterpret_cast<char*>(&first), sizeof first);
        in.read(reinterpret_cast<char*>(&len), sizeof len);
        if (!in || m.slots == 0 || len <= 0) throw std::runtime_error("bad matrix header: " + path);
        m.first_slot_min = first;
        m.slot_len_min = len;
    }
    const size_t count = static_cast<size_t>(m.slots) * n * n;
    m.seconds.resize(count);
    in.read(reinterpret_cast<char*>(m.seconds.data()), static_cast<std::streamsize>(count * sizeof(float)));
    if (!in) throw std::runtime_error("truncated matrix file: " + path);
    return m;
}
