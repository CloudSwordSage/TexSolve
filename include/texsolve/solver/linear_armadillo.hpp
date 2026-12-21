#pragma once

#include "texsolve/solver/common.hpp"

namespace texsolve::solver {

    SolverOutput solve_linear_armadillo(
        const Node & root,
        uint32_t deadline_ms,
        uint32_t precision
    );

} // namespace texsolve::solver
