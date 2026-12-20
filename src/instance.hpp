#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "graph.hpp"

enum class PointKind : uint8_t { Yard, Job, Home };

// A place on the map. Point 0 is the main yard, points 1 .. job_end()-1 are
// jobs, and any points after the jobs are extra places crews start or end at
// (other yards, crew members' homes).
struct Point {
    PointKind kind = PointKind::Job;
    uint32_t node = 0;      // nearest road-graph node
    double lat = 0.0;
    double lon = 0.0;
    int duration_min = 0;   // time on site; 0 for yards and homes
    int days_waiting = 0;   // days since the job was sold; negative = sold that many days from now
    int promised_day = -1;  // plan day the customer was promised (0 = tomorrow), or -1
    int earliest_min = -1;  // appointment window: arrive no earlier than this clock minute (-1 = none)...
    int latest_min = -1;    // ...and no later than this one (-1 = none); a crew that is early waits
    uint32_t skills = 0;    // skills or equipment the job needs (bit mask); a "two-person job" is one such bit
    int pinned_day = -1;    // plan day the job must be done on (customer's choice), or -1
};

// Who a crew is: where it starts and ends each day, what it can do, and the
// plan days it is off.
struct Crew {
    uint32_t start_point = 0;
    uint32_t end_point = 0;
    uint32_t skills = 0xFFFFFFFFu;
    std::vector<int> days_off;
    int end_min = -1;  // latest time back, minutes after midnight; -1 = the shift end
    double work_rate = 1.0;  // jobs take their standard time / work_rate (a bigger crew is faster)
};

struct Instance {
    int crews = 15;
    int shift_start_min = 8 * 60;  // minutes after midnight
    int shift_end_min = 17 * 60;
    // An unpaid lunch break taken after the first job that ends at or after
    // break_start_min (none if break_len_min is 0).
    int break_start_min = -1;
    int break_len_min = 0;
    std::vector<Point> points;     // points[0] is the main yard
    std::vector<Crew> crew_info;   // one per crew; empty = every crew starts and ends at point 0

    uint32_t job_end() const;      // index just past the last job
    size_t num_jobs() const { return job_end() - 1; }
    Crew crew(int c) const { return c < static_cast<int>(crew_info.size()) ? crew_info[c] : Crew{}; }
    std::vector<uint32_t> nodes() const;
};

struct InstanceOptions {
    int jobs = 100;
    int crews = 15;
    uint64_t seed = 1;
    double yard_lat = 47.5800;  // SODO, Seattle
    double yard_lon = -122.3350;
    // 30-150 minutes averages 90 on site, so a crew fits about 4-5 jobs a day.
    int min_duration_min = 30;
    int max_duration_min = 150;
    int duration_step_min = 15;
    int max_days_waiting = 30;
    // Optional constraints, all off by default:
    double window_share = 0.0;   // share of jobs with a 3-hour morning or afternoon appointment window
    int skill_kinds = 0;         // number of special skills; each job needs one with probability skill_share
    double skill_share = 0.0;    // and each crew has each skill with probability 1/2 (at least one crew has it)
    double big_job_share = 0.0;  // share of jobs that need a two-person crew (a skill only some crews have)
    double big_crew_share = 0.5; // share of crews that are two-person crews
    bool crews_from_home = false;  // each crew starts and ends at a home near the yard (within ~15 km)
    int extra_yards = 0;         // extra yards spread over the area; crews are split between the yards
    bool lunch = false;          // a 30-minute break after the first job ending at or after 11:30
};

// Jobs sit on distinct road-graph nodes drawn uniformly at random, so they are
// denser where the road network is denser.
Instance generate_instance(const RoadGraph& g, const InstanceOptions& opt);

// CSV with "# key=value" header comments and "# crew=..." lines; see
// save_instance for the columns. Older files with fewer columns still load.
Instance load_instance(const std::string& path);
void save_instance(const Instance& inst, const std::string& path);
