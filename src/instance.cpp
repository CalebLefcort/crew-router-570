#include "instance.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <numeric>
#include <random>
#include <sstream>
#include <stdexcept>

namespace {

constexpr uint32_t kBigCrewSkill = 1u << 30;  // "two-person crew"

const char* kind_name(PointKind k) { return k == PointKind::Yard ? "yard" : k == PointKind::Home ? "home" : "job"; }

double km_between(const RoadGraph& g, uint32_t a, uint32_t b) {
    const double kx = std::cos(g.lat[a] * 3.14159265358979323846 / 180.0);
    const double dx = (g.lon[a] - g.lon[b]) * kx * 111.32, dy = (g.lat[a] - g.lat[b]) * 111.32;
    return std::sqrt(dx * dx + dy * dy);
}

}  // namespace

uint32_t Instance::job_end() const {
    uint32_t i = 1;
    while (i < points.size() && points[i].kind == PointKind::Job) ++i;
    return i;
}

std::vector<uint32_t> Instance::nodes() const {
    std::vector<uint32_t> out;
    out.reserve(points.size());
    for (const Point& p : points) out.push_back(p.node);
    return out;
}

Instance generate_instance(const RoadGraph& g, const InstanceOptions& opt) {
    if (opt.jobs < 1) throw std::invalid_argument("need at least one job");
    if (opt.crews < 1) throw std::invalid_argument("need at least one crew");
    if (opt.min_duration_min <= 0 || opt.max_duration_min < opt.min_duration_min || opt.duration_step_min <= 0)
        throw std::invalid_argument("bad job duration range");
    const int extra_places = std::max(0, opt.extra_yards) + (opt.crews_from_home ? opt.crews : 0);
    if (static_cast<uint64_t>(opt.jobs) + extra_places >= g.num_nodes())
        throw std::invalid_argument("more points than road-graph nodes");

    std::mt19937_64 rng(opt.seed);
    Instance inst;
    inst.crews = opt.crews;

    Point yard;
    yard.kind = PointKind::Yard;
    yard.node = g.nearest_node(opt.yard_lat, opt.yard_lon);
    yard.lat = g.lat[yard.node];
    yard.lon = g.lon[yard.node];
    inst.points.push_back(yard);

    // Partial Fisher-Yates shuffle over all nodes except the yard's.
    std::vector<uint32_t> candidates(g.num_nodes());
    std::iota(candidates.begin(), candidates.end(), 0u);
    std::swap(candidates[yard.node], candidates.back());
    candidates.pop_back();
    size_t used = 0;
    auto take = [&](uint32_t node_index_in_tail) {
        std::swap(candidates[used], candidates[node_index_in_tail]);
        return candidates[used++];
    };
    auto random_node = [&] { return take(std::uniform_int_distribution<size_t>(used, candidates.size() - 1)(rng)); };

    const int duration_steps = (opt.max_duration_min - opt.min_duration_min) / opt.duration_step_min;
    std::uniform_int_distribution<int> duration_dist(0, duration_steps);
    std::uniform_int_distribution<int> wait_dist(0, opt.max_days_waiting);
    for (int i = 0; i < opt.jobs; ++i) {
        Point job;
        job.node = random_node();
        job.lat = g.lat[job.node];
        job.lon = g.lon[job.node];
        job.duration_min = opt.min_duration_min + duration_dist(rng) * opt.duration_step_min;
        job.days_waiting = wait_dist(rng);
        inst.points.push_back(job);
    }

    // Optional constraints. Their random draws come after the jobs, so a run with
    // every option off gives the same instance as before they existed.
    std::uniform_real_distribution<double> coin(0.0, 1.0);
    for (uint32_t j = 1; j < inst.points.size(); ++j) {
        Point& job = inst.points[j];
        if (opt.window_share > 0.0 && coin(rng) < opt.window_share) {
            const bool morning = coin(rng) < 0.5;
            job.earliest_min = morning ? 8 * 60 : 13 * 60;
            job.latest_min = job.earliest_min + 3 * 60;
        }
        if (opt.skill_kinds > 0 && coin(rng) < opt.skill_share)
            job.skills |= 1u << std::uniform_int_distribution<int>(0, opt.skill_kinds - 1)(rng);
        if (opt.big_job_share > 0.0 && coin(rng) < opt.big_job_share) job.skills |= kBigCrewSkill;
    }
    if (opt.lunch) {
        inst.break_start_min = 11 * 60 + 30;
        inst.break_len_min = 30;
    }

    const bool special_crews = opt.skill_kinds > 0 || opt.big_job_share > 0.0 || opt.crews_from_home ||
                               opt.extra_yards > 0;
    if (!special_crews) return inst;

    std::vector<uint32_t> yards{0};
    for (int y = 0; y < opt.extra_yards; ++y) {
        Point p;
        p.kind = PointKind::Yard;
        p.node = random_node();
        p.lat = g.lat[p.node];
        p.lon = g.lon[p.node];
        yards.push_back(static_cast<uint32_t>(inst.points.size()));
        inst.points.push_back(p);
    }
    inst.crew_info.resize(opt.crews);
    for (int c = 0; c < opt.crews; ++c) {
        Crew& crew = inst.crew_info[c];
        const uint32_t base = yards[c % yards.size()];
        crew.start_point = crew.end_point = base;
        if (opt.crews_from_home) {  // a home within about 15 km of the crew's yard
            const uint32_t base_node = inst.points[base].node;
            uint32_t node = 0;
            for (int tries = 0; tries < 10000; ++tries) {
                const size_t k = std::uniform_int_distribution<size_t>(used, candidates.size() - 1)(rng);
                if (km_between(g, candidates[k], base_node) <= 15.0 || tries == 9999) {
                    node = take(static_cast<uint32_t>(k));
                    break;
                }
            }
            Point home;
            home.kind = PointKind::Home;
            home.node = node;
            home.lat = g.lat[node];
            home.lon = g.lon[node];
            crew.start_point = crew.end_point = static_cast<uint32_t>(inst.points.size());
            inst.points.push_back(home);
        }
        if (opt.skill_kinds > 0 || opt.big_job_share > 0.0) {
            crew.skills = 0;
            for (int s = 0; s < opt.skill_kinds; ++s)
                if (coin(rng) < 0.5) crew.skills |= 1u << s;
            if (coin(rng) < opt.big_crew_share) crew.skills |= kBigCrewSkill;
        }
    }
    // Every skill some job needs is held by at least one crew.
    if (opt.skill_kinds > 0 || opt.big_job_share > 0.0) {
        uint32_t needed = 0, held = 0;
        for (uint32_t j = 1; j < inst.job_end(); ++j) needed |= inst.points[j].skills;
        for (const Crew& c : inst.crew_info) held |= c.skills;
        for (int bit = 0; bit < 32; ++bit)
            if ((needed >> bit & 1u) && !(held >> bit & 1u))
                inst.crew_info[std::uniform_int_distribution<int>(0, opt.crews - 1)(rng)].skills |= 1u << bit;
    }
    return inst;
}

