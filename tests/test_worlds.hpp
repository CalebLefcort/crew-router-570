#pragma once

// Small random problems shared by the test programs.

#include <cmath>
#include <random>
#include <utility>
#include <vector>

#include "drive_matrix.hpp"
#include "instance.hpp"

struct World {
    Instance inst;
    DriveMatrix matrix;
};

// Jobs scattered over a 20 km square; free-flow drive times follow
// straight-line distance at 40 km/h with up to 25% one-way noise. With
// traffic there is one table per hour from 07:00, each slowed by a random
// factor between 0.45 and 1.
inline World make_world(int jobs, int crews, uint64_t seed, uint32_t slots = 1, int duration_min = 30,
                        int duration_max = 150) {
    std::mt19937_64 rng(seed);
    std::uniform_real_distribution<double> coord(0.0, 20.0), noise(1.0, 1.25), slow(0.45, 1.0);
    std::uniform_int_distribution<int> dur(duration_min, duration_max), wait(0, 35);
    World w;
    w.inst.crews = crews;
    std::vector<std::pair<double, double>> xy;
    for (int i = 0; i <= jobs; ++i) {
        Point p;
        p.kind = i == 0 ? PointKind::Yard : PointKind::Job;
        p.node = static_cast<uint32_t>(i);
        if (i > 0) {
            p.duration_min = dur(rng);
            p.days_waiting = wait(rng);
        }
        w.inst.points.push_back(p);
        xy.push_back({coord(rng), coord(rng)});
    }
    const uint32_t n = static_cast<uint32_t>(xy.size());
    std::vector<double> base(static_cast<size_t>(n) * n, 0.0);
    for (uint32_t i = 0; i < n; ++i)
        for (uint32_t j = 0; j < n; ++j)
            if (i != j) {
                const double km = std::hypot(xy[i].first - xy[j].first, xy[i].second - xy[j].second);
                base[static_cast<size_t>(i) * n + j] = km / 40.0 * 3600.0 * noise(rng);
            }
    w.matrix.n = n;
    w.matrix.slots = slots;
    if (slots > 1) {
        w.matrix.first_slot_min = 7 * 60;
        w.matrix.slot_len_min = 60;
    }
    for (uint32_t s = 0; s < slots; ++s) {
        const double f = slots > 1 ? slow(rng) : 1.0;
        for (double b : base) w.matrix.seconds.push_back(static_cast<float>(b / f));
    }
    enforce_fifo(w.matrix);
    return w;
}

// A world with every optional constraint: crews start and end at their homes,
// skills and two-person jobs, appointment windows, a lunch break, a crew day
// off (crew 0 on day 1), a crew with shorter hours (crew 1, back by 3:30 pm),
// a faster crew (crew 2)
// and jobs pinned to or promised a day.
inline World make_constrained_world(int jobs, int crews, uint64_t seed, uint32_t slots, int days) {
    World w = make_world(jobs, crews, seed, slots, 30, 120);
    std::mt19937_64 rng(seed + 7);
    std::uniform_real_distribution<double> coin(0.0, 1.0);
    for (int i = 1; i <= jobs; ++i) {
        Point& p = w.inst.points[i];
        if (coin(rng) < 0.3) {
            p.earliest_min = coin(rng) < 0.5 ? 8 * 60 : 13 * 60;
            p.latest_min = p.earliest_min + 3 * 60;
        }
        if (coin(rng) < 0.25) p.skills |= coin(rng) < 0.5 ? 1u : 2u;
        if (coin(rng) < 0.15) p.skills |= 1u << 30;  // needs a two-person crew
        if (days > 1 && coin(rng) < 0.1) p.pinned_day = std::uniform_int_distribution<int>(0, days - 1)(rng);
        if (days > 1 && coin(rng) < 0.15) p.promised_day = std::uniform_int_distribution<int>(0, days - 1)(rng);
    }
    w.inst.break_start_min = 11 * 60 + 30;
    w.inst.break_len_min = 30;
    // Homes: one per crew, after the jobs; extend the drive-time tables to them.
    const uint32_t n_old = w.matrix.n, n_new = n_old + crews;
    for (int c = 0; c < crews; ++c) {
        Point h;
        h.kind = PointKind::Home;
        h.node = n_old + c;
        w.inst.points.push_back(h);
        Crew cr;
        cr.start_point = cr.end_point = n_old + c;
        cr.skills = (c % 2 == 0 ? 1u : 0u) | (c % 3 == 0 ? 2u : 0u) | (c % 2 == 1 ? 1u << 30 : 0u);
        if (days > 1 && c == 0) cr.days_off = {1};
        if (c == 1) cr.end_min = 15 * 60 + 30;  // this crew must be back by 3:30 pm
        if (c == 2) cr.work_rate = 1.25;         // a bigger crew: jobs take 80% of the time
        w.inst.crew_info.push_back(cr);
    }
    DriveMatrix m;
    m.n = n_new;
    m.slots = w.matrix.slots;
    m.first_slot_min = w.matrix.first_slot_min;
    m.slot_len_min = w.matrix.slot_len_min;
    m.seconds.assign(static_cast<size_t>(m.slots) * n_new * n_new, 0.0f);
    for (uint32_t s = 0; s < m.slots; ++s)
        for (uint32_t i = 0; i < n_new; ++i)
            for (uint32_t j = 0; j < n_new; ++j) {
                float v = 0.0f;
                if (i < n_old && j < n_old) v = w.matrix.at(s, i, j);
                else if (i != j) {
                    // A home is the yard's position plus a fixed 10 minutes' drive.
                    const uint32_t a = i < n_old ? i : 0, b = j < n_old ? j : 0;
                    v = w.matrix.at(s, a, b) + 600.0f;
                }
                m.seconds[(static_cast<size_t>(s) * n_new + i) * n_new + j] = v;
            }
    enforce_fifo(m);
    w.matrix = std::move(m);
    return w;
}
