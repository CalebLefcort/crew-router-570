#include "traffic.hpp"

#include <fstream>
#include <sstream>
#include <stdexcept>

TrafficProfile load_traffic_profile(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open traffic profile: " + path);

    TrafficProfile prof;
    std::string line;
    int line_no = 0;
    while (std::getline(in, line)) {
        ++line_no;
        if (line.empty() || line[0] == '#' || line.rfind("hour", 0) == 0) continue;
        auto fail = [&](const std::string& why) {
            throw std::runtime_error(path + ":" + std::to_string(line_no) + ": " + why);
        };

        std::stringstream row(line);
        std::string cell;
        if (!std::getline(row, cell, ',')) fail("missing hour");
        const int hour = std::stoi(cell);
        if (prof.factor.empty()) prof.first_hour = hour;
        else if (hour != prof.first_hour + prof.num_hours()) fail("hours must be consecutive");
        if (hour < 0 || hour > 23) fail("hour must be 0-23");

        std::array<float, kNumRoadClasses> f{};
        for (int c = 0; c < kNumRoadClasses; ++c) {
            if (!std::getline(row, cell, ',')) fail("expected a factor for each of the 6 road classes");
            f[c] = std::stof(cell);
            if (!(f[c] > 0.05f && f[c] <= 1.5f)) fail("speed factors must be between 0.05 and 1.5");
        }
        prof.factor.push_back(f);
    }
    if (prof.factor.empty()) throw std::runtime_error("traffic profile has no rows: " + path);
    return prof;
}
