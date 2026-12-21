#pragma once

#include <map>
#include <string>
#include <vector>

#include "texsolve/solver/common.hpp"

namespace texsolve::solver {

    struct OptimizationRequest {
            const Node & root;
            const std::map<std::string, Node> & bindings;
            const std::map<std::string, Node> & lower_bounds;
            const std::map<std::string, Node> & upper_bounds;
            uint32_t max_iterations;
            uint32_t deadline_ms;
            uint32_t precision;
    };

    SolverOutput solve_optimization(const OptimizationRequest & request);

} // namespace texsolve::solver
