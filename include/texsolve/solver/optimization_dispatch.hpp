#pragma once

#include "texsolve/solver/ceres.hpp"
#include "texsolve/solver/common.hpp"
#include "texsolve/solver/optimization.hpp"

namespace texsolve::solver {

    SolverOutput solve_optimize_operation(const SolveRequest & request);

} // namespace texsolve::solver
