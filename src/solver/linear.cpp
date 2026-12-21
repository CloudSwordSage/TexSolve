#include "texsolve/solver/linear.hpp"
#include "texsolve/solver/common.hpp"
#include "texsolve/solver/matrix.hpp"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace texsolve::solver {

    long numeric_matrix_rank(const Eigen::MatrixXd & matrix) {
        Eigen::FullPivLU<Eigen::MatrixXd> decomposition(matrix);
        return static_cast<long>(decomposition.rank());
    }

    namespace {
        SolverOutput linear_success(SolverNode root, uint32_t precision) {
            append_precision_metadata_if_empty(root, precision);
            SolverOutput output;
            output.root = std::move(root);
            return output;
        }

        bool is_diagonal_matrix(const SymEngine::DenseMatrix & matrix) {
            for (unsigned row = 0; row < matrix.nrows(); ++row) {
                for (unsigned col = 0; col < matrix.ncols(); ++col) {
                    if (row != col &&
                        !SymEngine::is_number_and_zero(*matrix.get(row, col))) {
                        return false;
                    }
                }
            }
            return true;
        }

        void append_quadratic_symbolic_eigenvalues(
            SolverNode & root,
            const SymEngine::DenseMatrix & matrix,
            uint32_t precision
        ) {
            const auto trace =
                SymEngine::add(matrix.get(0, 0), matrix.get(1, 1));
            const auto discriminant = SymEngine::sub(
                SymEngine::pow(trace, SymEngine::integer(2)),
                SymEngine::mul(SymEngine::integer(4), matrix.det())
            );
            const auto radical = SymEngine::sqrt(discriminant);
            root.children.push_back(basic_scalar(
                {},
                *SymEngine::div(
                    SymEngine::sub(trace, radical),
                    SymEngine::integer(2)
                ),
                precision
            ));
            root.children.push_back(basic_scalar(
                {},
                *SymEngine::div(
                    SymEngine::add(trace, radical),
                    SymEngine::integer(2)
                ),
                precision
            ));
        }

        SolverOutput solve_linear_determinant(
            const Node & argument,
            uint32_t precision
        ) {
            const auto matrix = symbolic_matrix(argument);
            if (!matrix.is_square()) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_DIMENSION_MISMATCH,
                    "determinant requires a square matrix"
                );
            }
            auto root = basic_scalar({}, *matrix.det(), precision);
            root.backend = "symengine";
            return linear_success(std::move(root), precision);
        }

        SolverOutput solve_linear_rank(
            const Node & argument,
            uint32_t precision
        ) {
            if (contains_free_symbol(argument)) {
                return failure(
                    TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "symbolic matrix rank is unavailable"
                );
            }
            auto root =
                integer_node({}, numeric_matrix_rank(matrix_value(argument)));
            root.backend = "eigen";
            return linear_success(std::move(root), precision);
        }

        SolverOutput solve_linear_inverse(
            const Node & argument,
            uint32_t precision
        ) {
            const auto matrix = symbolic_matrix(argument);
            if (!matrix.is_square() ||
                SymEngine::is_number_and_zero(*matrix.det())) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_SINGULAR_MATRIX,
                    "matrix inverse requires a nonsingular square matrix"
                );
            }
            SymEngine::DenseMatrix inverse(matrix.nrows(), matrix.ncols());
            matrix.inv(inverse);
            return linear_success(matrix_node(inverse, precision), precision);
        }

        std::optional<SolverOutput> append_diagonal_symbolic_eigenvalues(
            SolverNode & root,
            const SymEngine::DenseMatrix & matrix,
            uint32_t precision
        ) {
            if (!is_diagonal_matrix(matrix)) {
                return failure(
                    TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "exact symbolic eigenvalues currently require a 2x2 or "
                    "diagonal matrix"
                );
            }
            for (unsigned index = 0; index < matrix.nrows(); ++index) {
                root.children.push_back(
                    basic_scalar({}, *matrix.get(index, index), precision)
                );
            }
            return std::nullopt;
        }

        SolverOutput solve_linear_symbolic_eigenvalues(
            const Node & argument,
            std::chrono::steady_clock::time_point deadline,
            uint32_t precision
        ) {
            if (is_deadline_exceeded(deadline)) {
                return deadline_failure(
                    "symbolic eigenvalue deadline exceeded"
                );
            }
            const auto matrix = symbolic_matrix(argument);
            if (!matrix.is_square()) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_DIMENSION_MISMATCH,
                    "eigenvalues require a square matrix"
                );
            }
            SolverNode root;
            root.kind = TEXSOLVE_RESULT_LIST;
            root.backend = "symengine";
            if (matrix.nrows() != 2) {
                if (auto outcome = append_diagonal_symbolic_eigenvalues(
                        root,
                        matrix,
                        precision
                    )) {
                    return *outcome;
                }
            } else {
                append_quadratic_symbolic_eigenvalues(root, matrix, precision);
            }
            if (is_deadline_exceeded(deadline)) {
                return deadline_failure(
                    "symbolic eigenvalue deadline exceeded"
                );
            }
            return linear_success(std::move(root), precision);
        }

        SolverOutput solve_linear_eigenvalues(
            const Node & argument,
            std::chrono::steady_clock::time_point deadline,
            uint32_t precision
        ) {
            if (contains_free_symbol(argument)) {
                return solve_linear_symbolic_eigenvalues(
                    argument,
                    deadline,
                    precision
                );
            }
            const Eigen::MatrixXd matrix = matrix_value(argument);
            if (matrix.rows() != matrix.cols()) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_DIMENSION_MISMATCH,
                    "eigenvalues require a square matrix"
                );
            }
            Eigen::EigenSolver<Eigen::MatrixXd> eigen(matrix, false);
            if (eigen.info() != Eigen::Success) {
                return failure(
                    TEXSOLVE_STATUS_NOT_CONVERGED,
                    TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE,
                    "Eigen eigenvalue decomposition failed"
                );
            }
            SolverNode root;
            root.kind = TEXSOLVE_RESULT_LIST;
            root.backend = "eigen";
            for (Eigen::Index index = 0; index < eigen.eigenvalues().size();
                 ++index) {
                const auto value = eigen.eigenvalues()[index];
                root.children.push_back(
                    complex_scalar({}, value.real(), value.imag(), precision)
                );
            }
            return linear_success(std::move(root), precision);
        }

        SolverOutput solve_linear_eigenvectors(
            const Node & argument,
            uint32_t precision
        ) {
            const Eigen::MatrixXd matrix = matrix_value(argument);
            if (matrix.rows() != matrix.cols()) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_DIMENSION_MISMATCH,
                    "eigenvectors require a square matrix"
                );
            }
            Eigen::EigenSolver<Eigen::MatrixXd> eigen(matrix, true);
            if (eigen.info() != Eigen::Success) {
                return failure(
                    TEXSOLVE_STATUS_NOT_CONVERGED,
                    TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE,
                    "Eigen eigenvector decomposition failed"
                );
            }
            const auto vectors = eigen.eigenvectors();
            SolverNode root;
            root.kind = TEXSOLVE_RESULT_MATRIX;
            root.backend = "eigen";
            for (Eigen::Index row = 0; row < vectors.rows(); ++row) {
                SolverNode row_node;
                row_node.kind = TEXSOLVE_RESULT_LIST;
                for (Eigen::Index col = 0; col < vectors.cols(); ++col) {
                    row_node.children.push_back(complex_scalar(
                        {},
                        vectors(row, col).real(),
                        vectors(row, col).imag(),
                        precision
                    ));
                }
                root.children.push_back(std::move(row_node));
            }
            return linear_success(std::move(root), precision);
        }

        SolverOutput solve_linear_operation(
            const Node & root,
            std::chrono::steady_clock::time_point deadline,
            uint32_t precision
        ) {
            if (root.kind == NodeKind::Matrix ||
                root.kind == NodeKind::Binary) {
                return linear_success(
                    matrix_node(symbolic_matrix(root), precision),
                    precision
                );
            }
            if (root.kind != NodeKind::Call || root.children.size() != 1) {
                return failure(
                    TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "unsupported linear algebra operation"
                );
            }
            const Node & argument = root.children.front();
            if (root.text == "det")
                return solve_linear_determinant(argument, precision);
            if (root.text == "rank")
                return solve_linear_rank(argument, precision);
            if (root.text == "inv")
                return solve_linear_inverse(argument, precision);
            if (root.text == "eigenvalues") {
                return solve_linear_eigenvalues(argument, deadline, precision);
            }
            if (root.text == "eigenvectors") {
                return solve_linear_eigenvectors(argument, precision);
            }
            return failure(
                TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                "unsupported linear algebra operation"
            );
        }
    } // namespace

    SolverOutput solve_linear(
        const Node & root,
        uint32_t deadline_ms,
        uint32_t precision
    ) {
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(deadline_ms);
        return handle_matrix_errors([&] {
            return solve_linear_operation(root, deadline, precision);
        });
    }

} // namespace texsolve::solver
