#pragma once

#include <cstdint>
#include <limits>

#include "problem.hpp"

enum class MoveType : uint8_t { Insert, Exchange, Remove, Relocate, Swap, TwoOpt };

// One change to a solution. Field meanings by type:
//   Insert    waiting job a goes into route b at position c (0 .. len)
//   Exchange  waiting job a replaces the job at route b, position c
//   Remove    the job at route b, position c goes back to waiting
//   Relocate  the job at route a, position b moves to route c, position d;
//             when a == c, d is a position in the route with the job taken out
//   Swap      the job at route a, position b trades places with route c, position d (a < c)
//   TwoOpt    route a visits positions b .. c in reverse order
struct Move {
    double delta = std::numeric_limits<double>::infinity();  // change in cost, seconds
    MoveType type = MoveType::Insert;
    uint32_t a = 0, b = 0, c = 0, d = 0;

    bool found() const { return delta < std::numeric_limits<double>::infinity(); }
};

// Lower delta wins; exact ties are broken by the move's fields, so the winner
// never depends on evaluation order or thread count.
bool better(const Move& x, const Move& y);

constexpr uint32_t mask_of(MoveType t) { return 1u << static_cast<uint32_t>(t); }
constexpr uint32_t kAllMoves = (1u << 6) - 1;

// Scores every feasible move of the allowed types and returns the best one
// (found() is false if there is none). With threads > 1 the candidates are
// scored by an OpenMP team; the answer is identical to threads == 1.
Move best_move(const Problem& p, const Solution& s, int threads, uint32_t allowed = kAllMoves);

void apply_move(const Problem& p, Solution& s, const Move& m);

// The cheapest place to insert one waiting job, over every unlocked route
// (an Insert move; found() is false if it fits nowhere). This is how a newly
// sold job gets a date: one route changes, nothing else moves.
Move best_insertion(const Problem& p, const Solution& s, uint32_t job);
