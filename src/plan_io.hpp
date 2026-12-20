#pragma once

#include <string>

#include "problem.hpp"

// A plan file has one line per route of the full plan (route r is crew
// r % crews on day r / crews), each listing the route's job indices in
// visiting order. Empty lines are idle crew-days.
Solution load_plan(const Problem& p, const std::string& path);
void save_plan(const Solution& s, const std::string& path);

// Every stop of every route with arrival and departure clock times, one CSV
// row per stop (the format analysis/route_map.py reads).
void write_plan_csv(const Problem& p, const Solution& s, const std::string& path);
