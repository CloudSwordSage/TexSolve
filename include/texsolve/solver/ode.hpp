#pragma once

#include <cstdint>

#include "texsolve/solver/common.hpp"

namespace texsolve::solver {

    struct OdeRequest {
            const Node & root;
            const std::map<std::string, Node> & bindings;
            uint32_t max_iterations;
            uint32_t deadline_ms;
            uint32_t precision;
    };

    SolverOutput solve_ode(const OdeRequest & request);

} // namespace texsolve::solver
