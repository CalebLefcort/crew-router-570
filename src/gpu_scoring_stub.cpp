// Built when CUDA is not available: the GPU scorer reports that it cannot run.

#include <stdexcept>

#include "gpu_scoring.hpp"

struct GpuScorer::Impl {};

bool gpu_available() { return false; }

GpuScorer::GpuScorer(const Problem&) { throw std::runtime_error("this build has no CUDA support"); }
GpuScorer::~GpuScorer() = default;
Move GpuScorer::best_waiting_move(const Solution&) { return Move{}; }
Move GpuScorer::best_move(const Solution&, int) { return Move{}; }
