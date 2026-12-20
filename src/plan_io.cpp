#include "plan_io.hpp"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

Solution load_plan(const Problem& p, const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open plan file: " + path);
    Solution s = empty_solution(p);
    std::string line;
    for (uint32_t r = 0; std::getline(in, line); ++r) {
        if (r >= s.routes.size()) {
            if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
            throw std::runtime_error("plan file has more routes than the plan: " + path);
        }
        std::stringstream ss(line);
        uint32_t x;
        while (ss >> x) {
            if (x == 0 || x >= p.num_points() || s.route_of[x] != -1)
                throw std::runtime_error("plan file lists job " + std::to_string(x) + " twice or out of range");
            s.routes[r].stops.push_back(x);
            mark_scheduled(s, x, r);
        }
        refresh_route(p, s.routes[r]);
    }
    refresh_totals(p, s);
    return s;
}

void save_plan(const Solution& s, const std::string& path) {
    std::ofstream out(path);
    if (!out) throw std::runtime_error("cannot write plan file: " + path);
    for (const Route& r : s.routes) {
        for (size_t i = 0; i < r.stops.size(); ++i) out << (i ? " " : "") << r.stops[i];
        out << '\n';
    }
}

namespace {

std::string clock_time(double seconds_after_midnight) {
    const int m = static_cast<int>(std::lround(seconds_after_midnight / 60.0));
    char buf[16];
    std::snprintf(buf, sizeof buf, "%02d:%02d", m / 60, m % 60);
    return buf;
}

}  // namespace

void write_plan_csv(const Problem& p, const Solution& s, const std::string& path) {
    const Instance& inst = p.instance();
    // Crews start and end at a yard or at home: "point,kind".
    auto place = [&](uint32_t pt) {
        return std::to_string(pt) + (inst.points[pt].kind == PointKind::Home ? ",home" : ",yard");
    };
    std::ofstream out(path);
    if (!out) throw std::runtime_error("cannot write plan file: " + path);
    out << "day,crew,stop,point,kind,arrive,depart,drive_min,lat,lon,duration_min,days_waiting,promised_day\n"
        << std::fixed << std::setprecision(7);
    for (size_t r = 0; r < s.routes.size(); ++r) {
        const Route& R = s.routes[r];
        if (R.stops.empty()) continue;
        const std::string who = std::to_string(s.route_day[r] + 1) + ',' + std::to_string(r % p.crews() + 1) + ',';
        const Point& from = inst.points[R.start_point];
        out << who << "0," << place(R.start_point) << ",," << clock_time(R.leave_s[0]) << ",0," << from.lat << ','
            << from.lon << ",0,0,\n";
        uint32_t prev = R.start_point;
        for (size_t k = 0; k < R.stops.size(); ++k) {
            const uint32_t x = R.stops[k];
            const Point& pt = inst.points[x];
            const double leg = p.travel(prev, x, R.leave_s[k]);
            out << who << k + 1 << ',' << x << ",job," << clock_time(R.leave_s[k] + leg) << ','
                << clock_time(R.leave_s[k + 1]) << ',' << std::setprecision(1) << leg / 60.0 << std::setprecision(7)
                << ',' << pt.lat << ',' << pt.lon << ',' << pt.duration_min << ',' << pt.days_waiting << ','
                << (pt.promised_day >= 0 ? std::to_string(pt.promised_day + 1) : "") << '\n';
            prev = x;
        }
        const double home = R.end_s - R.leave_s.back();
        const Point& to = inst.points[R.end_point];
        out << who << R.stops.size() + 1 << ',' << place(R.end_point) << ',' << clock_time(R.end_s) << ",,"
            << std::setprecision(1) << home / 60.0 << std::setprecision(7) << ',' << to.lat << ',' << to.lon
            << ",0,0,\n";
    }
}
