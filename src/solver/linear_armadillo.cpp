#include "texsolve/solver/linear_armadillo.hpp"
#include "texsolve/solver/common.hpp"

#if defined(_WIN32)
#define j0 _j0
#define j1 _j1
#define jn _jn
#endif
#include <armadillo>
#if defined(_WIN32)
#undef j0
#undef j1
#undef jn
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#if defined(ARMA_USE_LAPACK)
namespace texsolve::solver {
    namespace {
        constexpr bool kArmadilloHasLapack = true;
    }
} // namespace texsolve::solver
#else
namespace texsolve::solver {
    namespace {
        constexpr bool kArmadilloHasLapack = false;
    }
} // namespace texsolve::solver
#endif

namespace texsolve::solver {

    namespace {
        bool contains_armadillo_symbol(const Node & node) {
            if (node.kind == NodeKind::Symbol) {
                return node.text != "\\pi" && node.text != "e" &&
                       node.text != "i" && node.text != "T";
            }
            for (const auto & child : node.children) {
                if (contains_armadillo_symbol(child))
                    return true;
            }
            return false;
        }

        bool is_armadillo_matrix_expression(const Node & node);
        arma::mat armadillo_matrix_value(const Node & node);

        long armadillo_numeric_rank(arma::mat matrix) {
            if (matrix.n_rows == 0 || matrix.n_cols == 0)
                return 0;
            double scale = 0.0;
            for (arma::uword row = 0; row < matrix.n_rows; ++row) {
                for (arma::uword col = 0; col < matrix.n_cols; ++col) {
                    scale = (std::max)(scale, std::abs(matrix(row, col)));
                }
            }
            if (scale == 0.0)
                return 0;
            const double tolerance =
                1e-12 * scale *
                static_cast<double>((std::max)(matrix.n_rows, matrix.n_cols));
            arma::uword rank = 0;
            for (arma::uword col = 0;
                 col < matrix.n_cols && rank < matrix.n_rows;
                 ++col) {
                arma::uword pivot = rank;
                for (arma::uword row = rank + 1; row < matrix.n_rows; ++row) {
                    if (std::abs(matrix(row, col)) >
                        std::abs(matrix(pivot, col))) {
                        pivot = row;
                    }
                }
                if (std::abs(matrix(pivot, col)) <= tolerance)
                    continue;
                if (pivot != rank)
                    matrix.swap_rows(pivot, rank);
                for (arma::uword row = rank + 1; row < matrix.n_rows; ++row) {
                    const double factor = matrix(row, col) / matrix(rank, col);
                    if (factor == 0.0)
                        continue;
                    for (arma::uword offset = col; offset < matrix.n_cols;
                         ++offset) {
                        matrix(row, offset) -= factor * matrix(rank, offset);
                    }
                }
                ++rank;
            }
            return static_cast<long>(rank);
        }

        arma::mat armadillo_scalar_product(
            const arma::mat & matrix,
            double scalar
        ) {
            return arma::mat(matrix * scalar);
        }

        arma::mat armadillo_binary_value(const Node & node) {
            if (node.children.size() != 2)
                throw std::invalid_argument("matrix expression is incomplete");
            if (node.text == "^" && node.children[1].kind == NodeKind::Symbol &&
                node.children[1].text == "T") {
                return arma::trans(armadillo_matrix_value(node.children[0]));
            }
            if (node.text == "+" || node.text == "-") {
                const auto left = armadillo_matrix_value(node.children[0]);
                const auto right = armadillo_matrix_value(node.children[1]);
                if (left.n_rows != right.n_rows ||
                    left.n_cols != right.n_cols) {
                    throw MatrixDimensionError(
                        "matrix dimensions do not match"
                    );
                }
                return node.text == "+" ? arma::mat(left + right)
                                        : arma::mat(left - right);
            }
            if (node.text != "implicit" && node.text != "\\cdot" &&
                node.text != "\\times") {
                throw std::invalid_argument("unsupported matrix expression");
            }
            const bool left_matrix =
                is_armadillo_matrix_expression(node.children[0]);
            const bool right_matrix =
                is_armadillo_matrix_expression(node.children[1]);
            if (left_matrix && right_matrix) {
                const auto left = armadillo_matrix_value(node.children[0]);
                const auto right = armadillo_matrix_value(node.children[1]);
                if (left.n_cols != right.n_rows) {
                    throw MatrixDimensionError(
                        "matrix dimensions do not match"
                    );
                }
                return arma::mat(left * right);
            }
            if (left_matrix) {
                return armadillo_scalar_product(
                    armadillo_matrix_value(node.children[0]),
                    scalar_value(node.children[1])
                );
            }
            if (right_matrix) {
                return armadillo_scalar_product(
                    armadillo_matrix_value(node.children[1]),
                    scalar_value(node.children[0])
                );
            }
            throw std::invalid_argument("matrix required");
        }

