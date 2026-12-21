#pragma once

#include <Eigen/Dense>

#include "texsolve/solver/common.hpp"

namespace texsolve::solver {

    Eigen::MatrixXd matrix_value(const Node & node);
    SymEngine::DenseMatrix symbolic_matrix(const Node & node);
    bool contains_free_symbol(const Node & node);
    SolverNode matrix_node(
        const SymEngine::DenseMatrix & matrix,
        uint32_t precision
    );
    SolverNode matrix_node(const Eigen::MatrixXd & matrix, uint32_t precision);

} // namespace texsolve::solver
