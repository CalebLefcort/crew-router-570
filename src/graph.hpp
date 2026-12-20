#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Road types that slow down differently in traffic.
enum RoadClass : uint8_t { Motorway, Trunk, Primary, Secondary, Tertiary, Local, kNumRoadClasses };

// Directed road graph in compressed sparse row (CSR) form.
// Edges leaving node u are targets[offsets[u] .. offsets[u + 1]).
// Edge weights are free-flow drive times in seconds.
struct RoadGraph {
    std::vector<double> lat;
    std::vector<double> lon;
    std::vector<uint64_t> offsets;     // num_nodes + 1 entries
    std::vector<uint32_t> targets;     // num_edges entries
    std::vector<float> seconds;        // num_edges entries
    std::vector<uint8_t> road_class;   // num_edges entries, RoadClass values

    uint32_t num_nodes() const { return static_cast<uint32_t>(lat.size()); }
    uint64_t num_edges() const { return targets.size(); }

    // Node closest to (lat, lon) by straight-line distance.
    uint32_t nearest_node(double lat, double lon) const;
};

// Binary file layout (little-endian):
//   "CRGRAPH2", uint64 num_nodes, uint64 num_edges,
//   float64 lat[n], float64 lon[n], uint64 offsets[n + 1],
//   uint32 targets[m], float32 seconds[m], uint8 road_class[m]
// Version 1 files ("CRGRAPH1") have no road_class; every edge loads as Local.
RoadGraph load_graph(const std::string& path);
void save_graph(const RoadGraph& g, const std::string& path);
