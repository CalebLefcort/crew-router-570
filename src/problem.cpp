#include "problem.hpp"

#include <algorithm>
#include <stdexcept>

namespace {
constexpr double kTimeSlackS = 1e-6;

// Drives one stop: from `prev`, leaving at t, into job x. Updates the drive so
// far, the time the crew leaves x (after waiting for its window, working and
// any lunch due) and whether lunch is taken. Returns false if x's window
// closes before the crew gets there.
inline bool drive_to(const Problem& p, uint32_t prev, uint32_t x, double rate, double& t, double& drive,
                     uint8_t& lunch) {
    const double leg = p.travel(prev, x, t);
    drive += leg;
    const double arrive = t + leg;
    if (arrive > p.latest(x) + kTimeSlackS) return false;
    t = std::max(arrive, p.earliest(x)) + p.service(x) / rate;
    if (!lunch && p.break_len_s() > 0.0 && t >= p.break_start_s()) {
        t += p.break_len_s();
        lunch = 1;
    }
    return true;
}
}  // namespace

Problem::Problem(const Instance& inst, const DriveMatrix& matrix, const ObjectiveParams& obj)
    : inst_(inst),
      n_(static_cast<uint32_t>(inst.points.size())),
      job_end_(inst.job_end()),
      crews_(inst.crews),
      days_(obj.days),
      start_s_(inst.shift_start_min * 60.0),
      end_s_(inst.shift_end_min * 60.0),
      drive_weight_(obj.drive_weight),
      lambda_s_(obj.lambda * 60.0),
      move_promised_s_(obj.move_promised_min * 60.0),
      break_start_s_(inst.break_start_min * 60.0),
      break_len_s_(inst.break_len_min > 0 ? inst.break_len_min * 60.0 : 0.0),
      simple_(false),
      windows_(false),
      slots_(matrix.slots),
      first_mid_s_((matrix.first_slot_min + 0.5 * matrix.slot_len_min) * 60.0),
      slot_len_s_(matrix.slot_len_min * 60.0),
      drive_(matrix.seconds.data()),
      service_s_(n_, 0.0),
      earliest_s_(n_, -kNever),
      latest_s_(n_, kNever),
      unscheduled_s_(n_, 0.0),
      deadline_(n_, 0),
      promised_(n_, -1),
      pinned_(n_, -1),
      skills_(n_, 0) {
    if (matrix.n != n_) throw std::invalid_argument("drive-time table does not match the instance");
    if (obj.drive_weight < 0.0 || obj.lambda < 0.0 || obj.move_promised_min < 0.0)
        throw std::invalid_argument("weights must not be negative");
    if (obj.days < 1) throw std::invalid_argument("the plan needs at least one day");
    bool windows = false;
    for (uint32_t p = 1; p < job_end_; ++p) {
        const Point& pt = inst.points[p];
        service_s_[p] = pt.duration_min * 60.0;
        if (pt.earliest_min >= 0) earliest_s_[p] = pt.earliest_min * 60.0;
        if (pt.latest_min >= 0) latest_s_[p] = pt.latest_min * 60.0;
        windows |= pt.earliest_min >= 0 || pt.latest_min >= 0;
        skills_[p] = pt.skills;
        deadline_[p] = std::max(0, obj.must_do_days - pt.days_waiting);
        promised_[p] = pt.promised_day < days_ ? pt.promised_day : -1;
        pinned_[p] = pt.pinned_day < days_ ? pt.pinned_day : -1;
        double c = (pt.duration_min + obj.lambda * (pt.days_waiting + days_)) * 60.0;
        if (promised_[p] >= 0) c += move_promised_s_;
        if (deadline_[p] < days_) c += kMustDoPenaltyS;
        if (pinned_[p] >= 0) c += kMustDoPenaltyS;
        unscheduled_s_[p] = c;
    }
    windows_ = windows;
    simple_ = slots_ == 1 && !windows && break_len_s_ == 0.0;
    crew_.resize(crews_);
    for (int c = 0; c < crews_; ++c) crew_[c] = inst.crew(c);
    available_.assign(num_routes(), 1);
    for (int c = 0; c < crews_; ++c)
        for (int d : crew_[c].days_off)
            if (d >= 0 && d < days_) available_[d * crews_ + c] = 0;
}