void save_instance(const Instance& inst, const std::string& path) {
    std::ofstream out(path);
    if (!out) throw std::runtime_error("cannot write instance file: " + path);
    out << "# crew-router instance v2\n"
        << "# crews=" << inst.crews << "\n"
        << "# shift_start_min=" << inst.shift_start_min << "\n"
        << "# shift_end_min=" << inst.shift_end_min << "\n";
    if (inst.break_len_min > 0)
        out << "# break_start_min=" << inst.break_start_min << "\n# break_len_min=" << inst.break_len_min << "\n";
    for (size_t c = 0; c < inst.crew_info.size(); ++c) {
        const Crew& cr = inst.crew_info[c];
        out << "# crew=" << c << ",start=" << cr.start_point << ",end=" << cr.end_point << ",skills=" << cr.skills
            << ",off=";
        for (size_t k = 0; k < cr.days_off.size(); ++k) out << (k ? ";" : "") << cr.days_off[k];
        if (cr.end_min >= 0) out << ",end_min=" << cr.end_min;
        if (cr.work_rate != 1.0) out << ",rate=" << cr.work_rate;
        out << "\n";
    }
    out << "index,kind,node,lat,lon,duration_min,days_waiting,promised_day,earliest_min,latest_min,skills,pinned_day\n";
    out << std::fixed << std::setprecision(7);
    for (size_t i = 0; i < inst.points.size(); ++i) {
        const Point& p = inst.points[i];
        out << i << ',' << kind_name(p.kind) << ',' << p.node << ',' << p.lat << ',' << p.lon << ',' << p.duration_min
            << ',' << p.days_waiting << ',' << p.promised_day << ',' << p.earliest_min << ',' << p.latest_min << ','
            << p.skills << ',' << p.pinned_day << '\n';
    }
    if (!out) throw std::runtime_error("failed writing instance file: " + path);
}

