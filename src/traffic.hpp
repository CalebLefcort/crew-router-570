#pragma once

#include <array>
#include <string>
#include <vector>

#include "graph.hpp"

// Typical speed as a fraction of free-flow speed, by hour of day and road
// class. 0.5 means traffic halves the speed, so trips take twice as long.
struct TrafficProfile {
    int first_hour = 0;
    std::vector<std::array<float, kNumRoadClasses>> factor;  // one row per hour from first_hour

    int num_hours() const { return static_cast<int>(factor.size()); }
};

// CSV: "# comment" lines, a header starting with "hour", then one row per
// consecutive hour: hour,motorway,trunk,primary,secondary,tertiary,local
TrafficProfile load_traffic_profile(const std::string& path);