RouteEval eval_route(const Problem& p, const Route& r, uint32_t keep, const uint32_t* middle, uint32_t middle_len,
                     uint32_t resume) {
    const uint32_t m = static_cast<uint32_t>(r.stops.size());
    uint32_t prev = keep == 0 ? r.start_point : r.stops[keep - 1];
    double t = r.leave_s[keep];
    double drive = r.drive_at_s[keep];
    uint8_t lunch = r.break_done[keep];
    bool visited = keep > 0;

    for (uint32_t k = 0; k < middle_len; ++k) {
        if (!drive_to(p, prev, middle[k], r.work_rate, t, drive, lunch)) return {drive, kNever};
        prev = middle[k];
        visited = true;
    }
    if (resume < m) {
        const uint32_t x = r.stops[resume];
        if (!drive_to(p, prev, x, r.work_rate, t, drive, lunch)) return {drive, kNever};
        if (p.simple()) {
            // No traffic, windows or lunch: the rest of the route takes exactly
            // as long as before, whenever it starts.
            return {drive + (r.drive_s - r.drive_at_s[resume + 1]), t + (r.end_s - r.leave_s[resume + 1])};
        }
        prev = x;
        for (uint32_t k = resume + 1; k < m; ++k) {
            if (!drive_to(p, prev, r.stops[k], r.work_rate, t, drive, lunch)) return {drive, kNever};
            prev = r.stops[k];
        }
        visited = true;
    }
    if (!visited) return {0.0, r.start_s};  // no stops: the crew stays put
    const double home = p.travel(prev, r.end_point, t);
    return {drive + home, t + home};
}

double latest_end(const Problem& p, const Route& r) { return r.latest_end_s >= 0.0 ? r.latest_end_s : p.end_s(); }

bool fits_shift(const Problem& p, const Route& r, double end_s) { return end_s <= latest_end(p, r) + kTimeSlackS; }

bool can_do(const Problem& p, uint32_t job, const Route& r) { return (p.job_skills(job) & ~r.skills) == 0; }

size_t Solution::num_scheduled() const {
    size_t n = 0;
    for (uint32_t j = 1; j < job_end; ++j) n += route_of[j] >= 0;
    return n;
}

Solution empty_solution(const Problem& p) {
    Solution s;
    s.drive_weight = p.drive_weight();
    s.job_end = p.job_end();
    s.routes.resize(p.num_routes());
    s.route_day.resize(p.num_routes());
    s.route_locked.assign(p.num_routes(), 0);
    for (int r = 0; r < p.num_routes(); ++r) {
        Route& R = s.routes[r];
        R.start_point = p.route_start_point(r);
        R.end_point = p.route_end_point(r);
        R.start_s = p.start_s();
        R.skills = p.route_skills(r);
        R.latest_end_s = p.route_latest_end_s(r);
        R.work_rate = p.route_work_rate(r);
        refresh_route(p, R);
        s.route_day[r] = r / p.crews();
        if (!p.route_available(r)) s.route_locked[r] = 1;  // the crew is off that day
    }
    s.route_of.assign(p.num_points(), Solution::kOutOfScope);
    s.unscheduled_pos.assign(p.num_points(), -1);
    for (uint32_t j = 1; j < p.job_end(); ++j) mark_unscheduled(s, j);
    refresh_totals(p, s);
    return s;
}

void refresh_route(const Problem& p, Route& r) {
    const size_t m = r.stops.size();
    r.leave_s.resize(m + 1);
    r.drive_at_s.resize(m + 1);
    r.break_done.resize(m + 1);
    double t = r.start_s, drive = 0.0, service = 0.0;
    uint8_t lunch = r.lunch_done;
    bool ok = true;
    uint32_t prev = r.start_point;
    for (size_t k = 0; k < m; ++k) {
        r.leave_s[k] = t;
        r.drive_at_s[k] = drive;
        r.break_done[k] = lunch;
        const uint32_t x = r.stops[k];
        ok &= drive_to(p, prev, x, r.work_rate, t, drive, lunch);
        service += p.service(x) / r.work_rate;
        prev = x;
    }
    r.leave_s[m] = t;
    r.drive_at_s[m] = drive;
    r.break_done[m] = lunch;
    if (m > 0) {
        const double home = p.travel(prev, r.end_point, t);
        drive += home;
        t += home;
    }
    r.drive_s = drive;
    r.service_s = service;
    r.end_s = ok ? t : kNever;
}

void refresh_totals(const Problem& p, Solution& s) {
    s.drive_s = 0.0;
    for (const Route& r : s.routes) s.drive_s += r.drive_s;
    s.penalty_s = 0.0;
    for (uint32_t j = 1; j < s.job_end; ++j)
        if (s.route_of[j] != Solution::kOutOfScope) s.penalty_s += p.job_cost(j, s.day_of_job(j));
}

