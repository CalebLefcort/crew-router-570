#pragma once

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "graph.hpp"
#include "traffic.hpp"

constexpr float kUnreachable = std::numeric_limits<float>::infinity();

// Drive-time tables between the points of an instance, in seconds: one table
// per time slot (one slot when traffic is ignored). at(s, i, j) is the fastest
// drive from point i to point j at slot s's speeds; it can differ from
// at(s, j, i) because of one-way streets.
struct DriveMatrix {
    uint32_t n = 0;
    uint32_t slots = 1;
    int first_slot_min = 0;      // clock minute where slot 0 begins
    int slot_len_min = 24 * 60;
    std::vector<float> seconds;  // slots * n * n: slot-major, then row-major

    float at(uint32_t i, uint32_t j) const { return seconds[static_cast<size_t>(i) * n + j]; }
    float at(uint32_t slot, uint32_t i, uint32_t j) const {
        return seconds[(static_cast<size_t>(slot) * n + i) * n + j];
    }
};

enum class Schedule { Static, Dynamic };

// One Dijkstra search per (slot, point); each fills one row and stops as soon
// as every point has been reached. With a traffic profile there is one slot
// per profile hour, with every edge slowed by its road class's factor.
DriveMatrix build_drive_matrix_serial(const RoadGraph& g, const std::vector<uint32_t>& point_nodes,
                                      const TrafficProfile* traffic = nullptr);

// Same rows, computed by independent searches spread over OpenMP threads.
// The result is identical to the serial version.
DriveMatrix build_drive_matrix_parallel(const RoadGraph& g, const std::vector<uint32_t>& point_nodes,
                                        int threads, Schedule schedule, const TrafficProfile* traffic = nullptr);

// Problem::travel interpolates between slot midpoints, so a trip that gets
// more than one slot length faster from one slot to the next would let a
// crew arrive earlier by leaving later. This raises such later entries to
// "wait, then drive" (earlier time minus one slot length), which keeps
// arrival times in departure order. Both builders call it; returns the
// number of entries raised.
size_t enforce_fifo(DriveMatrix& m);

// Binary file layout (little-endian):
//   "CRMATRX2", uint64 n, uint32 slots, int32 first_slot_min, int32 slot_len_min,
//   float32 seconds[slots * n * n]
// Version 1 files ("CRMATRX1": uint64 n, then one table) load as a single slot.
DriveMatrix load_matrix(const std::string& path);
void save_matrix(const DriveMatrix& m, const std::string& path);
