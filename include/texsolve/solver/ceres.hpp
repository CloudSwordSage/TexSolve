#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "texsolve/solver/common.hpp"

namespace texsolve::solver {

    struct LeastSquaresRequest {
            const Node & root;
            const std::map<std::string, Node> & bindings;
            const std::vector<Node> & residuals;
            uint32_t max_iterations;
            uint32_t deadline_ms;
            uint32_t precision;
    };

    SolverOutput solve_least_squares(const LeastSquaresRequest & request);

} // namespace texsolve::solver
