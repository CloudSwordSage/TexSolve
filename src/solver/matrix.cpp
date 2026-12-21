#include "texsolve/solver/matrix.hpp"
#include "texsolve/solver/common.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace texsolve::solver {

    namespace {
        bool is_matrix_expression(const Node & node);

        Eigen::MatrixXd invert_matrix_value(const Eigen::MatrixXd & matrix) {
            if (matrix.rows() != matrix.cols()) {
                throw MatrixDimensionError(
                    "matrix inverse requires a square matrix"
                );
            }
            Eigen::FullPivLU<Eigen::MatrixXd> decomposition(matrix);
            if (!decomposition.isInvertible()) {
                throw MatrixSingularError(
                    "matrix inverse requires a nonsingular square matrix"
                );
            }
            return decomposition.inverse();
        }

        Eigen::MatrixXd binary_matrix_sum_or_difference(const Node & node) {
            const auto left = matrix_value(node.children[0]);
            const auto right = matrix_value(node.children[1]);
            if (left.rows() != right.rows() || left.cols() != right.cols()) {
                throw MatrixDimensionError("matrix dimensions do not match");
            }
            return node.text == "+" ? Eigen::MatrixXd(left + right)
                                    : Eigen::MatrixXd(left - right);
        }

        std::optional<Eigen::MatrixXd> binary_matrix_product(
            const Node & node
        ) {
            const bool left_matrix = is_matrix_expression(node.children[0]);
            const bool right_matrix = is_matrix_expression(node.children[1]);
            if (left_matrix && right_matrix) {
                const auto left = matrix_value(node.children[0]);
                const auto right = matrix_value(node.children[1]);
                if (left.cols() != right.rows()) {
                    throw MatrixDimensionError(
                        "matrix dimensions do not match"
                    );
                }
                return Eigen::MatrixXd(left * right);
            }
            if (left_matrix) {
                return Eigen::MatrixXd(
                    matrix_value(node.children[0]) *
                    scalar_value(node.children[1])
                );
            }
            if (right_matrix) {
                return Eigen::MatrixXd(
                    scalar_value(node.children[0]) *
                    matrix_value(node.children[1])
                );
            }
            return std::nullopt;
        }

        std::optional<Eigen::MatrixXd> binary_matrix_value(const Node & node) {
            if (node.text == "^" && node.children[1].kind == NodeKind::Symbol &&
                node.children[1].text == "T") {
                return matrix_value(node.children[0]).transpose();
            }
            if (node.text == "+" || node.text == "-") {
                return binary_matrix_sum_or_difference(node);
            }
            if (node.text == "implicit" || node.text == "\\cdot" ||
                node.text == "\\times") {
                return binary_matrix_product(node);
            }
            return std::nullopt;
        }

        Eigen::MatrixXd matrix_from_node(const Node & node) {
            const Eigen::Index rows =
                static_cast<Eigen::Index>(node.children.size());
            const Eigen::Index cols = static_cast<Eigen::Index>(
                node.children.front().children.size()
            );
            Eigen::MatrixXd matrix(rows, cols);
            for (Eigen::Index row = 0; row < rows; ++row) {
                if (static_cast<Eigen::Index>(
                        node.children[static_cast<std::size_t>(row)]
                            .children.size()
                    ) != cols) {
                    throw MatrixDimensionError(
                        "matrix rows have inconsistent dimensions"
                    );
                }
                for (Eigen::Index col = 0; col < cols; ++col) {
                    matrix(row, col) = scalar_value(
                        node.children[static_cast<std::size_t>(row)]
                            .children[static_cast<std::size_t>(col)]
                    );
                }
            }
            return matrix;
        }
    } // namespace

    Eigen::MatrixXd matrix_value(const Node & node) {
        if (node.kind == NodeKind::Call && node.text == "inv" &&
            node.children.size() == 1) {
            return invert_matrix_value(matrix_value(node.children.front()));
        }
        if (node.kind == NodeKind::Binary && node.children.size() == 2) {
            if (auto result = binary_matrix_value(node))
                return std::move(*result);
        }
        if (node.kind != NodeKind::Matrix || node.children.empty()) {
            throw std::invalid_argument("matrix required");
        }
        return matrix_from_node(node);
    }

    namespace {
        bool is_matrix_expression(const Node & node) {
            if (node.kind == NodeKind::Matrix)
                return true;
            if (node.kind == NodeKind::Call) {
                return node.text == "inv" && node.children.size() == 1 &&
                       is_matrix_expression(node.children.front());
            }
            if (node.kind != NodeKind::Binary || node.children.size() != 2)
                return false;
            if (node.text == "^" && node.children[1].kind == NodeKind::Symbol &&
                node.children[1].text == "T") {
                return is_matrix_expression(node.children[0]);
            }
            if (node.text == "+" || node.text == "-") {
                return is_matrix_expression(node.children[0]) &&
                       is_matrix_expression(node.children[1]);
            }
            return (node.text == "implicit" || node.text == "\\cdot" ||
                    node.text == "\\times") &&
                   (is_matrix_expression(node.children[0]) ||
                    is_matrix_expression(node.children[1]));
        }
    } // namespace

    bool contains_free_symbol(const Node & node) {
        if (node.kind == NodeKind::Symbol) {
            return node.text != "\\pi" && node.text != "e" &&
                   node.text != "i" && node.text != "T";
        }
        return std::any_of(
            node.children.begin(),
            node.children.end(),
            contains_free_symbol
        );
    }

    namespace {
        SymEngine::DenseMatrix dense_matrix_from_node(const Node & node) {
            const unsigned rows = static_cast<unsigned>(node.children.size());
            const unsigned cols =
                static_cast<unsigned>(node.children.front().children.size());
            SymEngine::vec_basic values;
            values.reserve(static_cast<std::size_t>(rows) * cols);
            for (const auto & row : node.children) {
                if (row.children.size() != cols) {
                    throw MatrixDimensionError(
                        "matrix rows have inconsistent dimensions"
                    );
                }
                for (const auto & cell : row.children) {
                    values.push_back(SymEngine::parse(to_backend_syntax(cell)));
                }
            }
            return SymEngine::DenseMatrix(rows, cols, values);
        }

        SymEngine::DenseMatrix symbolic_inverse_matrix(
            const SymEngine::DenseMatrix & matrix
        ) {
            if (matrix.nrows() != matrix.ncols()) {
                throw MatrixDimensionError(
                    "matrix inverse requires a square matrix"
                );
            }
            if (SymEngine::is_number_and_zero(*matrix.det())) {
                throw MatrixSingularError(
                    "matrix inverse requires a nonsingular square matrix"
                );
            }
            SymEngine::DenseMatrix inverse(matrix.nrows(), matrix.ncols());
            matrix.inv(inverse);
            return inverse;
        }

        SymEngine::DenseMatrix symbolic_sum_or_difference(const Node & node) {
            const auto left = symbolic_matrix(node.children[0]);
            auto right = symbolic_matrix(node.children[1]);
            if (left.nrows() != right.nrows() ||
                left.ncols() != right.ncols()) {
                throw MatrixDimensionError("matrix dimensions do not match");
            }
            SymEngine::DenseMatrix result(left.nrows(), left.ncols());
            if (node.text == "-") {
                SymEngine::DenseMatrix negative(right.nrows(), right.ncols());
                right.mul_scalar(SymEngine::integer(-1), negative);
                left.add_matrix(negative, result);
            } else {
                left.add_matrix(right, result);
            }
            return result;
        }

        SymEngine::DenseMatrix symbolic_product(const Node & node) {
            const bool left_matrix = is_matrix_expression(node.children[0]);
            const bool right_matrix = is_matrix_expression(node.children[1]);
            if (left_matrix && right_matrix) {
                const auto left = symbolic_matrix(node.children[0]);
                const auto right = symbolic_matrix(node.children[1]);
                if (left.ncols() != right.nrows()) {
                    throw MatrixDimensionError(
                        "matrix dimensions do not match"
                    );
                }
                SymEngine::DenseMatrix result(left.nrows(), right.ncols());
                left.mul_matrix(right, result);
                return result;
            }
            const Node & matrix_node =
                left_matrix ? node.children[0] : node.children[1];
            const Node & scalar_node =
                left_matrix ? node.children[1] : node.children[0];
            const auto matrix = symbolic_matrix(matrix_node);
            SymEngine::DenseMatrix result(matrix.nrows(), matrix.ncols());
            matrix.mul_scalar(
                SymEngine::parse(to_backend_syntax(scalar_node)),
                result
            );
            return result;
        }

        SymEngine::DenseMatrix symbolic_binary_matrix(const Node & node) {
            if (node.text == "^" && node.children[1].kind == NodeKind::Symbol &&
                node.children[1].text == "T") {
                const auto input = symbolic_matrix(node.children[0]);
                SymEngine::DenseMatrix result(input.ncols(), input.nrows());
                input.transpose(result);
                return result;
            }
            if (node.text == "+" || node.text == "-")
                return symbolic_sum_or_difference(node);
            if (node.text == "implicit" || node.text == "\\cdot" ||
                node.text == "\\times") {
                return symbolic_product(node);
            }
            throw std::invalid_argument("unsupported matrix expression");
        }
    } // namespace

    SymEngine::DenseMatrix symbolic_matrix(const Node & node) {
        if (node.kind == NodeKind::Matrix && !node.children.empty()) {
            return dense_matrix_from_node(node);
        }
        if (node.kind == NodeKind::Call && node.text == "inv" &&
            node.children.size() == 1) {
            return symbolic_inverse_matrix(
                symbolic_matrix(node.children.front())
            );
        }
        if (node.kind != NodeKind::Binary || node.children.size() != 2) {
            throw std::invalid_argument("matrix required");
        }
        return symbolic_binary_matrix(node);
    }

    SolverNode matrix_node(
        const SymEngine::DenseMatrix & matrix,
        uint32_t precision
    ) {
        SolverNode result;
        result.kind = TEXSOLVE_RESULT_MATRIX;
        result.backend = "symengine";
        for (unsigned row = 0; row < matrix.nrows(); ++row) {
            SolverNode row_node;
            row_node.kind = TEXSOLVE_RESULT_LIST;
            for (unsigned col = 0; col < matrix.ncols(); ++col) {
                row_node.children.push_back(
                    basic_scalar({}, *matrix.get(row, col), precision)
                );
            }
            result.children.push_back(std::move(row_node));
        }
        append_precision_metadata(result, precision);
        return result;
    }

    SolverNode matrix_node(const Eigen::MatrixXd & matrix, uint32_t precision) {
        SolverNode result;
        result.kind = TEXSOLVE_RESULT_MATRIX;
        result.backend = "eigen";
        for (Eigen::Index row = 0; row < matrix.rows(); ++row) {
            SolverNode row_node;
            row_node.kind = TEXSOLVE_RESULT_LIST;
            for (Eigen::Index col = 0; col < matrix.cols(); ++col) {
                row_node.children.push_back(
                    scalar({}, matrix(row, col), precision)
                );
            }
            result.children.push_back(std::move(row_node));
        }
        append_precision_metadata(result, precision);
        return result;
    }

} // namespace texsolve::solver