        arma::mat armadillo_matrix_value(const Node & node) {
            if (node.kind == NodeKind::Call && node.text == "inv" &&
                node.children.size() == 1) {
                const auto input =
                    armadillo_matrix_value(node.children.front());
                if (input.n_rows != input.n_cols) {
                    throw MatrixDimensionError(
                        "matrix inverse requires a square matrix"
                    );
                }
                arma::mat inverse;
                if (!arma::inv(inverse, input)) {
                    throw MatrixSingularError(
                        "matrix inverse requires a nonsingular square matrix"
                    );
                }
                return inverse;
            }
            if (node.kind == NodeKind::Binary)
                return armadillo_binary_value(node);
            if (node.kind != NodeKind::Matrix || node.children.empty())
                throw std::invalid_argument("matrix required");
            const arma::uword rows = node.children.size();
            const arma::uword cols = node.children.front().children.size();
            arma::mat matrix(rows, cols);
            for (arma::uword row = 0; row < rows; ++row) {
                const auto & cells =
                    node.children[static_cast<std::size_t>(row)];
                if (cells.children.size() != cols) {
                    throw MatrixDimensionError(
                        "matrix rows have inconsistent dimensions"
                    );
                }
                for (arma::uword col = 0; col < cols; ++col) {
                    matrix(row, col) = scalar_value(
                        cells.children[static_cast<std::size_t>(col)]
                    );
                }
            }
            return matrix;
        }

        bool is_armadillo_matrix_expression(const Node & node) {
            if (node.kind == NodeKind::Matrix)
                return true;
            if (node.kind == NodeKind::Call) {
                return node.text == "inv" && node.children.size() == 1 &&
                       is_armadillo_matrix_expression(node.children.front());
            }
            if (node.kind != NodeKind::Binary || node.children.size() != 2)
                return false;
            if (node.text == "^" && node.children[1].kind == NodeKind::Symbol &&
                node.children[1].text == "T") {
                return is_armadillo_matrix_expression(node.children[0]);
            }
            if (node.text == "+" || node.text == "-") {
                return is_armadillo_matrix_expression(node.children[0]) &&
                       is_armadillo_matrix_expression(node.children[1]);
            }
            return (node.text == "implicit" || node.text == "\\cdot" ||
                    node.text == "\\times") &&
                   (is_armadillo_matrix_expression(node.children[0]) ||
                    is_armadillo_matrix_expression(node.children[1]));
        }

        SolverOutput armadillo_success(SolverNode root, uint32_t precision) {
            root.backend = "armadillo";
            append_precision_metadata_if_empty(root, precision);
            SolverOutput output;
            output.root = std::move(root);
            return output;
        }

