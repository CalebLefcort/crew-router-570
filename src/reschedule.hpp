#pragma once

#include <string>
#include <vector>

#include "problem.hpp"

// Repairing a plan after something changes, without re-planning everything.
//
// Each event first changes the plan directly (a job comes out, a crew-day is
// emptied, a crew's day is cut at the current time). Then only the crew-days
// it touched are re-optimized, with the backlog available to fill freed time,
// and jobs from later days may be pulled forward into it. A job that no
// longer fits on its day goes to its cheapest place anywhere in the plan. The
// result lists every job whose date, crew or arrival time changed.
enum class EventKind {
    Cancel,    // the customer cancels `job`
    MoveDate,  // the customer wants `job` on `day` (it is pinned there; the Problem must say so)
    CrewOut,   // `crew` cannot work on `day`
    Overrun,   // on day 0, at clock time `now_s`, `job` is running `extra_s` longer than planned
    NewJob,    // `job` was just sold: give it the cheapest place in the plan
};

struct Event {
    EventKind kind = EventKind::NewJob;
    uint32_t job = 0;
    int day = 0;
    int crew = 0;
    double now_s = 0.0;
    double extra_s = 0.0;
};

struct RepairOptions {
    long iterations = 20;  // improvement rounds on the touched crew-days after the first fix
    uint64_t seed = 1;
};

struct Change {
    uint32_t job;
    int old_day, old_crew;  // -1: not in the plan
    int new_day, new_crew;
    double old_arrive_s, new_arrive_s;  // clock time the crew gets there (NaN if not in the plan)
};

struct RepairResult {
    Solution plan;
    std::vector<Change> changes;  // jobs whose day or crew changed, or whose arrival moved by more than 30 min
    std::vector<int> touched_routes;
    double seconds = 0.0;
    double cost_before = 0.0, cost_after = 0.0;
};

// `plan` is a valid full plan under `p`. For MoveDate, `p` must already pin
// the job to its new day; for CrewOut, the crew-day is locked whether or not
// `p` lists it as a day off. Cancelled jobs, and for Overrun the day-0 stops a
// crew has already started, leave the plan (they are out of scope in the
// result). For Overrun, the returned plan's day-0 routes hold only the rest of
// each crew's day, starting from the stop it is at, when it will be free
// there; `day0_started`, if given, receives the stops each crew has started.
RepairResult repair(const Problem& p, const Solution& plan, const Event& ev, const RepairOptions& opt,
                    std::vector<std::vector<uint32_t>>* day0_started = nullptr);

// Clock time each crew arrives at each job (NaN for jobs not in a route).
std::vector<double> arrival_times(const Problem& p, const Solution& s);

// Jobs whose day or crew differ between two plans, or whose arrival moved by
// more than notice_s. Jobs out of scope in `after` are not listed.
std::vector<Change> plan_changes(const Problem& p, const Solution& before, const Solution& after,
                                 double notice_s = 1800.0);
