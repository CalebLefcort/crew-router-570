#pragma once

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "drive_matrix.hpp"
#include "instance.hpp"

// The goal is to keep crews working: every minute a crew is not on a job is
// waste. Jobs are priced the same per minute. Over a plan of `days` workdays
// (day 0 = tomorrow), each job costs, in work-minutes:
//   done on day d:   lambda * d                   (it waits d more days)
//   left out:        its length + lambda * (days_waiting + days)
//   moved off its promised day, or left out while promised: + move_promised_min
//   done after its must-do deadline, done on a day other than its pinned day,
//   or left out when either falls inside the plan: a penalty far larger than
//   any day of work
// where the deadline is day must_do_days - days_waiting. Driving costs
// drive_weight per minute on top (fuel, wear), so of two plans that bill the
// same, the one with less driving wins. With days = 1 this is a one-day plan.
struct ObjectiveParams {
    double drive_weight = 0.1;
    double lambda = 2.0;              // priority per day a job waits, in work-minutes
    int must_do_days = 30;            // jobs may wait at most this many days in total
    int days = 1;                     // workdays in the plan
    double move_promised_min = 60.0;  // cost of breaking a promised date
};

constexpr double kNever = std::numeric_limits<double>::infinity();

// Read-only view of a planning problem. Times are in seconds; clock times are
// seconds after midnight.
class Problem {
public:
    Problem(const Instance& inst, const DriveMatrix& matrix, const ObjectiveParams& obj);

    uint32_t num_points() const { return n_; }
    uint32_t job_end() const { return job_end_; }  // jobs are points 1 .. job_end()-1
    int crews() const { return crews_; }
    int days() const { return days_; }
    int num_routes() const { return days_ * crews_; }  // route r is crew r % crews on day r / crews
    double start_s() const { return start_s_; }  // shift start
    double end_s() const { return end_s_; }      // crews must be back
    double shift_s() const { return end_s_ - start_s_; }
    double drive_weight() const { return drive_weight_; }
    bool time_dependent() const { return slots_ > 1; }
    // True when a route's later stops take just as long whenever they start:
    // no traffic, no appointment windows, no lunch break. eval_route then
    // takes a shortcut.
    bool simple() const { return simple_; }
    // With appointment windows a crew may wait, so adding a stop can lengthen
    // the day by less than the stop takes; move scoring then skips its
    // "does it fit at all" shortcut.
    bool has_windows() const { return windows_; }

    // Drive time from i to j leaving at clock time t. With traffic, the time
    // is interpolated between the hourly tables' midpoints, so leaving later
    // never means arriving earlier.
    double travel(uint32_t i, uint32_t j, double t) const {
        if (slots_ == 1) return table(0, i, j);
        const double x = (t - first_mid_s_) / slot_len_s_;
        if (x <= 0.0) return table(0, i, j);
        if (x >= slots_ - 1) return table(slots_ - 1, i, j);
        const uint32_t k = static_cast<uint32_t>(x);
        const double f = x - k;
        return (1.0 - f) * table(k, i, j) + f * table(k + 1, i, j);
    }
    // A representative drive time, for judging which jobs are near each other.
    double typical(uint32_t i, uint32_t j) const { return travel(i, j, 0.5 * (start_s_ + end_s_)); }

    double service(uint32_t p) const { return service_s_[p]; }
    double earliest(uint32_t p) const { return earliest_s_[p]; }  // -inf if no window
    double latest(uint32_t p) const { return latest_s_[p]; }      // +inf if no window
    double break_start_s() const { return break_start_s_; }
    double break_len_s() const { return break_len_s_; }           // 0 = no lunch break
    uint32_t job_skills(uint32_t p) const { return skills_[p]; }

    // Cost in seconds of doing job p on plan day `day`, or of leaving it out
    // of the plan when day is -1 (see ObjectiveParams).
    double job_cost(uint32_t p, int day) const {
        if (day < 0) return unscheduled_s_[p];
        double c = lambda_s_ * day;
        if (promised_[p] >= 0 && promised_[p] != day) c += move_promised_s_;
        if (day > deadline_[p]) c += kMustDoPenaltyS;
        if (pinned_[p] >= 0 && pinned_[p] != day) c += kMustDoPenaltyS;
        return c;
    }
    // Last plan day job p may be done on without breaking the must-do limit.
    int deadline(uint32_t p) const { return deadline_[p]; }
    bool must_do(uint32_t p) const { return deadline_[p] < days_; }

    // The crew-day behind route r of a full plan.
    uint32_t route_start_point(int r) const { return crew_[r % crews_].start_point; }
    uint32_t route_end_point(int r) const { return crew_[r % crews_].end_point; }
    uint32_t route_skills(int r) const { return crew_[r % crews_].skills; }
    bool route_available(int r) const { return available_[r]; }
    double route_work_rate(int r) const { return crew_[r % crews_].work_rate; }
    // When the crew must be back: its own hours if it has them, else the shift end.
    double route_latest_end_s(int r) const {
        const int m = crew_[r % crews_].end_min;
        return m >= 0 ? m * 60.0 : end_s_;
    }

    const Instance& instance() const { return inst_; }

    static constexpr double kMustDoPenaltyS = 1e7;  // far more than any day of work