        SolverOutput armadillo_determinant(
            const arma::mat & matrix,
            uint32_t precision
        ) {
            if (matrix.n_rows != matrix.n_cols) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_DIMENSION_MISMATCH,
                    "determinant requires a square matrix"
                );
            }
            return armadillo_success(
                scalar({}, arma::det(matrix), precision),
                precision
            );
        }

        SolverOutput armadillo_inverse(
            const arma::mat & matrix,
            uint32_t precision
        ) {
            if (matrix.n_rows != matrix.n_cols) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_SINGULAR_MATRIX,
                    "matrix inverse requires a nonsingular square matrix"
                );
            }
            arma::mat inverse;
            if (!arma::inv(inverse, matrix)) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_SINGULAR_MATRIX,
                    "matrix inverse requires a nonsingular square matrix"
                );
            }
            SolverNode root;
            root.kind = TEXSOLVE_RESULT_MATRIX;
            for (arma::uword row = 0; row < inverse.n_rows; ++row) {
                SolverNode row_node;
                row_node.kind = TEXSOLVE_RESULT_LIST;
                for (arma::uword col = 0; col < inverse.n_cols; ++col) {
                    row_node.children.push_back(
                        scalar({}, inverse(row, col), precision)
                    );
                }
                root.children.push_back(std::move(row_node));
            }
            return armadillo_success(std::move(root), precision);
        }

        SolverOutput armadillo_matrix_result(
            const arma::mat & matrix,
            uint32_t precision
        ) {
            SolverNode root;
            root.kind = TEXSOLVE_RESULT_MATRIX;
            for (arma::uword row = 0; row < matrix.n_rows; ++row) {
                SolverNode row_node;
                row_node.kind = TEXSOLVE_RESULT_LIST;
                for (arma::uword col = 0; col < matrix.n_cols; ++col) {
                    row_node.children.push_back(
                        scalar({}, matrix(row, col), precision)
                    );
                }
                root.children.push_back(std::move(row_node));
            }
            return armadillo_success(std::move(root), precision);
        }

        SolverNode armadillo_eigenvalues_node(
            const arma::cx_vec & values,
            uint32_t precision
        ) {
            SolverNode root;
            root.kind = TEXSOLVE_RESULT_LIST;
            for (const auto & value : values) {
                root.children.push_back(
                    complex_scalar({}, value.real(), value.imag(), precision)
                );
            }
            return root;
        }

        SolverNode armadillo_eigenvectors_node(
            const arma::cx_mat & vectors,
            uint32_t precision
        ) {
            SolverNode root;
            root.kind = TEXSOLVE_RESULT_MATRIX;
            for (arma::uword row = 0; row < vectors.n_rows; ++row) {
                SolverNode row_node;
                row_node.kind = TEXSOLVE_RESULT_LIST;
                for (arma::uword col = 0; col < vectors.n_cols; ++col) {
                    row_node.children.push_back(complex_scalar(
                        {},
                        vectors(row, col).real(),
                        vectors(row, col).imag(),
                        precision
                    ));
                }
                root.children.push_back(std::move(row_node));
            }
            return root;
        }

        SolverOutput armadillo_eigen(
            const std::string & operation,
            const arma::mat & matrix,
            uint32_t precision
        ) {
            if (matrix.n_rows != matrix.n_cols) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_DIMENSION_MISMATCH,
                    "eigenvalues and eigenvectors require a square matrix"
                );
            }
            arma::cx_vec values;
            arma::cx_mat vectors;
            if (!arma::eig_gen(values, vectors, matrix)) {
                return failure(
                    TEXSOLVE_STATUS_NOT_CONVERGED,
                    TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE,
                    "Armadillo eigen solve failed"
                );
            }
            SolverNode root =
                operation == "eigenvalues"
                    ? armadillo_eigenvalues_node(values, precision)
                    : armadillo_eigenvectors_node(vectors, precision);
            return armadillo_success(std::move(root), precision);
        }

        SolverOutput solve_linear_armadillo_operation(
            const Node & root,
            std::chrono::steady_clock::time_point deadline,
            uint32_t precision
        ) {
            if (is_deadline_exceeded(deadline)) {
                return deadline_failure("Armadillo deadline exceeded");
            }
            if (contains_armadillo_symbol(root)) {
                return failure(
                    TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "Armadillo backend requires numeric matrices"
                );
            }
            if (root.kind == NodeKind::Matrix ||
                root.kind == NodeKind::Binary) {
                return armadillo_matrix_result(
                    armadillo_matrix_value(root),
                    precision
                );
            }
            if (root.kind != NodeKind::Call || root.children.size() != 1) {
                return failure(
                    TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "unsupported Armadillo linear algebra operation"
                );
            }
            const arma::mat matrix =
                armadillo_matrix_value(root.children.front());
            if (root.text == "det")
                return armadillo_determinant(matrix, precision);
            if (root.text == "rank") {
                return armadillo_success(
                    integer_node({}, armadillo_numeric_rank(matrix)),
                    precision
                );
            }
            if (root.text == "inv")
                return armadillo_inverse(matrix, precision);
            if (root.text == "eigenvalues" || root.text == "eigenvectors") {
                if (!kArmadilloHasLapack) {
                    return failure(
                        TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                        TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                        "Armadillo eigen operations require LAPACK"
                    );
                }
                return armadillo_eigen(root.text, matrix, precision);
            }
            return failure(
                TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                "unsupported Armadillo linear algebra operation"
            );
        }
    } // namespace

    SolverOutput solve_linear_armadillo(
        const Node & root,
        uint32_t deadline_ms,
        uint32_t precision
    ) {
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(deadline_ms);
        return handle_matrix_errors([&] {
            return solve_linear_armadillo_operation(root, deadline, precision);
        });
    }

} // namespace texsolve::solver
