#pragma once

#include <Eigen/Dense>

#include "texsolve/solver/common.hpp"

namespace texsolve::solver {

    long numeric_matrix_rank(const Eigen::MatrixXd & matrix);
    SolverOutput solve_linear(
        const Node & root,
        uint32_t deadline_ms,
        uint32_t precision
    );

} // namespace texsolve::solver
