#include "texsolve/solver/linear_armadillo.hpp"
#include "texsolve/solver/common.hpp"
#include "texsolve/solver/linear.hpp"
#include "texsolve/solver/matrix.hpp"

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

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace texsolve::solver {

    namespace {
        SolverOutput armadillo_success(SolverNode root, uint32_t precision) {
            root.backend = "armadillo";
            append_precision_metadata_if_empty(root, precision);
            SolverOutput output;
            output.root = std::move(root);
            return output;
        }

        SolverOutput armadillo_determinant(
            const Eigen::MatrixXd & eigen,
            const arma::mat & matrix,
            uint32_t precision
        ) {
            if (eigen.rows() != eigen.cols()) {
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
            const Eigen::MatrixXd & eigen,
            const arma::mat & matrix,
            uint32_t precision
        ) {
            if (eigen.rows() != eigen.cols()) {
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
            Eigen::MatrixXd converted(
                static_cast<Eigen::Index>(inverse.n_rows),
                static_cast<Eigen::Index>(inverse.n_cols)
            );
            for (arma::uword row = 0; row < inverse.n_rows; ++row) {
                for (arma::uword col = 0; col < inverse.n_cols; ++col) {
                    converted(
                        static_cast<Eigen::Index>(row),
                        static_cast<Eigen::Index>(col)
                    ) = inverse(row, col);
                }
            }
            return armadillo_success(
                matrix_node(converted, precision),
                precision
            );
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
            const Eigen::MatrixXd & eigen,
            const arma::mat & matrix,
            uint32_t precision
        ) {
            if (eigen.rows() != eigen.cols()) {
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
            uint32_t precision
        ) {
            const Node * input = &root;
            if (root.kind == NodeKind::Call && root.children.size() == 1) {
                input = &root.children.front();
            }
            const auto eigen = matrix_value(*input);
            arma::mat matrix(
                eigen.data(),
                static_cast<arma::uword>(eigen.rows()),
                static_cast<arma::uword>(eigen.cols())
            );
            if (root.kind == NodeKind::Matrix ||
                root.kind == NodeKind::Binary) {
                return armadillo_success(
                    matrix_node(eigen, precision),
                    precision
                );
            }
            if (root.text == "det")
                return armadillo_determinant(eigen, matrix, precision);
            if (root.text == "rank") {
                return armadillo_success(
                    integer_node({}, numeric_matrix_rank(eigen)),
                    precision
                );
            }
            if (root.text == "inv")
                return armadillo_inverse(eigen, matrix, precision);
            if (root.text == "eigenvalues" || root.text == "eigenvectors") {
                return armadillo_eigen(root.text, eigen, matrix, precision);
            }
            return failure(
                TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                "unsupported Armadillo linear algebra operation"
            );
        }
    } // namespace

    SolverOutput solve_linear_armadillo(const Node & root, uint32_t precision) {
        return handle_matrix_errors([&] {
            return solve_linear_armadillo_operation(root, precision);
        });
    }

} // namespace texsolve::solver