Instance load_instance(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open instance file: " + path);

    Instance inst;
    std::string line;
    int line_no = 0;
    auto fail = [&](const std::string& why) {
        throw std::runtime_error(path + ":" + std::to_string(line_no) + ": " + why);
    };

    bool past_jobs = false;
    while (std::getline(in, line)) {
        ++line_no;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.rfind("index,", 0) == 0) continue;
        if (line[0] == '#') {
            if (line.rfind("# crew=", 0) == 0) {  // # crew=3,start=0,end=0,skills=5,off=2;7[,end_min=1080][,rate=1.2]
                Crew c;
                std::stringstream ss(line.substr(2));
                std::string field;
                while (std::getline(ss, field, ',')) {
                    const auto eq = field.find('=');
                    if (eq == std::string::npos) fail("bad crew line");
                    const std::string key = field.substr(0, eq), value = field.substr(eq + 1);
                    if (key == "start") c.start_point = static_cast<uint32_t>(std::stoul(value));
                    else if (key == "end") c.end_point = static_cast<uint32_t>(std::stoul(value));
                    else if (key == "skills") c.skills = static_cast<uint32_t>(std::stoul(value));
                    else if (key == "end_min") c.end_min = std::stoi(value);
                    else if (key == "rate") c.work_rate = std::stod(value);
                    else if (key == "off") {
                        std::stringstream days(value);
                        std::string d;
                        while (std::getline(days, d, ';'))
                            if (!d.empty()) c.days_off.push_back(std::stoi(d));
                    }
                }
                inst.crew_info.push_back(c);
                continue;
            }
            const auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string key = line.substr(2, eq - 2);
            const int value = std::stoi(line.substr(eq + 1));
            if (key == "crews") inst.crews = value;
            else if (key == "shift_start_min") inst.shift_start_min = value;
            else if (key == "shift_end_min") inst.shift_end_min = value;
            else if (key == "break_start_min") inst.break_start_min = value;
            else if (key == "break_len_min") inst.break_len_min = value;
            continue;
        }

        std::vector<std::string> col;
        {
            std::stringstream row(line);
            std::string cell;
            while (std::getline(row, cell, ',')) col.push_back(cell);
        }
        if (col.size() < 7) fail("expected at least 7 columns");
        auto opt_int = [&](size_t k, int fallback) { return k < col.size() && !col[k].empty() ? std::stoi(col[k]) : fallback; };
        if (std::stoul(col[0]) != inst.points.size()) fail("point indices must run 0, 1, 2, ...");

        Point p;
        const std::string& kind = col[1];
        p.kind = kind == "yard" ? PointKind::Yard : kind == "home" ? PointKind::Home : PointKind::Job;
        if (kind != "yard" && kind != "home" && kind != "job") fail("kind must be yard, job or home");
        if (inst.points.empty() != (p.kind == PointKind::Yard && inst.points.empty()))
            fail("point 0 must be the main yard");
        if (!inst.points.empty() && p.kind == PointKind::Job && past_jobs)
            fail("jobs must come before extra yards and homes");
        if (!inst.points.empty() && p.kind != PointKind::Job) past_jobs = true;
        p.node = static_cast<uint32_t>(std::stoul(col[2]));
        p.lat = std::stod(col[3]);
        p.lon = std::stod(col[4]);
        p.duration_min = std::stoi(col[5]);
        p.days_waiting = std::stoi(col[6]);
        p.promised_day = opt_int(7, -1);
        p.earliest_min = opt_int(8, -1);
        p.latest_min = opt_int(9, -1);
        p.skills = col.size() > 10 && !col[10].empty() ? static_cast<uint32_t>(std::stoul(col[10])) : 0u;
        p.pinned_day = opt_int(11, -1);
        inst.points.push_back(p);
    }
    if (inst.points.empty()) fail("no points");
    if (inst.crews < 1 || inst.shift_end_min <= inst.shift_start_min) fail("bad crews or shift header");
    if (!inst.crew_info.empty() && static_cast<int>(inst.crew_info.size()) != inst.crews)
        fail("crew lines must describe every crew");
    for (const Crew& c : inst.crew_info)
        if (c.start_point >= inst.points.size() || c.end_point >= inst.points.size() ||
            (c.start_point != 0 && c.start_point < inst.job_end()) || (c.end_point != 0 && c.end_point < inst.job_end()))
            fail("a crew starts or ends at a job, or at a point that does not exist");
    return inst;
}