    // Raw views for the GPU scorer, which mirrors travel() and job_cost().
    const float* tables() const { return drive_; }
    uint32_t slots() const { return slots_; }
    double first_mid_s() const { return first_mid_s_; }
    double slot_len_s() const { return slot_len_s_; }
    double lambda_s() const { return lambda_s_; }
    double move_promised_s() const { return move_promised_s_; }
    int promised(uint32_t p) const { return promised_[p]; }
    int pinned(uint32_t p) const { return pinned_[p]; }
    double unscheduled_cost(uint32_t p) const { return unscheduled_s_[p]; }

private:
    double table(uint32_t slot, uint32_t i, uint32_t j) const {
        return drive_[(static_cast<size_t>(slot) * n_ + i) * n_ + j];
    }

    const Instance& inst_;
    uint32_t n_, job_end_;
    int crews_;
    int days_;
    double start_s_, end_s_;
    double drive_weight_;
    double lambda_s_, move_promised_s_;
    double break_start_s_, break_len_s_;
    bool simple_, windows_;
    uint32_t slots_;
    double first_mid_s_, slot_len_s_;
    const float* drive_;
    std::vector<double> service_s_, earliest_s_, latest_s_;
    std::vector<double> unscheduled_s_;
    std::vector<int> deadline_, promised_, pinned_;
    std::vector<uint32_t> skills_;
    std::vector<Crew> crew_;
    std::vector<uint8_t> available_;  // per route
};

// One crew-day: start_point -> stops... -> end_point, leaving at start_s
// (normally the yard or the crew's home at the shift start; for a re-plan in
// the middle of the day, wherever the crew is when it is next free).
// Gap k is the drive into stops[k] (gap stops.size() is the drive home);
// leave_s[k], drive_at_s[k] and break_done[k] are the clock time, the drive so
// far and whether lunch is already taken when the crew sets off on gap k. At a
// stop the crew waits for its window to open, works, then takes lunch if it is
// due. refresh_route recomputes the derived fields; end_s is kNever if a
// window is missed.
struct Route {
    std::vector<uint32_t> stops;
    uint32_t start_point = 0;
    uint32_t end_point = 0;
    double start_s = 0.0;
    uint32_t skills = 0xFFFFFFFFu;
    bool lunch_done = false;  // lunch already taken before start_s (mid-day re-plan)
    double latest_end_s = -1.0;  // when the crew must be back; < 0 = the shift end
    double work_rate = 1.0;      // a job takes its standard time / work_rate on this route
    std::vector<double> leave_s;
    std::vector<double> drive_at_s;
    std::vector<uint8_t> break_done;
    double drive_s = 0.0;
    double service_s = 0.0;
    double end_s = 0.0;  // clock time back at the end point (start_s if idle)
};

// The result of driving a route that keeps stops[0 .. keep), then visits
// middle[0 .. middle_len), then resumes with stops[resume ..]. end_s is
// kNever if an appointment window would be missed.
struct RouteEval {
    double drive_s;
    double end_s;
};
RouteEval eval_route(const Problem& p, const Route& r, uint32_t keep, const uint32_t* middle, uint32_t middle_len,
                     uint32_t resume);

// A plan, or one piece of a plan. A full plan has one route per crew-day;
// a piece (see decompose.hpp) holds only some routes and some jobs, and the
// other jobs are marked kOutOfScope so nothing in the piece counts or moves them.
struct Solution {
    static constexpr int32_t kOutOfScope = -2;

    std::vector<Route> routes;
    std::vector<int> route_day;           // per route: plan day
    std::vector<uint8_t> route_locked;    // per route: 1 = frozen or crew off, no move may touch it
    std::vector<int32_t> route_of;        // per point: route index, -1 if unscheduled, or kOutOfScope
    std::vector<uint32_t> unscheduled;    // in-scope jobs in no route, in no particular order
    std::vector<int32_t> unscheduled_pos; // per point: index into unscheduled, or -1
    uint32_t job_end = 1;                 // jobs are points 1 .. job_end-1
    double drive_s = 0.0;
    double penalty_s = 0.0;               // sum of job_cost over in-scope jobs
    double drive_weight = 1.0;

    double cost() const { return drive_weight * drive_s + penalty_s; }
    int day_of_job(uint32_t job) const { return route_of[job] >= 0 ? route_day[route_of[job]] : -1; }
    size_t num_scheduled() const;
};

// Every job unscheduled, every crew idle on every day of the plan; crew-days
// a crew has off are locked.
Solution empty_solution(const Problem& p);

// When route r's crew must be back, and whether a route ending at end_s
// (kNever if a window is missed) is back in time.
double latest_end(const Problem& p, const Route& r);
bool fits_shift(const Problem& p, const Route& r, double end_s);
bool can_do(const Problem& p, uint32_t job, const Route& r);  // the crew has every skill the job needs
void refresh_route(const Problem& p, Route& r);
void refresh_totals(const Problem& p, Solution& s);
void mark_unscheduled(Solution& s, uint32_t job);
void mark_scheduled(Solution& s, uint32_t job, uint32_t route);

// Recomputes everything from scratch and checks every rule. Returns "" when the
// solution is valid, otherwise a description of the first problem found.
std::string validate(const Problem& p, const Solution& s);