void mark_unscheduled(Solution& s, uint32_t job) {
    s.route_of[job] = -1;
    s.unscheduled_pos[job] = static_cast<int32_t>(s.unscheduled.size());
    s.unscheduled.push_back(job);
}

void mark_scheduled(Solution& s, uint32_t job, uint32_t route) {
    const int32_t pos = s.unscheduled_pos[job];
    if (pos >= 0) {
        const uint32_t last = s.unscheduled.back();
        s.unscheduled[pos] = last;
        s.unscheduled_pos[last] = pos;
        s.unscheduled.pop_back();
        s.unscheduled_pos[job] = -1;
    }
    s.route_of[job] = static_cast<int32_t>(route);
}

std::string validate(const Problem& p, const Solution& s) {
    // A full plan has every crew-day and every job; a piece of one may hold
    // fewer of each, with the jobs it leaves out marked kOutOfScope.
    const uint32_t n = p.num_points();
    const bool full = s.routes.size() == static_cast<size_t>(p.num_routes());
    if (s.routes.size() > static_cast<size_t>(p.num_routes())) return "too many routes";
    if (s.route_day.size() != s.routes.size() || s.route_locked.size() != s.routes.size())
        return "route_day and route_locked must have one entry per route";
    if (s.route_of.size() != n || s.unscheduled_pos.size() != n) return "bookkeeping arrays have the wrong size";
    if (s.job_end != p.job_end()) return "job range differs from the problem's";
    if (s.drive_weight != p.drive_weight()) return "drive weight differs from the problem's";
    for (size_t r = 0; r < s.routes.size(); ++r) {
        if (s.route_day[r] < 0 || s.route_day[r] >= p.days()) return "route " + std::to_string(r) + " has a bad day";
        if (full && s.route_day[r] != static_cast<int>(r) / p.crews())
            return "route " + std::to_string(r) + " is on the wrong day for a full plan";
        if (full && !p.route_available(static_cast<int>(r)) && !s.routes[r].stops.empty())
            return "route " + std::to_string(r) + " has jobs on a day the crew is off";
    }

    std::vector<int> seen(n, 0);
    double drive = 0.0;
    for (size_t r = 0; r < s.routes.size(); ++r) {
        Route check = s.routes[r];
        refresh_route(p, check);
        const Route& have = s.routes[r];
        if (std::fabs(check.drive_s - have.drive_s) > 1e-6 * (1.0 + check.drive_s) ||
            !(std::fabs(check.end_s - have.end_s) <= 1e-6 * (1.0 + check.end_s) || check.end_s == have.end_s) ||
            check.leave_s != have.leave_s)
            return "route " + std::to_string(r) + " has stale times";
        if (!fits_shift(p, check, check.end_s))
            return "route " + std::to_string(r) + " runs past the end of the shift or misses a window";
        for (uint32_t x : check.stops) {
            if (x == 0 || x >= p.job_end()) return "route " + std::to_string(r) + " visits a point that is not a job";
            if (s.route_of[x] != static_cast<int32_t>(r)) return "route_of disagrees for job " + std::to_string(x);
            if (!can_do(p, x, check)) return "route " + std::to_string(r) + " lacks a skill job " + std::to_string(x) + " needs";
            ++seen[x];
        }
        drive += check.drive_s;
    }
    for (size_t i = 0; i < s.unscheduled.size(); ++i) {
        const uint32_t j = s.unscheduled[i];
        if (j == 0 || j >= p.job_end()) return "invalid unscheduled entry";
        if (s.route_of[j] != -1 || s.unscheduled_pos[j] != static_cast<int32_t>(i))
            return "unscheduled bookkeeping disagrees for job " + std::to_string(j);
        ++seen[j];
    }
    double penalty = 0.0;
    for (uint32_t j = 1; j < p.job_end(); ++j) {
        // Out-of-scope jobs belong to another piece, or are cancelled or
        // already done; they must not appear in this plan.
        if (s.route_of[j] == Solution::kOutOfScope) {
            if (seen[j] != 0) return "out-of-scope job " + std::to_string(j) + " appears in the plan";
            continue;
        }
        if (seen[j] != 1) return "job " + std::to_string(j) + " appears " + std::to_string(seen[j]) + " times";
        penalty += p.job_cost(j, s.day_of_job(j));
    }
    if (std::fabs(drive - s.drive_s) > 1e-6 * (1.0 + drive)) return "stale total drive time";
    if (std::fabs(penalty - s.penalty_s) > 1e-6 * (1.0 + penalty)) return "stale total penalty";
    return "";
}
