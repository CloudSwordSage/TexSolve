#include "texsolve/solver.hpp"

#include "common/texsolve.h"

#include "texsolve/evaluator.hpp"

#include <Eigen/Dense>
#include <armadillo>
#if defined(_WIN32)
#define j0 _j0
#define j1 _j1
#define jn _jn
#endif
#include <ceres/ceres.h>
#if defined(_WIN32)
#undef j0
#undef j1
#undef jn
#endif
#include <cvode/cvode.h>
#include <nlopt.h>
#include <nvector/nvector_serial.h>
#include <sundials/sundials_context.h>
#include <sunnonlinsol/sunnonlinsol_fixedpoint.h>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcpp"
#include <symengine/add.h>
#include <symengine/constants.h>
#include <symengine/eval_double.h>
#include <symengine/complex.h>
#include <symengine/integer.h>
#include <symengine/matrix.h>
#include <symengine/mul.h>
#include <symengine/ntheory.h>
#include <symengine/number.h>
#include <symengine/parser.h>
#include <symengine/polys/basic_conversions.h>
#include <symengine/polys/uexprpoly.h>
#include <symengine/pow.h>
#include <symengine/printers.h>
#include <symengine/rational.h>
#include <symengine/sets.h>
#include <symengine/simplify.h>
#include <symengine/solve.h>
#include <symengine/subs.h>
#include <symengine/symbol.h>
#pragma GCC diagnostic pop

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <complex>
#include <iomanip>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

namespace texsolve {
    namespace {

        using SymEngine::Basic;
        using SymEngine::RCP;

        constexpr double kScalarIntegerTolerance = 1e-12;
        constexpr double kComplexImaginaryTolerance = 1e-12;
        constexpr std::size_t kMaxRadicandDigits = 12;
        constexpr int kMaxPolynomialDegree = 64;
        constexpr double kPolynomialImaginaryTolerance = 1e-10;
        constexpr double kPolynomialSortTolerance = 1e-12;
        constexpr double kInequalityImaginaryTolerance = 1e-10;
        constexpr double kInequalityDuplicateTolerance = 1e-9;
        constexpr double kInequalityInclusionTolerance = 1e-8;
        constexpr double kIntervalSampleOffset = 1.0;
        constexpr double kFallbackEvaluationValue = 1.0;
        constexpr uint32_t kMaxNewtonIterations = 1000;
        constexpr double kNewtonResidualTolerance = 1e-12;
        constexpr double kNewtonSlopeTolerance = 1e-14;
        constexpr double kRootOrderImaginaryTolerance = 1e-12;
        constexpr double kOptimizationConstraintTolerance = 1e-10;
        constexpr uint32_t kMaxSolverIterations = 1000000;
        constexpr uint32_t kMaxOptimizerPrecisionDigits = 12;
        constexpr double kMinOptimizerParameterTolerance = 1e-12;
        constexpr double kMinFeasibilityTolerance = 1e-6;
        constexpr double kFeasibilityToleranceFactor = 100.0;
        constexpr uint32_t kMaxLeastSquaresPrecisionDigits = 14;
        constexpr double kMinLeastSquaresTolerance = 1e-14;
        constexpr double kCeresStepTolerance = 1e-6;
        constexpr double kCeresStepScaleFloor = 1.0;
        constexpr double kCentralDifferenceDivisor = 2.0;
        constexpr double kMillisecondsPerSecond = 1000.0;
        constexpr double kDecimalBase = 10.0;
        constexpr int kOdeSampleCount = 10;
        constexpr double kOdeTimeTolerance = 1e-12;
        constexpr uint32_t kMaxOdePrecisionDigits = 15;
        constexpr double kMinOdeAbsoluteTolerance = 1e-16;
        constexpr double kOdeAbsoluteToleranceScale = 1e-2;
        constexpr int kFixedPointIterations = 3;
        constexpr std::string_view kSqrtCallPrefix = "sqrt:";

        struct MatrixDimensionError : std::invalid_argument {
                using std::invalid_argument::invalid_argument;
        };

        struct MatrixSingularError : std::invalid_argument {
                using std::invalid_argument::invalid_argument;
        };

        bool is_matrix_expression(const Node & node);
        Eigen::MatrixXd matrix_value(const Node & node);
        SymEngine::DenseMatrix symbolic_matrix(const Node & node);

        std::string strip_latex_spaces(std::string text) {
            text.erase(
                std::remove_if(
                    text.begin(),
                    text.end(),
                    [](unsigned char ch) { return std::isspace(ch) != 0; }
                ),
                text.end()
            );
            return text;
        }

        std::string number(double value, uint32_t precision) {
            std::ostringstream stream;
            stream << std::setprecision(
                          std::min<uint32_t>(
                              precision,
                              std::numeric_limits<double>::max_digits10
                          )
                      )
                   << value;
            return stream.str();
        }

        SolverNode scalar(std::string name, double value, uint32_t precision) {
            SolverNode result;
            result.kind =
                std::abs(value - std::round(value)) < kScalarIntegerTolerance
                    ? TEXSOLVE_RESULT_INTEGER
                    : TEXSOLVE_RESULT_REAL;
            result.name = std::move(name);
            result.exact = number(value, precision);
            result.approximation = result.exact;
            return result;
        }

        SolverNode complex_scalar(
            std::string name,
            double real,
            double imag,
            uint32_t precision
        ) {
            if (std::abs(imag) < kComplexImaginaryTolerance)
                return scalar(std::move(name), real, precision);
            SolverNode result;
            result.kind = TEXSOLVE_RESULT_COMPLEX;
            result.name = std::move(name);
            result.exact = number(real, precision) + (imag < 0 ? "" : "+") +
                           number(imag, precision) + "i";
            result.children.push_back(scalar("real", real, precision));
            result.children.push_back(scalar("imag", imag, precision));
            return result;
        }

        SolverNode basic_scalar(
            std::string name,
            const Basic & value,
            uint32_t precision
        ) {
            SolverNode result;
            result.name = std::move(name);
            result.exact = symengine_latex(value);
            if (SymEngine::is_a<SymEngine::Integer>(value))
                result.kind = TEXSOLVE_RESULT_INTEGER;
            else if (SymEngine::is_a<SymEngine::Rational>(value))
                result.kind = TEXSOLVE_RESULT_RATIONAL;
            else if (SymEngine::is_a_Complex(value)) {
                result.kind = TEXSOLVE_RESULT_COMPLEX;
                const auto & complex =
                    SymEngine::down_cast<const SymEngine::ComplexBase &>(value);
                result.children.push_back(
                    basic_scalar("real", *complex.real_part(), precision)
                );
                result.children.push_back(
                    basic_scalar("imag", *complex.imaginary_part(), precision)
                );
            } else
                result.kind = SymEngine::is_a_Number(value)
                                  ? TEXSOLVE_RESULT_REAL
                                  : TEXSOLVE_RESULT_SYMBOLIC;
            try {
                result.approximation =
                    number(SymEngine::eval_double(value), precision);
            } catch (...) {
            }
            return result;
        }

        RCP<const Basic> extract_integer_radical(
            const SymEngine::Integer & radicand
        ) {
            SymEngine::map_integer_uint factors;
            SymEngine::prime_factor_multiplicities(factors, radicand);
            RCP<const Basic> outside = SymEngine::integer(1);
            RCP<const Basic> inside = SymEngine::integer(1);
            for (const auto & [factor, multiplicity] : factors) {
                if (multiplicity / 2 != 0) {
                    outside = SymEngine::mul(
                        outside,
                        SymEngine::pow(
                            factor,
                            SymEngine::integer(multiplicity / 2)
                        )
                    );
                }
                if (multiplicity % 2 != 0)
                    inside = SymEngine::mul(inside, factor);
            }
            return SymEngine::mul(outside, SymEngine::sqrt(inside));
        }

        /** Extract square factors from exact integer radicals throughout an
         * expression. */
        RCP<const Basic> normalize_integer_radicals(
            const RCP<const Basic> & value
        ) {
            if (SymEngine::is_a<SymEngine::Pow>(*value)) {
                const auto & power =
                    SymEngine::down_cast<const SymEngine::Pow &>(*value);
                if (SymEngine::is_a<SymEngine::Integer>(*power.get_base()) &&
                    SymEngine::str(*power.get_exp()) == "1/2") {
                    const auto & radicand =
                        SymEngine::down_cast<const SymEngine::Integer &>(
                            *power.get_base()
                        );
                    // ponytail: avoid unbounded factorization; large radicals
                    // remain exact but less compact.
                    if (radicand.is_positive() &&
                        SymEngine::str(radicand).size() <= kMaxRadicandDigits) {
                        return extract_integer_radical(radicand);
                    }
                }
                return value;
            }
            if (SymEngine::is_a<SymEngine::Add>(*value)) {
                SymEngine::vec_basic terms;
                for (const auto & term : value->get_args())
                    terms.push_back(normalize_integer_radicals(term));
                return SymEngine::add(terms);
            }
            if (SymEngine::is_a<SymEngine::Mul>(*value)) {
                SymEngine::vec_basic factors;
                for (const auto & factor : value->get_args())
                    factors.push_back(normalize_integer_radicals(factor));
                return SymEngine::mul(factors);
            }
            return value;
        }

        SolverNode exact_scalar(std::string name, std::string exact) {
            SolverNode result;
            result.kind = TEXSOLVE_RESULT_SYMBOLIC;
            result.name = std::move(name);
            result.exact = std::move(exact);
            return result;
        }

        /** Normalize SymEngine set notation to compilable LaTeX and integer
         * parameters. */
        std::string normalized_set_latex(const Basic & value) {
            std::string result = symengine_latex(value);
            const auto replace_all = [&](std::string_view from,
                                         std::string_view to) {
                for (std::size_t position = 0;
                     (position = result.find(from, position)) !=
                     std::string::npos;) {
                    result.replace(position, from.size(), to);
                    position += to.size();
                }
            };
            replace_all(R"(n \in \left(-oo, oo\right))", R"(n \in \mathbb{Z})");
            replace_all("-oo", R"(-\infty)");
            replace_all("oo", R"(\infty)");
            return result;
        }

        SolverNode integer_node(std::string name, long value) {
            SolverNode result;
            result.kind = TEXSOLVE_RESULT_INTEGER;
            result.name = std::move(name);
            result.exact = std::to_string(value);
            return result;
        }

        SolverNode boolean_node(std::string name, bool value) {
            SolverNode result;
            result.kind = TEXSOLVE_RESULT_BOOLEAN;
            result.name = std::move(name);
            result.exact = value ? "true" : "false";
            return result;
        }

        SolverOutput failure(int status, int code, std::string message) {
            SolverOutput output;
            output.status = status;
            output.diagnostic_code = code;
            output.message = std::move(message);
            return output;
        }

        template <typename Operation>
        SolverOutput handle_matrix_errors(Operation && operation) {
            try {
                return operation();
            } catch (const MatrixDimensionError & error) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_DIMENSION_MISMATCH,
                    error.what()
                );
            } catch (const MatrixSingularError & error) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_SINGULAR_MATRIX,
                    error.what()
                );
            } catch (const std::exception & error) {
                return failure(
                    TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    error.what()
                );
            }
        }

        template <typename Operation>
        SolverOutput handle_analytic_errors(Operation && operation) {
            try {
                return operation();
            } catch (const std::exception & error) {
                return failure(
                    TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    error.what()
                );
            }
        }

        bool is_deadline_exceeded(
            std::chrono::steady_clock::time_point deadline
        ) {
            return std::chrono::steady_clock::now() >= deadline;
        }

        SolverOutput deadline_failure(std::string message) {
            return failure(
                TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                TEXSOLVE_DIAGNOSTIC_DEADLINE,
                std::move(message)
            );
        }

        void append_precision_metadata(SolverNode & node, uint32_t precision) {
            node.metadata.push_back(
                integer_node("precision_digits", precision)
            );
        }

        void append_precision_metadata_if_empty(
            SolverNode & node,
            uint32_t precision
        ) {
            if (node.metadata.empty())
                append_precision_metadata(node, precision);
        }

        SolverOutput make_root_set_output(
            std::string backend,
            uint32_t precision
        ) {
            SolverOutput output;
            output.root.kind = TEXSOLVE_RESULT_ROOT_SET;
            output.root.backend = std::move(backend);
            append_precision_metadata(output.root, precision);
            return output;
        }

        SolverNode make_root_node(
            SolverNode value,
            long multiplicity,
            std::string search_kind
        ) {
            SolverNode node;
            node.kind = TEXSOLVE_RESULT_ROOT;
            node.children.push_back(std::move(value));
            node.children.push_back(integer_node("multiplicity", multiplicity));
            node.children.push_back(
                exact_scalar("search_kind", std::move(search_kind))
            );
            return node;
        }

        void append_converged_metadata(
            SolverNode & root,
            long iterations,
            uint32_t precision
        ) {
            root.metadata.push_back(integer_node("iterations", iterations));
            root.metadata.push_back(boolean_node("converged", true));
            root.metadata.push_back(
                exact_scalar("termination_reason", "converged")
            );
            append_precision_metadata(root, precision);
        }

        SolverNode build_variable_mapping(
            const Node & root,
            const std::vector<double> & values,
            uint32_t precision
        ) {
            SolverNode variables;
            variables.kind = TEXSOLVE_RESULT_MAPPING;
            variables.name = "variables";
            for (std::size_t index = 0; index < values.size(); ++index) {
                variables.children.push_back(
                    scalar(root.children[index].text, values[index], precision)
                );
            }
            return variables;
        }

        bool is_objective_node(const Node & node) {
            return node.kind != NodeKind::Symbol;
        }

        std::vector<Node>::const_iterator find_objective_position(
            const Node & root
        ) {
            return std::find_if(
                root.children.begin(),
                root.children.end(),
                is_objective_node
            );
        }

        RCP<const Basic> parse_expression_difference(
            const Node & left,
            const Node & right
        ) {
            return SymEngine::sub(
                SymEngine::parse(to_backend_syntax(left)),
                SymEngine::parse(to_backend_syntax(right))
            );
        }

        double scalar_value(const Node & node) {
            const auto expression = SymEngine::parse(to_backend_syntax(node));
            return SymEngine::eval_double(*expression);
        }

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
            result.backend = "eigen";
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

        SolverNode matrix_node(
            const Eigen::MatrixXd & matrix,
            uint32_t precision
        ) {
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

        long numeric_matrix_rank(const Eigen::MatrixXd & matrix) {
            Eigen::FullPivLU<Eigen::MatrixXd> decomposition(matrix);
            return static_cast<long>(decomposition.rank());
        }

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
            root.backend = "eigen";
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

        SolverOutput solve_linear_armadillo(
            const Node & root,
            uint32_t precision
        ) {
            return handle_matrix_errors([&] {
                return solve_linear_armadillo_operation(root, precision);
            });
        }

        /** Collect free scalar symbols while respecting finite-fold index
         * scope. */
        void collect_symbols(
            const Node & node,
            std::vector<std::string> & symbols,
            const std::vector<std::string> & bound = {}
        ) {
            if (node.kind == NodeKind::Symbol && node.text != "\\pi" &&
                node.text != "e" && node.text != "i" &&
                std::find(bound.begin(), bound.end(), node.text) ==
                    bound.end() &&
                std::find(symbols.begin(), symbols.end(), node.text) ==
                    symbols.end()) {
                symbols.push_back(node.text);
            }
            if (node.kind == NodeKind::Fold && node.children.size() == 3) {
                collect_symbols(node.children[0], symbols, bound);
                collect_symbols(node.children[1], symbols, bound);
                auto fold_bound = bound;
                fold_bound.push_back(node.text.substr(node.text.find(':') + 1));
                collect_symbols(node.children[2], symbols, fold_bound);
                return;
            }
            for (const auto & child : node.children)
                collect_symbols(child, symbols, bound);
        }

        /** Return whether an equation side is the literal zero. */
        bool is_zero(const Node & node) {
            return (node.kind == NodeKind::Integer ||
                    node.kind == NodeKind::Real) &&
                   SymEngine::is_number_and_zero(
                       *SymEngine::parse(to_backend_syntax(node))
                   );
        }

        /** Return whether a node is sin(variable). */
        bool is_sine_of(const Node & node, std::string_view variable) {
            return node.kind == NodeKind::Call && node.text == "sin" &&
                   node.children.size() == 1 &&
                   node.children[0].kind == NodeKind::Symbol &&
                   node.children[0].text == variable;
        }

        SolverOutput empty_root_set(uint32_t precision) {
            return make_root_set_output("symengine", precision);
        }

        SolverOutput symbolic_solution(std::string exact, uint32_t precision) {
            SolverOutput output;
            output.root.kind = TEXSOLVE_RESULT_SYMBOLIC;
            output.root.backend = "symengine";
            output.root.exact = std::move(exact);
            append_precision_metadata(output.root, precision);
            return output;
        }

        bool polynomial_root_less(
            const std::complex<double> & left,
            const std::complex<double> & right
        ) {
            const bool left_real =
                std::abs(left.imag()) < kPolynomialImaginaryTolerance;
            const bool right_real =
                std::abs(right.imag()) < kPolynomialImaginaryTolerance;
            if (left_real != right_real)
                return left_real;
            if (std::abs(left.real() - right.real()) >
                kPolynomialSortTolerance) {
                return left.real() < right.real();
            }
            return left.imag() < right.imag();
        }

        Eigen::MatrixXd polynomial_companion_matrix(
            const std::vector<double> & coefficients,
            int degree
        ) {
            Eigen::MatrixXd companion = Eigen::MatrixXd::Zero(degree, degree);
            for (int index = 1; index < degree; ++index)
                companion(index, index - 1) = 1.0;
            for (int index = 0; index < degree; ++index) {
                companion(index, degree - 1) =
                    -coefficients[static_cast<std::size_t>(index)] /
                    coefficients.back();
            }
            return companion;
        }

        template <typename PolynomialPointer>
        bool fill_polynomial_coefficients(
            const PolynomialPointer & polynomial,
            std::vector<double> & coefficients
        ) {
            for (auto it = polynomial->begin(); it != polynomial->end(); ++it) {
                const auto coefficient = it->second.get_basic();
                if (!SymEngine::is_a_Number(*coefficient))
                    return false;
                const auto index = static_cast<std::size_t>(it->first);
                if (index < coefficients.size()) {
                    coefficients[index] = SymEngine::eval_double(*coefficient);
                }
            }
            return true;
        }

        std::vector<std::complex<double>> collect_polynomial_roots(
            const Eigen::EigenSolver<Eigen::MatrixXd> & solver,
            int degree
        ) {
            std::vector<std::complex<double>> roots;
            roots.reserve(static_cast<std::size_t>(degree));
            for (Eigen::Index index = 0; index < solver.eigenvalues().size();
                 ++index) {
                const auto value = solver.eigenvalues()[index];
                roots.emplace_back(value.real(), value.imag());
            }
            return roots;
        }

        // SymEngine's closed-form polynomial solver stops at quartic forms; the
        // companion matrix fallback still returns every root for higher
        // degrees.
        std::optional<std::vector<std::complex<double>>>
        numeric_polynomial_roots(
            const RCP<const Basic> & expression,
            const RCP<const SymEngine::Symbol> & variable
        ) {
            try {
                const auto polynomial =
                    SymEngine::from_basic<SymEngine::UExprPoly>(
                        expression,
                        variable,
                        true
                    );
                const int degree = polynomial->get_degree();
                if (degree < 1 || degree > kMaxPolynomialDegree)
                    return std::nullopt;
                std::vector<double> coefficients(
                    static_cast<std::size_t>(degree) + 1,
                    0.0
                );
                if (!fill_polynomial_coefficients(polynomial, coefficients)) {
                    return std::nullopt;
                }
                if (coefficients.back() == 0.0)
                    return std::nullopt;
                const Eigen::MatrixXd companion =
                    polynomial_companion_matrix(coefficients, degree);
                const Eigen::EigenSolver<Eigen::MatrixXd> solver(
                    companion,
                    false
                );
                if (solver.info() != Eigen::Success)
                    return std::nullopt;
                auto roots = collect_polynomial_roots(solver, degree);
                std::sort(roots.begin(), roots.end(), polynomial_root_less);
                return roots;
            } catch (...) {
                return std::nullopt;
            }
        }

        SolverOutput numeric_polynomial_root_set(
            const std::vector<std::complex<double>> & roots,
            uint32_t precision
        ) {
            SolverOutput output = make_root_set_output("eigen", precision);
            for (const auto & value : roots) {
                const double imaginary =
                    std::abs(value.imag()) < kPolynomialImaginaryTolerance
                        ? 0.0
                        : value.imag();
                output.root.children.push_back(make_root_node(
                    complex_scalar("value", value.real(), imaginary, precision),
                    1,
                    "local"
                ));
            }
            return output;
        }

        using ApproximateRoot = std::pair<RCP<const Basic>, double>;

        struct InequalityInterval {
                bool has_lower = false;
                bool lower_closed = false;
                std::string lower;
                bool has_upper = false;
                bool upper_closed = false;
                std::string upper;
        };

        bool is_inequality_relation(std::string_view relation) {
            return relation == "<" || relation == ">" || relation == "\\le" ||
                   relation == "\\ge";
        }

        bool inequality_holds(std::string_view relation, double value) {
            if (relation == "\\le")
                return value <= 0.0;
            if (relation == "<")
                return value < 0.0;
            if (relation == "\\ge")
                return value >= 0.0;
            return value > 0.0;
        }

        double evaluate_inequality_expression(
            const RCP<const Basic> & expression,
            const RCP<const SymEngine::Symbol> & unknown,
            double value
        ) {
            return SymEngine::eval_double(*expression->subs({
                {unknown, SymEngine::real_double(value)}
            }));
        }

        std::optional<std::vector<ApproximateRoot>> solve_inequality_roots(
            const RCP<const Basic> & expression,
            const RCP<const SymEngine::Symbol> & unknown
        ) {
            std::vector<ApproximateRoot> roots;
            const auto solutions = SymEngine::solve(expression, unknown);
            if (SymEngine::is_a<SymEngine::FiniteSet>(*solutions)) {
                for (const auto & candidate : solutions->get_args()) {
                    const auto approximate =
                        SymEngine::eval_complex_double(*candidate);
                    if (std::abs(approximate.imag()) >
                        kInequalityImaginaryTolerance)
                        continue;
                    roots.emplace_back(candidate, approximate.real());
                }
            } else if (!SymEngine::is_a<SymEngine::EmptySet>(*solutions)) {
                return std::nullopt;
            }
            return roots;
        }

        void sort_unique_inequality_roots(
            std::vector<ApproximateRoot> & roots
        ) {
            std::sort(
                roots.begin(),
                roots.end(),
                [](const auto & left, const auto & right) {
                    return left.second < right.second;
                }
            );
            std::vector<ApproximateRoot> unique_roots;
            for (const auto & entry : roots) {
                if (unique_roots.empty() ||
                    std::abs(unique_roots.back().second - entry.second) >
                        kInequalityDuplicateTolerance) {
                    unique_roots.push_back(entry);
                }
            }
            roots = std::move(unique_roots);
        }

        double inequality_segment_sample(
            const std::vector<ApproximateRoot> & roots,
            std::size_t index
        ) {
            const std::size_t count = roots.size();
            if (count == 0)
                return 0.0;
            if (index == 0)
                return roots.front().second - kIntervalSampleOffset;
            if (index == count)
                return roots.back().second + kIntervalSampleOffset;
            return (roots[index - 1].second + roots[index].second) / 2.0;
        }

        std::vector<bool> evaluate_inequality_segments(
            const RCP<const Basic> & expression,
            const RCP<const SymEngine::Symbol> & unknown,
            const std::vector<ApproximateRoot> & roots,
            std::string_view relation
        ) {
            std::vector<bool> segments(roots.size() + 1, false);
            for (std::size_t index = 0; index < segments.size(); ++index) {
                const double sample = inequality_segment_sample(roots, index);
                segments[index] = inequality_holds(
                    relation,
                    evaluate_inequality_expression(expression, unknown, sample)
                );
            }
            return segments;
        }

        std::vector<bool> evaluate_included_roots(
            const RCP<const Basic> & expression,
            const RCP<const SymEngine::Symbol> & unknown,
            const std::vector<ApproximateRoot> & roots,
            bool inclusive
        ) {
            std::vector<bool> included(roots.size(), false);
            if (!inclusive)
                return included;
            for (std::size_t index = 0; index < roots.size(); ++index) {
                double value = 0.0;
                try {
                    value = evaluate_inequality_expression(
                        expression,
                        unknown,
                        roots[index].second
                    );
                } catch (...) {
                    value = kFallbackEvaluationValue;
                }
                included[index] =
                    std::abs(value) <= kInequalityInclusionTolerance;
            }
            return included;
        }

        std::string inequality_root_text(const ApproximateRoot & root) {
            return strip_latex_spaces(symengine_latex(*root.first));
        }

        void append_inequality_interval(
            std::vector<InequalityInterval> & intervals,
            InequalityInterval interval,
            std::size_t index,
            const std::vector<bool> & included
        ) {
            if (!intervals.empty() && index > 0 && included[index - 1] &&
                intervals.back().has_upper && !interval.has_lower) {
                intervals.back() = std::move(interval);
            } else if (
                !intervals.empty() && index > 0 && included[index - 1] &&
                intervals.back().has_upper && interval.has_lower &&
                intervals.back().upper == interval.lower
            ) {
                intervals.back().has_upper = interval.has_upper;
                intervals.back().upper = interval.upper;
                intervals.back().upper_closed = interval.upper_closed;
            } else {
                intervals.push_back(std::move(interval));
            }
        }

        void append_inequality_point_intervals(
            std::vector<InequalityInterval> & intervals,
            const std::vector<ApproximateRoot> & roots,
            const std::vector<bool> & segments,
            const std::vector<bool> & included
        ) {
            for (std::size_t index = 0; index < roots.size(); ++index) {
                if (!included[index] || segments[index] || segments[index + 1])
                    continue;
                InequalityInterval point;
                point.has_lower = true;
                point.lower_closed = true;
                point.lower = inequality_root_text(roots[index]);
                point.has_upper = true;
                point.upper_closed = true;
                point.upper = point.lower;
                intervals.push_back(std::move(point));
            }
        }

        std::vector<InequalityInterval> build_inequality_intervals(
            const std::vector<ApproximateRoot> & roots,
            const std::vector<bool> & segments,
            const std::vector<bool> & included
        ) {
            const std::size_t count = roots.size();
            std::vector<InequalityInterval> intervals;
            for (std::size_t index = 0; index <= count; ++index) {
                if (!segments[index])
                    continue;
                InequalityInterval interval;
                if (index > 0) {
                    interval.has_lower = true;
                    interval.lower = inequality_root_text(roots[index - 1]);
                    interval.lower_closed = included[index - 1];
                }
                if (index < count) {
                    interval.has_upper = true;
                    interval.upper = inequality_root_text(roots[index]);
                    interval.upper_closed = included[index];
                }
                append_inequality_interval(
                    intervals,
                    std::move(interval),
                    index,
                    included
                );
            }
            append_inequality_point_intervals(
                intervals,
                roots,
                segments,
                included
            );
            return intervals;
        }

        std::string format_inequality_interval(
            const std::string & variable,
            const InequalityInterval & interval
        ) {
            if (!interval.has_lower && !interval.has_upper) {
                return variable + " \\in \\mathbb{R}";
            }
            if (interval.has_lower && interval.has_upper &&
                interval.lower == interval.upper && interval.lower_closed &&
                interval.upper_closed) {
                return variable + " = " + interval.lower;
            }
            if (!interval.has_lower) {
                return variable + (interval.upper_closed ? " \\le " : " < ") +
                       interval.upper;
            }
            if (!interval.has_upper) {
                return interval.lower +
                       (interval.lower_closed ? " \\le " : " < ") + variable;
            }
            return interval.lower + (interval.lower_closed ? " \\le " : " < ") +
                   variable + (interval.upper_closed ? " \\le " : " < ") +
                   interval.upper;
        }

        SolverOutput build_inequality_solution(
            const std::vector<InequalityInterval> & intervals,
            const std::string & variable,
            uint32_t precision
        ) {
            std::vector<std::string> components;
            for (const auto & interval : intervals) {
                components.push_back(
                    format_inequality_interval(variable, interval)
                );
            }
            if (components.empty())
                return symbolic_solution("\\emptyset", precision);
            std::string exact;
            for (const auto & component : components) {
                if (!exact.empty())
                    exact += " \\cup ";
                exact += component;
            }
            return symbolic_solution(std::move(exact), precision);
        }

        SolverOutput solve_inequality_expression(
            const Node & root,
            const std::string & symbol,
            uint32_t precision
        ) {
            const auto unknown = SymEngine::symbol(symbol);
            auto expression =
                parse_expression_difference(root.children[0], root.children[1]);
            const bool inclusive = root.text == "\\le" || root.text == "\\ge";
            auto roots = solve_inequality_roots(expression, unknown);
            if (!roots) {
                return failure(
                    TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "inequality solution is not a finite real set"
                );
            }
            sort_unique_inequality_roots(*roots);
            const auto segments = evaluate_inequality_segments(
                expression,
                unknown,
                *roots,
                root.text
            );
            const auto included =
                evaluate_included_roots(expression, unknown, *roots, inclusive);
            if (roots->empty()) {
                const std::string exact = segments.front()
                                              ? symbol + " \\in \\mathbb{R}"
                                              : std::string{"\\emptyset"};
                return symbolic_solution(exact, precision);
            }
            const auto intervals =
                build_inequality_intervals(*roots, segments, included);
            return build_inequality_solution(intervals, symbol, precision);
        }

        SolverOutput solve_inequality(const Node & root, uint32_t precision) {
            if (root.children.size() != 2) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "inequality is incomplete"
                );
            }
            std::vector<std::string> symbols;
            collect_symbols(root, symbols);
            if (symbols.size() != 1) {
                return failure(
                    TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "inequality requires exactly one unknown"
                );
            }
            return handle_analytic_errors([&] {
                return solve_inequality_expression(
                    root,
                    symbols.front(),
                    precision
                );
            });
        }

        struct EquationContext {
                const Node & root;
                const std::map<std::string, Node> & bindings;
                uint32_t max_iterations;
                uint32_t precision;
                std::chrono::steady_clock::time_point deadline;
        };

        struct EquationState {
                std::vector<std::string> symbols;
                const Node * fold = nullptr;
                RCP<const Basic> expression;
                std::vector<RCP<const Basic>> precomputed_root_values;
                std::vector<RCP<const Basic>> values;
                RCP<const SymEngine::Symbol> variable;
                RCP<const SymEngine::Set> solutions;
                bool radical_solution_set_is_finite = false;
        };

        struct OrderedRoot {
                RCP<const Basic> value;
                std::complex<double> approximate;
        };

        void fill_linear_system(
            const Node & root,
            const std::vector<std::string> & symbols,
            Eigen::MatrixXd & coefficients,
            Eigen::VectorXd & constants
        ) {
            SymEngine::map_basic_basic zeros;
            for (const auto & symbol : symbols) {
                zeros[SymEngine::symbol(symbol)] = SymEngine::integer(0);
            }
            for (std::size_t row = 0; row < root.children.size(); ++row) {
                const auto & equation = root.children[row];
                auto expression = parse_expression_difference(
                    equation.children[0],
                    equation.children[1]
                );
                constants(static_cast<Eigen::Index>(row)) =
                    -SymEngine::eval_double(*expression->subs(zeros));
                for (std::size_t col = 0; col < symbols.size(); ++col) {
                    coefficients(
                        static_cast<Eigen::Index>(row),
                        static_cast<Eigen::Index>(col)
                    ) =
                        SymEngine::eval_double(
                            *expression->diff(SymEngine::symbol(symbols[col]))
                                 ->subs(zeros)
                        );
                }
            }
        }

        SolverOutput build_linear_system_output(
            const std::vector<std::string> & symbols,
            const Eigen::VectorXd & solution,
            uint32_t precision
        ) {
            SolverOutput output;
            output.root.kind = TEXSOLVE_RESULT_MAPPING;
            output.root.backend = "eigen";
            for (std::size_t index = 0; index < symbols.size(); ++index) {
                output.root.children.push_back(scalar(
                    symbols[index],
                    solution(static_cast<Eigen::Index>(index)),
                    precision
                ));
            }
            append_precision_metadata(output.root, precision);
            return output;
        }

        SolverOutput solve_equation_cases(
            const Node & root,
            uint32_t precision
        ) {
            std::vector<std::string> symbols;
            for (const auto & equation : root.children)
                collect_symbols(equation, symbols);
            std::sort(symbols.begin(), symbols.end());
            if (symbols.empty() || root.children.size() != symbols.size()) {
                return failure(
                    TEXSOLVE_STATUS_INVALID_ARGUMENT,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "linear system must have one equation per unknown"
                );
            }
            Eigen::MatrixXd coefficients(root.children.size(), symbols.size());
            Eigen::VectorXd constants(root.children.size());
            try {
                fill_linear_system(root, symbols, coefficients, constants);
                const auto decomposition = coefficients.fullPivLu();
                if (decomposition.rank() != coefficients.cols()) {
                    return failure(
                        TEXSOLVE_STATUS_SEMANTIC_ERROR,
                        TEXSOLVE_DIAGNOSTIC_SINGULAR_MATRIX,
                        "linear system is singular or underdetermined"
                    );
                }
                const Eigen::VectorXd solution = decomposition.solve(constants);
                return build_linear_system_output(symbols, solution, precision);
            } catch (const std::exception & error) {
                return failure(
                    TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    error.what()
                );
            }
        }

        const Node * find_fold_node(const Node & root) {
            if (root.children[0].kind == NodeKind::Fold)
                return &root.children[0];
            if (root.children[1].kind == NodeKind::Fold)
                return &root.children[1];
            return nullptr;
        }

        void substitute_bound_parameters(
            const EquationContext & context,
            EquationState & state
        ) {
            if (state.symbols.size() <= 1)
                return;
            std::vector<std::string> unbound;
            for (const auto & name : state.symbols) {
                if (!context.bindings.contains(name))
                    unbound.push_back(name);
            }
            if (unbound.size() == 1 && unbound.size() < state.symbols.size()) {
                SymEngine::map_basic_basic substitutions;
                for (const auto & name : state.symbols) {
                    if (name == unbound.front())
                        continue;
                    substitutions[SymEngine::symbol(name)] = SymEngine::parse(
                        to_backend_syntax(context.bindings.at(name))
                    );
                }
                state.expression = state.expression->subs(substitutions);
                state.symbols = unbound;
            }
        }

        std::optional<SolverOutput> zero_numerator_outcome(
            const RCP<const Basic> & expression,
            uint32_t precision
        ) {
            RCP<const Basic> numerator;
            RCP<const Basic> denominator;
            SymEngine::as_numer_denom(
                expression,
                SymEngine::outArg(numerator),
                SymEngine::outArg(denominator)
            );
            if (SymEngine::free_symbols(*numerator).empty() &&
                !SymEngine::is_number_and_zero(*numerator)) {
                return empty_root_set(precision);
            }
            return std::nullopt;
        }

        bool is_absolute_call(const Node & node) {
            return node.kind == NodeKind::Call && node.text == "abs" &&
                   node.children.size() == 1;
        }

        struct ExactRationalConstant {
                RCP<const Basic> expression;
                double numeric = 0.0;
        };

        std::optional<ExactRationalConstant> parse_exact_rational_constant(
            const Node & node
        ) {
            auto expression = SymEngine::parse(to_backend_syntax(node));
            const bool is_exact_rational =
                (SymEngine::is_a<SymEngine::Integer>(*expression) ||
                 SymEngine::is_a<SymEngine::Rational>(*expression)) &&
                SymEngine::free_symbols(*expression).empty();
            if (!is_exact_rational)
                return std::nullopt;
            double numeric = 0.0;
            try {
                numeric = SymEngine::eval_double(*expression);
            } catch (...) {
                numeric = kFallbackEvaluationValue;
            }
            return ExactRationalConstant{std::move(expression), numeric};
        }

        std::optional<SolverOutput> simplify_absolute_equation(
            const EquationContext & context,
            EquationState & state
        ) {
            if (state.symbols.size() != 1 ||
                is_absolute_call(context.root.children[0]) ==
                    is_absolute_call(context.root.children[1])) {
                return std::nullopt;
            }
            const bool left_is_absolute =
                is_absolute_call(context.root.children[0]);
            const Node & absolute_node = left_is_absolute
                                             ? context.root.children[0]
                                             : context.root.children[1];
            const Node & other_node = left_is_absolute
                                          ? context.root.children[1]
                                          : context.root.children[0];
            const auto constant = parse_exact_rational_constant(other_node);
            if (!constant)
                return std::nullopt;
            if (constant->numeric < 0)
                return empty_root_set(context.precision);
            const auto inner = SymEngine::parse(
                to_backend_syntax(absolute_node.children.front())
            );
            if (constant->numeric == 0) {
                state.expression = inner;
            } else {
                state.expression = SymEngine::mul(
                    SymEngine::sub(inner, constant->expression),
                    SymEngine::add(inner, constant->expression)
                );
            }
            return std::nullopt;
        }

        std::optional<SolverOutput> prepare_non_fold_equation(
            const EquationContext & context,
            EquationState & state
        ) {
            state.expression = parse_expression_difference(
                context.root.children[0],
                context.root.children[1]
            );
            if (SymEngine::is_number_and_zero(*state.expression)) {
                const std::string unknown =
                    state.symbols.empty() ? "x" : state.symbols.front();
                return symbolic_solution(
                    unknown + " \\in \\mathbb{R}",
                    context.precision
                );
            }
            substitute_bound_parameters(context, state);
            if (state.symbols.size() > 1) {
                return failure(
                    TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "equation with multiple unbound symbols is unsupported; "
                    "bind parameters or use a relation set"
                );
            }
            if (state.symbols.size() == 1) {
                if (auto outcome = zero_numerator_outcome(
                        state.expression,
                        context.precision
                    )) {
                    return outcome;
                }
            }
            return simplify_absolute_equation(context, state);
        }

        bool is_cube_power_of(
            const Node & power_node,
            std::string_view variable
        ) {
            return power_node.kind == NodeKind::Binary &&
                   power_node.text == "^" && power_node.children.size() == 2 &&
                   power_node.children[0].kind == NodeKind::Symbol &&
                   power_node.children[0].text == variable &&
                   power_node.children[1].kind == NodeKind::Integer &&
                   power_node.children[1].text == "3";
        }

        std::vector<RCP<const Basic>> cube_root_branches(
            const RCP<const Basic> & value_expression,
            double numeric
        ) {
            const bool negative = numeric < 0;
            const auto magnitude =
                negative ? SymEngine::neg(value_expression) : value_expression;
            const auto exponent =
                SymEngine::div(SymEngine::one, SymEngine::integer(3));
            auto real_root = SymEngine::pow(magnitude, exponent);
            if (negative)
                real_root = SymEngine::neg(real_root);
            const auto omega = SymEngine::mul(
                SymEngine::div(
                    SymEngine::sqrt(SymEngine::integer(3)),
                    SymEngine::integer(2)
                ),
                SymEngine::rcp_static_cast<const Basic>(SymEngine::I)
            );
            const auto minus_half =
                SymEngine::div(SymEngine::integer(-1), SymEngine::integer(2));
            return {
                SymEngine::expand(real_root),
                SymEngine::expand(
                    SymEngine::mul(real_root, SymEngine::add(minus_half, omega))
                ),
                SymEngine::expand(
                    SymEngine::mul(real_root, SymEngine::sub(minus_half, omega))
                )
            };
        }

        bool match_cube_equation(
            const Node & power_node,
            const Node & value_node,
            std::string_view variable,
            std::vector<RCP<const Basic>> & precomputed_root_values
        ) {
            if (!is_cube_power_of(power_node, variable))
                return false;
            auto value_expression =
                SymEngine::parse(to_backend_syntax(value_node));
            if (!SymEngine::free_symbols(*value_expression).empty())
                return false;
            if (!SymEngine::is_a<SymEngine::Integer>(*value_expression) &&
                !SymEngine::is_a<SymEngine::Rational>(*value_expression)) {
                return false;
            }
            double numeric = 0.0;
            try {
                numeric = SymEngine::eval_double(*value_expression);
            } catch (...) {
                return false;
            }
            precomputed_root_values =
                cube_root_branches(value_expression, numeric);
            return true;
        }

        const Node * finite_product_target(
            const Node & root,
            const Node * fold,
            const std::string & symbol
        ) {
            if (fold == nullptr)
                return nullptr;
            const Node * target = fold == &root.children[0] ? &root.children[1]
                                  : fold == &root.children[1]
                                      ? &root.children[0]
                                      : nullptr;
            if (target == nullptr || !fold->text.starts_with("product:") ||
                fold->children.size() != 3 ||
                fold->children[0].kind != NodeKind::Integer ||
                fold->children[0].text != "1" ||
                fold->children[1].kind != NodeKind::Symbol ||
                fold->children[1].text != symbol ||
                fold->children[2].kind != NodeKind::Symbol ||
                fold->children[2].text !=
                    fold->text.substr(fold->text.find(':') + 1)) {
                return nullptr;
            }
            return target;
        }

        SolverOutput positive_integer_product_result(
            const std::string & symbol,
            std::optional<uint32_t> value,
            uint32_t precision
        ) {
            SolverOutput output = make_root_set_output("symengine", precision);
            if (value) {
                output.root.children.push_back(
                    make_root_node(integer_node("value", *value), 1, "analytic")
                );
            }
            output.root.metadata.push_back(
                exact_scalar("domain", symbol + " \\in \\mathbb{Z}_{>0}")
            );
            return output;
        }

        SolverOutput solve_finite_product_loop(
            const EquationContext & context,
            const SymEngine::Integer & requested_integer,
            const std::string & symbol
        ) {
            RCP<const Basic> product = SymEngine::integer(1);
            for (uint32_t value = 1; value <= context.max_iterations; ++value) {
                if (is_deadline_exceeded(context.deadline)) {
                    return deadline_failure("equation solve deadline exceeded");
                }
                product = SymEngine::mul(product, SymEngine::integer(value));
                const auto & product_integer =
                    SymEngine::down_cast<const SymEngine::Integer &>(*product);
                if (SymEngine::eq(product_integer, requested_integer)) {
                    return positive_integer_product_result(
                        symbol,
                        value,
                        context.precision
                    );
                }
                if (product_integer.as_integer_class() >
                    requested_integer.as_integer_class()) {
                    return positive_integer_product_result(
                        symbol,
                        std::nullopt,
                        context.precision
                    );
                }
            }
            return failure(
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_ITERATION_LIMIT,
                "finite product equation iteration limit exceeded"
            );
        }

        SolverOutput solve_finite_product_equation(
            const EquationContext & context,
            const Node & target,
            const std::string & symbol
        ) {
            const auto requested = SymEngine::parse(to_backend_syntax(target));
            if (!SymEngine::is_a<SymEngine::Integer>(*requested) ||
                !SymEngine::down_cast<const SymEngine::Integer &>(*requested)
                     .is_positive()) {
                return positive_integer_product_result(
                    symbol,
                    std::nullopt,
                    context.precision
                );
            }
            return solve_finite_product_loop(
                context,
                SymEngine::down_cast<const SymEngine::Integer &>(*requested),
                symbol
            );
        }

        bool is_sine_equation(const Node & root, const std::string & symbol) {
            return (is_sine_of(root.children[0], symbol) &&
                    is_zero(root.children[1])) ||
                   (is_sine_of(root.children[1], symbol) &&
                    is_zero(root.children[0]));
        }

        SolverOutput solve_sine_equation(
            const EquationContext & context,
            const std::string & symbol
        ) {
            const std::string parameter = symbol == "n" ? "k" : "n";
            SolverOutput output =
                make_root_set_output("symengine", context.precision);
            output.root.children.push_back(make_root_node(
                exact_scalar("value", parameter + " \\pi"),
                1,
                "analytic"
            ));
            output.root.metadata.push_back(
                exact_scalar("domain", parameter + " \\in \\mathbb{Z}")
            );
            return output;
        }

        RCP<const SymEngine::Set> empty_solution_set() {
            RCP<const SymEngine::Set> solutions;
            solutions = SymEngine::emptyset();
            return solutions;
        }

        std::optional<RCP<const SymEngine::Set>> compute_symbolic_solutions(
            const EquationContext & context,
            const EquationState & state
        ) {
            if (!state.precomputed_root_values.empty()) {
                return empty_solution_set();
            }
            try {
                if (is_deadline_exceeded(context.deadline))
                    return std::nullopt;
                RCP<const SymEngine::Set> solutions;
                if (context.bindings.contains(state.symbols.front())) {
                    solutions = empty_solution_set();
                } else {
                    solutions =
                        SymEngine::solve(state.expression, state.variable);
                }
                if (is_deadline_exceeded(context.deadline))
                    return std::nullopt;
                return solutions;
            } catch (...) {
                return empty_solution_set();
            }
        }

        std::optional<unsigned long> radical_root_degree(const Node & node) {
            if (node.kind != NodeKind::Call ||
                !node.text.starts_with(kSqrtCallPrefix) ||
                node.children.size() != 1) {
                return std::nullopt;
            }
            try {
                return std::stoul(node.text.substr(kSqrtCallPrefix.size()));
            } catch (...) {
                return std::nullopt;
            }
        }

        RCP<const Basic> transformed_radical_expression(
            const Node & root,
            const std::optional<unsigned long> & left_degree,
            const std::optional<unsigned long> & right_degree
        ) {
            if (left_degree && right_degree && left_degree == right_degree) {
                return SymEngine::sub(
                    SymEngine::parse(
                        to_backend_syntax(root.children[0].children[0])
                    ),
                    SymEngine::parse(
                        to_backend_syntax(root.children[1].children[0])
                    )
                );
            }
            if (left_degree) {
                return SymEngine::sub(
                    SymEngine::parse(
                        to_backend_syntax(root.children[0].children[0])
                    ),
                    SymEngine::pow(
                        SymEngine::parse(to_backend_syntax(root.children[1])),
                        SymEngine::integer(*left_degree)
                    )
                );
            }
            return SymEngine::sub(
                SymEngine::pow(
                    SymEngine::parse(to_backend_syntax(root.children[0])),
                    SymEngine::integer(*right_degree)
                ),
                SymEngine::parse(
                    to_backend_syntax(root.children[1].children[0])
                )
            );
        }

        void record_radical_solution_set(
            EquationState & state,
            const RCP<const SymEngine::Set> & radical_solutions
        ) {
            if (SymEngine::is_a<SymEngine::EmptySet>(*radical_solutions)) {
                state.radical_solution_set_is_finite = true;
                return;
            }
            if (!SymEngine::is_a<SymEngine::FiniteSet>(*radical_solutions)) {
                return;
            }
            state.radical_solution_set_is_finite = true;
            for (const auto & candidate : radical_solutions->get_args()) {
                const auto left = state.expression->subs({
                    {state.variable, candidate}
                });
                if (SymEngine::is_number_and_zero(*left)) {
                    state.values.push_back(candidate);
                }
            }
        }

        std::optional<SolverOutput> apply_radical_solutions(
            const EquationContext & context,
            EquationState & state,
            const std::optional<unsigned long> & left_degree,
            const std::optional<unsigned long> & right_degree
        ) {
            if (!state.values.empty() || (!left_degree && !right_degree)) {
                return std::nullopt;
            }
            try {
                const auto transformed = transformed_radical_expression(
                    context.root,
                    left_degree,
                    right_degree
                );
                if (is_deadline_exceeded(context.deadline)) {
                    return deadline_failure("equation solve deadline exceeded");
                }
                const auto radical_solutions =
                    SymEngine::solve(transformed, state.variable);
                if (is_deadline_exceeded(context.deadline)) {
                    return deadline_failure("equation solve deadline exceeded");
                }
                record_radical_solution_set(state, radical_solutions);
            } catch (...) {
            }
            return std::nullopt;
        }

        std::optional<SolverOutput> search_radical_solutions(
            const EquationContext & context,
            EquationState & state
        ) {
            const auto left_degree =
                radical_root_degree(context.root.children[0]);
            const auto right_degree =
                radical_root_degree(context.root.children[1]);
            return apply_radical_solutions(
                context,
                state,
                left_degree,
                right_degree
            );
        }

        SolverOutput solve_image_set_solution(
            const EquationContext & context,
            const RCP<const SymEngine::Set> & solutions
        ) {
            SolverOutput output =
                make_root_set_output("symengine", context.precision);
            auto family = basic_scalar("value", *solutions, context.precision);
            family.exact = normalized_set_latex(*solutions);
            output.root.children.push_back(
                make_root_node(std::move(family), 1, "analytic")
            );
            output.root.metadata.push_back(
                exact_scalar("domain", R"(n \in \mathbb{Z})")
            );
            return output;
        }

        struct NewtonOutcome {
                bool converged = false;
                bool deadline_exceeded = false;
        };

        NewtonOutcome newton_iterate(
            const EquationContext & context,
            const EquationState & state,
            const RCP<const Basic> & derivative,
            double & value
        ) {
            const uint32_t iteration_limit = std::min<uint32_t>(
                context.max_iterations,
                kMaxNewtonIterations
            );
            bool converged = false;
            for (uint32_t iteration = 0; iteration < iteration_limit;
                 ++iteration) {
                if (is_deadline_exceeded(context.deadline))
                    return {false, true};
                const auto substitution = SymEngine::map_basic_basic{
                    {state.variable, SymEngine::real_double(value)}
                };
                const double residual = SymEngine::eval_double(
                    *state.expression->subs(substitution)
                );
                const double slope =
                    SymEngine::eval_double(*derivative->subs(substitution));
                if (std::abs(residual) < kNewtonResidualTolerance) {
                    converged = true;
                    break;
                }
                if (std::abs(slope) < kNewtonSlopeTolerance)
                    break;
                value -= residual / slope;
            }
            return {converged, false};
        }

        std::optional<SolverOutput> solve_fallback_numeric_roots(
            const EquationContext & context,
            EquationState & state
        ) {
            if (const auto numeric_roots =
                    numeric_polynomial_roots(state.expression, state.variable);
                numeric_roots && !numeric_roots->empty()) {
                return numeric_polynomial_root_set(
                    *numeric_roots,
                    context.precision
                );
            }
            const auto initial = context.bindings.find(state.symbols.front());
            if (initial == context.bindings.end()) {
                return failure(
                    TEXSOLVE_STATUS_INVALID_ARGUMENT,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "no analytic solution is available for this equation; "
                    "provide a numeric initial value or interval"
                );
            }
            double value = scalar_value(initial->second);
            const auto derivative = state.expression->diff(state.variable);
            const auto outcome =
                newton_iterate(context, state, derivative, value);
            if (outcome.deadline_exceeded) {
                return deadline_failure("equation solve deadline exceeded");
            }
            if (!outcome.converged) {
                return failure(
                    TEXSOLVE_STATUS_NOT_CONVERGED,
                    TEXSOLVE_DIAGNOSTIC_NOT_CONVERGED,
                    "numeric root search did not converge"
                );
            }
            state.values.push_back(SymEngine::real_double(value));
            return std::nullopt;
        }

        std::optional<long> compute_root_multiplicity(
            const EquationContext & context,
            const EquationState & state,
            const RCP<const Basic> & value
        ) {
            long multiplicity = 0;
            auto derivative = state.expression;
            while (!SymEngine::is_number_and_zero(*derivative)) {
                if (is_deadline_exceeded(context.deadline))
                    return std::nullopt;
                const auto at_root = derivative->subs({
                    {state.variable, value}
                });
                if (!SymEngine::is_number_and_zero(*at_root))
                    break;
                ++multiplicity;
                derivative = derivative->diff(state.variable);
            }
            return std::max<long>(1, multiplicity);
        }

        std::optional<SolverNode> build_ordered_root_node(
            const EquationContext & context,
            const EquationState & state,
            const RCP<const Basic> & value
        ) {
            const bool local = SymEngine::is_a<SymEngine::RealDouble>(*value);
            long multiplicity = 1;
            if (!local) {
                const auto computed =
                    compute_root_multiplicity(context, state, value);
                if (!computed)
                    return std::nullopt;
                multiplicity = *computed;
            }
            auto value_node = basic_scalar("value", *value, context.precision);
            return make_root_node(
                std::move(value_node),
                multiplicity,
                local ? "local" : "analytic"
            );
        }

        bool ordered_root_less(
            const OrderedRoot & left,
            const OrderedRoot & right
        ) {
            const bool left_real = std::abs(left.approximate.imag()) <
                                   kRootOrderImaginaryTolerance;
            const bool right_real = std::abs(right.approximate.imag()) <
                                    kRootOrderImaginaryTolerance;
            if (left_real != right_real)
                return left_real;
            if (left.approximate.real() != right.approximate.real()) {
                return left.approximate.real() < right.approximate.real();
            }
            if (left.approximate.imag() != right.approximate.imag()) {
                return left.approximate.imag() < right.approximate.imag();
            }
            return SymEngine::str(*left.value) < SymEngine::str(*right.value);
        }

        SolverOutput build_ordered_root_set(
            const EquationContext & context,
            EquationState & state
        ) {
            for (auto & value : state.values) {
                value = normalize_integer_radicals(SymEngine::simplify(value));
            }
            std::vector<OrderedRoot> ordered;
            ordered.reserve(state.values.size());
            for (const auto & value : state.values) {
                ordered.push_back(
                    {value, SymEngine::eval_complex_double(*value)}
                );
            }
            std::sort(ordered.begin(), ordered.end(), ordered_root_less);
            SolverOutput output =
                make_root_set_output("symengine", context.precision);
            for (const auto & ordered_root : ordered) {
                const auto root_node =
                    build_ordered_root_node(context, state, ordered_root.value);
                if (!root_node) {
                    return deadline_failure(
                        "root multiplicity deadline exceeded"
                    );
                }
                output.root.children.push_back(std::move(*root_node));
            }
            return output;
        }

        std::optional<SolverOutput> solve_symbolic_shortcuts(
            const EquationContext & context,
            EquationState & state
        ) {
            if (state.values.empty() &&
                (SymEngine::is_a<SymEngine::ImageSet>(*state.solutions) ||
                 SymEngine::is_a<SymEngine::Union>(*state.solutions))) {
                return solve_image_set_solution(context, state.solutions);
            }
            if (state.values.empty() && state.radical_solution_set_is_finite) {
                return make_root_set_output("symengine", context.precision);
            }
            if (state.values.empty()) {
                if (auto outcome =
                        solve_fallback_numeric_roots(context, state)) {
                    return std::move(*outcome);
                }
            }
            return std::nullopt;
        }

        SolverOutput solve_symbolic_equation(
            const EquationContext & context,
            EquationState & state
        ) {
            if (state.expression.is_null()) {
                state.expression = parse_expression_difference(
                    context.root.children[0],
                    context.root.children[1]
                );
            }
            const auto solutions = compute_symbolic_solutions(context, state);
            if (!solutions) {
                return deadline_failure("equation solve deadline exceeded");
            }
            if (is_deadline_exceeded(context.deadline)) {
                return deadline_failure("equation solve deadline exceeded");
            }
            state.solutions = *solutions;
            state.values = state.precomputed_root_values;
            if (state.values.empty() &&
                SymEngine::is_a<SymEngine::FiniteSet>(*state.solutions)) {
                state.values = state.solutions->get_args();
            }
            if (auto outcome = search_radical_solutions(context, state)) {
                return std::move(*outcome);
            }
            if (auto outcome = solve_symbolic_shortcuts(context, state)) {
                return std::move(*outcome);
            }
            return build_ordered_root_set(context, state);
        }

        void try_precompute_cube_roots(
            const EquationContext & context,
            EquationState & state
        ) {
            if (state.fold != nullptr)
                return;
            match_cube_equation(
                context.root.children[0],
                context.root.children[1],
                state.symbols.front(),
                state.precomputed_root_values
            ) ||
                match_cube_equation(
                    context.root.children[1],
                    context.root.children[0],
                    state.symbols.front(),
                    state.precomputed_root_values
                );
        }

        std::optional<SolverOutput> solve_fold_equation_shortcut(
            const EquationContext & context,
            EquationState & state
        ) {
            const Node * target = finite_product_target(
                context.root,
                state.fold,
                state.symbols.front()
            );
            if (target != nullptr) {
                return solve_finite_product_equation(
                    context,
                    *target,
                    state.symbols.front()
                );
            }
            if (!context.bindings.contains(state.symbols.front()) &&
                is_sine_equation(context.root, state.symbols.front())) {
                return solve_sine_equation(context, state.symbols.front());
            }
            return std::nullopt;
        }

        SolverOutput solve_equation_expression(
            const EquationContext & context,
            std::vector<std::string> symbols
        ) {
            EquationState state;
            state.symbols = std::move(symbols);
            state.fold = find_fold_node(context.root);
            if (state.fold == nullptr) {
                if (auto outcome = prepare_non_fold_equation(context, state)) {
                    return std::move(*outcome);
                }
            }
            if (state.symbols.size() != 1) {
                return failure(
                    TEXSOLVE_STATUS_INVALID_ARGUMENT,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "one-variable solve requires exactly one unknown"
                );
            }
            state.variable = SymEngine::symbol(state.symbols.front());
            try_precompute_cube_roots(context, state);
            if (auto outcome = solve_fold_equation_shortcut(context, state)) {
                return std::move(*outcome);
            }
            return solve_symbolic_equation(context, state);
        }

        SolverOutput unsupported_equation_request() {
            return failure(
                TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                "solve requires an equation or inequality"
            );
        }

        SolverOutput solve_equation(const SolveRequest & request) {
            const auto deadline =
                std::chrono::steady_clock::now() +
                std::chrono::milliseconds(request.deadline_ms);
            if (request.root.kind == NodeKind::Relation &&
                request.root.text == "cases") {
                return solve_equation_cases(
                    request.root,
                    request.precision_digits
                );
            }
            if (request.root.kind != NodeKind::Relation ||
                request.root.children.size() != 2) {
                return unsupported_equation_request();
            }
            if (request.root.text != "=") {
                if (is_inequality_relation(request.root.text)) {
                    return solve_inequality(
                        request.root,
                        request.precision_digits
                    );
                }
                return unsupported_equation_request();
            }
            std::vector<std::string> symbols;
            collect_symbols(request.root, symbols);
            const EquationContext context{
                request.root,
                request.bindings,
                request.max_iterations,
                request.precision_digits,
                deadline
            };
            return handle_analytic_errors([&] {
                return solve_equation_expression(context, std::move(symbols));
            });
        }

        struct ObjectiveData {
                RCP<const Basic> expression;
                std::vector<RCP<const SymEngine::Symbol>> symbols;
                long evaluations = 0;
                nlopt_opt optimizer = nullptr;
                bool failed = false;
                bool is_equality = false;
        };

        double objective_callback(
            unsigned n,
            const double * values,
            double *,
            void * raw
        ) noexcept {
            auto & data = *static_cast<ObjectiveData *>(raw);
            try {
                ++data.evaluations;
                SymEngine::map_basic_basic substitutions;
                for (unsigned index = 0; index < n; ++index) {
                    substitutions[data.symbols[index]] =
                        SymEngine::real_double(values[index]);
                }
                return SymEngine::eval_double(
                    *data.expression->subs(substitutions)
                );
            } catch (...) {
                data.failed = true;
                if (data.optimizer != nullptr)
                    nlopt_force_stop(data.optimizer);
                return HUGE_VAL;
            }
        }

        struct OptimizationRequest {
                const Node & root;
                const std::map<std::string, Node> & bindings;
                const std::map<std::string, Node> & lower_bounds;
                const std::map<std::string, Node> & upper_bounds;
                uint32_t max_iterations;
                uint32_t deadline_ms;
                uint32_t precision;
        };

        struct OptimizationState {
                ObjectiveData data;
                std::vector<double> values;
                std::vector<double> lower;
                std::vector<double> upper;
                std::vector<ObjectiveData> constraints;
                double xtol = 0.0;
                double optimum_value = 0.0;
        };

        std::optional<SolverOutput> configure_optimization_bounds(
            const OptimizationRequest & request,
            OptimizationState & state
        ) {
            const std::size_t variable_count = state.values.size();
            state.lower.assign(variable_count, -HUGE_VAL);
            state.upper.assign(variable_count, HUGE_VAL);
            for (std::size_t index = 0; index < variable_count; ++index) {
                const auto & name = request.root.children[index].text;
                if (const auto found = request.lower_bounds.find(name);
                    found != request.lower_bounds.end()) {
                    state.lower[index] = scalar_value(found->second);
                }
                if (const auto found = request.upper_bounds.find(name);
                    found != request.upper_bounds.end()) {
                    state.upper[index] = scalar_value(found->second);
                }
                if (state.lower[index] > state.upper[index]) {
                    nlopt_destroy(state.data.optimizer);
                    return failure(
                        TEXSOLVE_STATUS_SEMANTIC_ERROR,
                        TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR,
                        "optimization lower bound exceeds upper bound"
                    );
                }
                state.values[index] = std::clamp(
                    state.values[index],
                    state.lower[index],
                    state.upper[index]
                );
            }
            nlopt_set_lower_bounds(state.data.optimizer, state.lower.data());
            nlopt_set_upper_bounds(state.data.optimizer, state.upper.data());
            return std::nullopt;
        }

        void configure_optimization_objective(
            const OptimizationRequest & request,
            OptimizationState & state
        ) {
            if (request.root.text == "max") {
                nlopt_set_max_objective(
                    state.data.optimizer,
                    objective_callback,
                    &state.data
                );
            } else {
                nlopt_set_min_objective(
                    state.data.optimizer,
                    objective_callback,
                    &state.data
                );
            }
        }

        std::optional<SolverOutput> initialize_optimization(
            const OptimizationRequest & request,
            std::size_t variable_count,
            OptimizationState & state
        ) {
            state.values.resize(variable_count);
            for (std::size_t index = 0; index < variable_count; ++index) {
                const auto & name = request.root.children[index].text;
                const auto binding = request.bindings.find(name);
                if (binding == request.bindings.end()) {
                    return failure(
                        TEXSOLVE_STATUS_INVALID_ARGUMENT,
                        TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                        "optimization requires an initial value for every "
                        "variable"
                    );
                }
                state.data.symbols.push_back(SymEngine::symbol(name));
                state.values[index] = scalar_value(binding->second);
            }
            state.data.expression = SymEngine::parse(
                to_backend_syntax(request.root.children[variable_count])
            );
            nlopt_opt optimizer = nlopt_create(
                NLOPT_LN_COBYLA,
                static_cast<unsigned>(variable_count)
            );
            if (optimizer == nullptr) {
                return failure(
                    TEXSOLVE_STATUS_INTERNAL_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                    "failed to create NLopt optimizer"
                );
            }
            state.data.optimizer = optimizer;
            configure_optimization_objective(request, state);
            return configure_optimization_bounds(request, state);
        }

        ObjectiveData make_optimization_constraint(
            const Node & constraint,
            const OptimizationState & state
        ) {
            ObjectiveData constraint_data;
            constraint_data.symbols = state.data.symbols;
            constraint_data.optimizer = state.data.optimizer;
            auto left =
                SymEngine::parse(to_backend_syntax(constraint.children[0]));
            auto right =
                SymEngine::parse(to_backend_syntax(constraint.children[1]));
            constraint_data.expression =
                constraint.text == "\\ge" || constraint.text == ">"
                    ? SymEngine::sub(right, left)
                    : SymEngine::sub(left, right);
            return constraint_data;
        }

        void configure_optimization_constraints(
            const OptimizationRequest & request,
            std::size_t variable_count,
            OptimizationState & state
        ) {
            state.constraints.reserve(
                request.root.children.size() - variable_count - 1
            );
            for (std::size_t index = variable_count + 1;
                 index < request.root.children.size();
                 ++index) {
                const Node & constraint = request.root.children[index];
                state.constraints.push_back(
                    make_optimization_constraint(constraint, state)
                );
                if (constraint.text == "=") {
                    state.constraints.back().is_equality = true;
                    nlopt_add_equality_constraint(
                        state.data.optimizer,
                        objective_callback,
                        &state.constraints.back(),
                        kOptimizationConstraintTolerance
                    );
                } else {
                    nlopt_add_inequality_constraint(
                        state.data.optimizer,
                        objective_callback,
                        &state.constraints.back(),
                        kOptimizationConstraintTolerance
                    );
                }
            }
        }

        std::optional<SolverOutput> optimization_status_failure(
            nlopt_result status
        ) {
            if (status == NLOPT_MAXTIME_REACHED) {
                return failure(
                    TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                    TEXSOLVE_DIAGNOSTIC_DEADLINE,
                    "NLopt deadline exceeded"
                );
            }
            if (status == NLOPT_MAXEVAL_REACHED) {
                return failure(
                    TEXSOLVE_STATUS_RESOURCE_LIMIT,
                    TEXSOLVE_DIAGNOSTIC_ITERATION_LIMIT,
                    "NLopt iteration limit exceeded"
                );
            }
            if (status < 0) {
                return failure(
                    TEXSOLVE_STATUS_NOT_CONVERGED,
                    TEXSOLVE_DIAGNOSTIC_NOT_CONVERGED,
                    "NLopt did not converge"
                );
            }
            return std::nullopt;
        }

        void configure_optimization_solver(
            const OptimizationRequest & request,
            OptimizationState & state
        ) {
            nlopt_opt optimizer = state.data.optimizer;
            nlopt_set_maxeval(
                optimizer,
                static_cast<int>(std::min<uint32_t>(
                    request.max_iterations,
                    kMaxSolverIterations
                ))
            );
            nlopt_set_maxtime(
                optimizer,
                static_cast<double>(request.deadline_ms) /
                    kMillisecondsPerSecond
            );
            // Double-precision optimizers cannot resolve more than ~12
            // significant digits; keep the relative tolerance inside that range
            // instead of a fixed 1e-10 that ignored the requested precision.
            state.xtol = std::max(
                kMinOptimizerParameterTolerance,
                std::pow(
                    kDecimalBase,
                    -static_cast<double>(std::min<uint32_t>(
                        request.precision,
                        kMaxOptimizerPrecisionDigits
                    ))
                )
            );
            nlopt_set_xtol_rel(optimizer, state.xtol);
        }

        std::optional<SolverOutput> run_optimization_solver(
            const OptimizationRequest & request,
            OptimizationState & state
        ) {
            configure_optimization_solver(request, state);
            const nlopt_result status = nlopt_optimize(
                state.data.optimizer,
                state.values.data(),
                &state.optimum_value
            );
            const bool callback_failed =
                state.data.failed ||
                std::any_of(
                    state.constraints.begin(),
                    state.constraints.end(),
                    [](const auto & item) { return item.failed; }
                );
            nlopt_destroy(state.data.optimizer);
            state.data.optimizer = nullptr;
            if (callback_failed) {
                return failure(
                    TEXSOLVE_STATUS_NOT_CONVERGED,
                    TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE,
                    "NLopt callback evaluation failed"
                );
            }
            return optimization_status_failure(status);
        }

        std::optional<SolverOutput> verify_optimization_bounds(
            const OptimizationState & state,
            double tolerance
        ) {
            for (std::size_t index = 0; index < state.values.size(); ++index) {
                if (!std::isfinite(state.values[index]) ||
                    state.values[index] < state.lower[index] - tolerance ||
                    state.values[index] > state.upper[index] + tolerance) {
                    return failure(
                        TEXSOLVE_STATUS_NOT_CONVERGED,
                        TEXSOLVE_DIAGNOSTIC_NOT_CONVERGED,
                        "optimization solution violates variable bounds"
                    );
                }
            }
            return std::nullopt;
        }

        std::optional<SolverOutput> verify_optimization_constraints(
            const OptimizationState & state,
            double tolerance
        ) {
            for (const auto & constraint : state.constraints) {
                SymEngine::map_basic_basic substitutions;
                for (std::size_t index = 0; index < state.data.symbols.size();
                     ++index) {
                    substitutions[state.data.symbols[index]] =
                        SymEngine::real_double(state.values[index]);
                }
                double residual = 0.0;
                try {
                    residual = SymEngine::eval_double(
                        *constraint.expression->subs(substitutions)
                    );
                } catch (...) {
                    return failure(
                        TEXSOLVE_STATUS_NOT_CONVERGED,
                        TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE,
                        "optimization constraint verification failed"
                    );
                }
                const bool satisfied = constraint.is_equality
                                           ? std::abs(residual) <= tolerance
                                           : residual <= tolerance;
                if (!std::isfinite(residual) || !satisfied) {
                    return failure(
                        TEXSOLVE_STATUS_NOT_CONVERGED,
                        TEXSOLVE_DIAGNOSTIC_NOT_CONVERGED,
                        "optimization constraints are not satisfied; the "
                        "problem may be infeasible"
                    );
                }
            }
            return std::nullopt;
        }

        std::optional<SolverOutput> verify_optimization_solution(
            const OptimizationState & state
        ) {
            // COBYLA can report success for infeasible constraints, so verify
            // the returned point against the bounds and constraint residuals
            // explicitly.
            const double feasibility_tolerance = std::max(
                kMinFeasibilityTolerance,
                state.xtol * kFeasibilityToleranceFactor
            );
            if (auto outcome =
                    verify_optimization_bounds(state, feasibility_tolerance)) {
                return outcome;
            }
            return verify_optimization_constraints(
                state,
                feasibility_tolerance
            );
        }

        SolverOutput build_optimization_output(
            const OptimizationRequest & request,
            const OptimizationState & state
        ) {
            SolverOutput output;
            output.root.kind = TEXSOLVE_RESULT_OPTIMUM;
            output.root.backend = "nlopt";
            output.root.children.push_back(build_variable_mapping(
                request.root,
                state.values,
                request.precision
            ));
            output.root.children.push_back(
                scalar("objective", state.optimum_value, request.precision)
            );
            append_converged_metadata(
                output.root,
                state.data.evaluations,
                request.precision
            );
            return output;
        }

        SolverOutput solve_optimization(const OptimizationRequest & request) {
            if (request.root.kind != NodeKind::Optimization ||
                request.root.children.size() < 2) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "optimization problem is incomplete"
                );
            }
            const auto objective_position =
                find_objective_position(request.root);
            const std::size_t variable_count = static_cast<std::size_t>(
                objective_position - request.root.children.begin()
            );
            if (variable_count == 0 ||
                objective_position == request.root.children.end()) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "optimization objective is missing"
                );
            }
            OptimizationState state;
            if (auto outcome =
                    initialize_optimization(request, variable_count, state)) {
                return *outcome;
            }
            configure_optimization_constraints(request, variable_count, state);
            if (auto outcome = run_optimization_solver(request, state)) {
                return *outcome;
            }
            if (auto outcome = verify_optimization_solution(state)) {
                return *outcome;
            }
            return build_optimization_output(request, state);
        }

        struct CeresResidualData final : ceres::FirstOrderFunction {
                std::vector<RCP<const Basic>> residuals;
                std::vector<RCP<const SymEngine::Symbol>> symbols;

                double cost_at(const double * parameters) const {
                    SymEngine::map_basic_basic substitutions;
                    for (std::size_t index = 0; index < symbols.size();
                         ++index) {
                        substitutions[symbols[index]] =
                            SymEngine::real_double(parameters[index]);
                    }
                    double cost = 0.0;
                    for (std::size_t index = 0; index < residuals.size();
                         ++index) {
                        const double value = SymEngine::eval_double(
                            *residuals[index]->subs(substitutions)
                        );
                        cost += value * value;
                    }
                    return cost;
                }

                bool Evaluate(
                    const double * parameters,
                    double * cost,
                    double * gradient
                ) const override {
                    *cost = cost_at(parameters);
                    if (gradient == nullptr)
                        return true;
                    std::vector<double> perturbed(
                        parameters,
                        parameters + symbols.size()
                    );
                    for (std::size_t index = 0; index < symbols.size();
                         ++index) {
                        const double step = kCeresStepTolerance *
                                            std::max(
                                                kCeresStepScaleFloor,
                                                std::abs(parameters[index])
                                            );
                        perturbed[index] = parameters[index] + step;
                        const double upper = cost_at(perturbed.data());
                        perturbed[index] = parameters[index] - step;
                        const double lower = cost_at(perturbed.data());
                        perturbed[index] = parameters[index];
                        gradient[index] = (upper - lower) /
                                          (kCentralDifferenceDivisor * step);
                    }
                    return true;
                }

                int NumParameters() const override {
                    return static_cast<int>(symbols.size());
                }
        };

        struct LeastSquaresRequest {
                const Node & root;
                const std::map<std::string, Node> & bindings;
                const std::vector<Node> & residuals;
                uint32_t max_iterations;
                uint32_t deadline_ms;
                uint32_t precision;
        };

        struct LeastSquaresState {
                CeresResidualData * data = nullptr;
                std::vector<double> values;
                std::size_t variable_count = 0;
        };

        std::optional<SolverOutput> initialize_least_squares(
            const LeastSquaresRequest & request,
            LeastSquaresState & state
        ) {
            state.values.resize(state.variable_count);
            auto * data = new CeresResidualData;
            for (std::size_t index = 0; index < state.variable_count; ++index) {
                const auto & name = request.root.children[index].text;
                const auto initial = request.bindings.find(name);
                if (initial == request.bindings.end()) {
                    delete data;
                    return failure(
                        TEXSOLVE_STATUS_INVALID_ARGUMENT,
                        TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                        "least squares requires an initial value for every "
                        "variable"
                    );
                }
                data->symbols.push_back(SymEngine::symbol(name));
                state.values[index] = scalar_value(initial->second);
            }
            state.data = data;
            return std::nullopt;
        }

        std::optional<SolverOutput> solve_ceres_problem(
            const LeastSquaresRequest & request,
            ceres::GradientProblem & problem,
            std::vector<double> & values,
            ceres::GradientProblemSolver::Summary & summary
        ) {
            ceres::GradientProblemSolver::Options options;
            options.max_num_iterations = static_cast<int>(
                std::min<uint32_t>(request.max_iterations, kMaxSolverIterations)
            );
            options.max_solver_time_in_seconds =
                static_cast<double>(request.deadline_ms) /
                kMillisecondsPerSecond;
            const double tolerance = std::max(
                kMinLeastSquaresTolerance,
                std::pow(
                    kDecimalBase,
                    -static_cast<double>(std::min<uint32_t>(
                        request.precision,
                        kMaxLeastSquaresPrecisionDigits
                    ))
                )
            );
            options.function_tolerance = tolerance;
            options.gradient_tolerance = tolerance;
            options.parameter_tolerance = tolerance;
            options.logging_type = ceres::SILENT;
            ceres::Solve(options, problem, values.data(), &summary);
            if (!summary.IsSolutionUsable() ||
                summary.termination_type != ceres::CONVERGENCE) {
                return failure(
                    TEXSOLVE_STATUS_NOT_CONVERGED,
                    TEXSOLVE_DIAGNOSTIC_NOT_CONVERGED,
                    "Ceres least-squares solve did not converge"
                );
            }
            return std::nullopt;
        }

        SolverOutput build_least_squares_output(
            const Node & root,
            const std::vector<double> & values,
            const ceres::GradientProblemSolver::Summary & summary,
            uint32_t precision
        ) {
            SolverOutput output;
            output.root.kind = TEXSOLVE_RESULT_OPTIMUM;
            output.root.backend = "ceres";
            output.root.children.push_back(
                build_variable_mapping(root, values, precision)
            );
            output.root.children.push_back(
                scalar("objective", summary.final_cost, precision)
            );
            append_converged_metadata(
                output.root,
                static_cast<long>(summary.iterations.size()),
                precision
            );
            return output;
        }

        void append_ceres_residuals(
            const std::vector<Node> & residuals,
            CeresResidualData & data
        ) {
            for (const auto & residual : residuals) {
                data.residuals.push_back(
                    SymEngine::parse(to_backend_syntax(residual))
                );
            }
        }

        SolverOutput solve_least_squares(const LeastSquaresRequest & request) {
            const auto objective_position =
                find_objective_position(request.root);
            const std::size_t variable_count = static_cast<std::size_t>(
                objective_position - request.root.children.begin()
            );
            if (variable_count == 0 || request.residuals.empty()) {
                return failure(
                    TEXSOLVE_STATUS_INVALID_ARGUMENT,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "least squares requires variables and residuals"
                );
            }
            LeastSquaresState state;
            state.variable_count = variable_count;
            if (auto outcome = initialize_least_squares(request, state)) {
                return *outcome;
            }
            auto * data = state.data;
            append_ceres_residuals(request.residuals, *data);
            ceres::GradientProblem problem(data);
            ceres::GradientProblemSolver::Summary summary;
            if (auto outcome = solve_ceres_problem(
                    request,
                    problem,
                    state.values,
                    summary
                )) {
                return *outcome;
            }
            return build_least_squares_output(
                request.root,
                state.values,
                summary,
                request.precision
            );
        }

        struct OdeData {
                std::vector<RCP<const Basic>> expressions;
                std::vector<RCP<const SymEngine::Symbol>> states;
                RCP<const SymEngine::Symbol> time;
                bool failed = false;
        };

        int ode_rhs(
            sunrealtype t,
            N_Vector y,
            N_Vector derivative,
            void * raw
        ) noexcept {
            auto & data = *static_cast<OdeData *>(raw);
            try {
                SymEngine::map_basic_basic substitutions{
                    {data.time, SymEngine::real_double(t)}
                };
                for (std::size_t index = 0; index < data.states.size();
                     ++index) {
                    substitutions[data.states[index]] =
                        SymEngine::real_double(NV_Ith_S(y, index));
                }
                for (std::size_t index = 0; index < data.expressions.size();
                     ++index) {
                    NV_Ith_S(derivative, index) = SymEngine::eval_double(
                        *data.expressions[index]->subs(substitutions)
                    );
                }
                return 0;
            } catch (...) {
                data.failed = true;
                return -1;
            }
        }

        struct OdeRequest {
                const Node & root;
                uint32_t max_iterations;
                uint32_t deadline_ms;
                uint32_t precision;
        };

        struct OdeProblem {
                std::vector<std::string> state_names;
                std::vector<RCP<const Basic>> expressions;
                std::vector<const Node *> right_hand_sides;
                std::map<std::string, double> initial_values;
                std::optional<double> initial_time;
                std::string time;
        };

        std::optional<SolverOutput> parse_ode_initial_value_clause(
            const Node & clause,
            const Node & left,
            OdeProblem & problem
        ) {
            std::string name = left.text;
            const auto primes = static_cast<unsigned>(
                std::count(name.begin(), name.end(), '\'')
            );
            name.erase(std::remove(name.begin(), name.end(), '\''), name.end());
            if (primes != 0)
                name += "_d" + std::to_string(primes);
            const double at = scalar_value(left.children.front());
            if (problem.initial_time &&
                std::abs(*problem.initial_time - at) > kOdeTimeTolerance) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "ODE initial values must use one initial time"
                );
            }
            problem.initial_time = at;
            problem.initial_values[name] = scalar_value(clause.children[1]);
            return std::nullopt;
        }

        void append_ode_derivative_states(
            const Node & clause,
            const std::string & state,
            unsigned order,
            OdeProblem & problem
        ) {
            for (unsigned derivative = 0; derivative < order; ++derivative) {
                const std::string name =
                    derivative == 0 ? state
                                    : state + "_d" + std::to_string(derivative);
                problem.state_names.push_back(name);
                problem.expressions.push_back(
                    derivative + 1 < order
                        ? RCP<const Basic>(SymEngine::symbol(
                              state + "_d" + std::to_string(derivative + 1)
                          ))
                        : SymEngine::parse(
                              to_backend_syntax(clause.children[1])
                          )
                );
            }
        }

        std::optional<SolverOutput> parse_ode_derivative_time(
            const std::string & denominator,
            OdeProblem & problem
        ) {
            const auto time_position =
                denominator.find_first_not_of("d^0123456789");
            if (time_position == std::string::npos) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "ODE independent variable is missing"
                );
            }
            const std::string current_time(1, denominator[time_position]);
            if (!problem.time.empty() && problem.time != current_time) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "ODE system must use one independent variable"
                );
            }
            problem.time = current_time;
            return std::nullopt;
        }

        std::optional<SolverOutput> parse_ode_derivative_clause(
            const Node & clause,
            const Node & left,
            OdeProblem & problem
        ) {
            const auto separator = left.text.find('|');
            if (separator == std::string::npos) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "ODE derivative state is missing"
                );
            }
            const auto numerator = left.text.substr(0, separator);
            const auto denominator = left.text.substr(separator + 1);
            unsigned order = 1;
            std::size_t state_begin = 1;
            if (numerator.starts_with("d^")) {
                const auto position =
                    numerator.find_first_not_of("0123456789", 2);
                order = static_cast<unsigned>(
                    std::stoul(numerator.substr(2, position - 2))
                );
                state_begin = position;
            }
            const std::string state = numerator.substr(state_begin);
            if (auto outcome =
                    parse_ode_derivative_time(denominator, problem)) {
                return outcome;
            }
            append_ode_derivative_states(clause, state, order, problem);
            problem.right_hand_sides.push_back(&clause.children[1]);
            return std::nullopt;
        }

        std::optional<SolverOutput> parse_ode_clauses(
            const Node & root,
            OdeProblem & problem
        ) {
            for (std::size_t index = 0; index + 2 < root.children.size();
                 ++index) {
                const Node & clause = root.children[index];
                if (clause.kind != NodeKind::Relation ||
                    clause.children.size() != 2) {
                    return failure(
                        TEXSOLVE_STATUS_UNSUPPORTED,
                        TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                        "DAE and BVP are unsupported"
                    );
                }
                const Node & left = clause.children.front();
                if (left.kind == NodeKind::Call && left.children.size() == 1) {
                    if (auto outcome = parse_ode_initial_value_clause(
                            clause,
                            left,
                            problem
                        )) {
                        return outcome;
                    }
                    continue;
                }
                if (left.kind != NodeKind::Derivative) {
                    return failure(
                        TEXSOLVE_STATUS_UNSUPPORTED,
                        TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                        "DAE and BVP are unsupported"
                    );
                }
                if (auto outcome =
                        parse_ode_derivative_clause(clause, left, problem)) {
                    return outcome;
                }
            }
            return std::nullopt;
        }

        bool contains_unsupported_ode_state(
            const Node & node,
            const OdeProblem & problem
        ) {
            if (node.kind == NodeKind::Symbol) {
                if (node.text == problem.time || node.text == "\\pi" ||
                    node.text == "e" || node.text == "i") {
                    return false;
                }
                return std::find(
                           problem.state_names.begin(),
                           problem.state_names.end(),
                           node.text
                       ) == problem.state_names.end();
            }
            return std::any_of(
                node.children.begin(),
                node.children.end(),
                [&](const Node & child) {
                    return contains_unsupported_ode_state(child, problem);
                }
            );
        }

        std::optional<SolverOutput> validate_ode_problem(
            const OdeProblem & problem
        ) {
            if (problem.state_names.empty() || !problem.initial_time ||
                problem.initial_values.size() != problem.state_names.size()) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "ODE requires a complete initial value for every "
                    "normalized state"
                );
            }
            // An algebraic constraint (a right-hand side referencing a
            // non-state variable) is a DAE rather than an ODE initial value
            // problem.
            for (const Node * right_hand_side : problem.right_hand_sides) {
                if (contains_unsupported_ode_state(*right_hand_side, problem)) {
                    return failure(
                        TEXSOLVE_STATUS_UNSUPPORTED,
                        TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                        "DAE and BVP are unsupported"
                    );
                }
            }
            return std::nullopt;
        }

        std::optional<SolverOutput> parse_ode_interval(
            const Node & root,
            const OdeProblem & problem,
            double & t0,
            double & t1
        ) {
            t0 = scalar_value(root.children[root.children.size() - 2]);
            t1 = scalar_value(root.children.back());
            if (!(t1 > t0) ||
                std::abs(t0 - *problem.initial_time) > kOdeTimeTolerance) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "ODE interval must increase"
                );
            }
            return std::nullopt;
        }

        struct OdeResources {
                SUNContext context = nullptr;
                N_Vector vector = nullptr;
                void * memory = nullptr;
                SUNNonlinearSolver nonlinear_solver = nullptr;
        };

        struct OdeIntegration {
                const OdeRequest & request;
                OdeProblem & problem;
                OdeResources resources;
                OdeData data;
                double t0 = 0.0;
                double t1 = 0.0;
                int flag = 0;
                long steps = 0;
                bool deadline_hit = false;
                SolverOutput output;
        };

        void release_ode_resources_on_allocation_failure(
            OdeResources & resources
        ) {
            if (resources.vector != nullptr)
                N_VDestroy(resources.vector);
            if (resources.memory != nullptr)
                CVodeFree(&resources.memory);
            if (resources.nonlinear_solver != nullptr) {
                SUNNonlinSolFree(resources.nonlinear_solver);
            }
            SUNContext_Free(&resources.context);
        }

        void release_ode_resources(OdeResources & resources) {
            CVodeFree(&resources.memory);
            SUNNonlinSolFree(resources.nonlinear_solver);
            N_VDestroy(resources.vector);
            SUNContext_Free(&resources.context);
        }

        std::optional<SolverOutput> create_ode_resources(
            OdeIntegration & integration
        ) {
            OdeResources & resources = integration.resources;
            if (SUNContext_Create(SUN_COMM_NULL, &resources.context) !=
                SUN_SUCCESS) {
                return failure(
                    TEXSOLVE_STATUS_INTERNAL_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                    "SUNDIALS context creation failed"
                );
            }
            resources.vector = N_VNew_Serial(
                static_cast<sunindextype>(
                    integration.problem.state_names.size()
                ),
                resources.context
            );
            resources.memory = CVodeCreate(CV_ADAMS, resources.context);
            resources.nonlinear_solver = resources.vector == nullptr
                                             ? nullptr
                                             : SUNNonlinSol_FixedPoint(
                                                   resources.vector,
                                                   kFixedPointIterations,
                                                   resources.context
                                               );
            if (resources.vector == nullptr || resources.memory == nullptr ||
                resources.nonlinear_solver == nullptr) {
                release_ode_resources_on_allocation_failure(resources);
                return failure(
                    TEXSOLVE_STATUS_INTERNAL_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                    "SUNDIALS allocation failed"
                );
            }
            return std::nullopt;
        }

        // Derive SUNDIALS tolerances from the requested precision, clamped to
        // the double-precision limit; the previous fixed 1e-9 dominated
        // high-precision requests.
        std::pair<double, double> ode_tolerances(uint32_t precision) {
            const uint32_t tolerance_digits =
                std::min<uint32_t>(precision, kMaxOdePrecisionDigits);
            const double relative =
                std::pow(kDecimalBase, -static_cast<double>(tolerance_digits));
            const double absolute = std::max(
                kMinOdeAbsoluteTolerance,
                relative * kOdeAbsoluteToleranceScale
            );
            return {relative, absolute};
        }

        void initialize_cvode_data_and_state(OdeIntegration & integration) {
            OdeData & data = integration.data;
            data.expressions = std::move(integration.problem.expressions);
            data.time = SymEngine::symbol(integration.problem.time);
            OdeResources & resources = integration.resources;
            for (std::size_t index = 0;
                 index < integration.problem.state_names.size();
                 ++index) {
                data.states.push_back(
                    SymEngine::symbol(integration.problem.state_names[index])
                );
                NV_Ith_S(resources.vector, index) =
                    integration.problem
                        .initial_values[integration.problem.state_names[index]];
            }
        }

        void initialize_ode_integration(OdeIntegration & integration) {
            initialize_cvode_data_and_state(integration);
            OdeData & data = integration.data;
            OdeResources & resources = integration.resources;
            int flag = CVodeInit(
                resources.memory,
                ode_rhs,
                integration.t0,
                resources.vector
            );
            const auto [relative_tolerance, absolute_tolerance] =
                ode_tolerances(integration.request.precision);
            flag = flag < 0 ? flag
                            : CVodeSStolerances(
                                  resources.memory,
                                  relative_tolerance,
                                  absolute_tolerance
                              );
            flag = flag < 0 ? flag : CVodeSetUserData(resources.memory, &data);
            flag = flag < 0 ? flag
                            : CVodeSetNonlinearSolver(
                                  resources.memory,
                                  resources.nonlinear_solver
                              );
            flag =
                flag < 0
                    ? flag
                    : CVodeSetMaxNumSteps(
                          resources.memory,
                          static_cast<long>(integration.request.max_iterations)
                      );
            integration.flag = flag;
        }

        SolverNode make_ode_sample(
            const OdeProblem & problem,
            N_Vector vector,
            double time,
            uint32_t precision
        ) {
            SolverNode sample;
            sample.kind = TEXSOLVE_RESULT_SAMPLE;
            sample.children.push_back(scalar("t", time, precision));
            for (std::size_t index = 0; index < problem.state_names.size();
                 ++index) {
                sample.children.push_back(scalar(
                    problem.state_names[index],
                    NV_Ith_S(vector, index),
                    precision
                ));
            }
            return sample;
        }

        bool ode_integration_deadline_hit(
            const OdeIntegration & integration,
            std::chrono::steady_clock::time_point started
        ) {
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::steady_clock::now() - started
                   )
                       .count() >= integration.request.deadline_ms;
        }

        double ode_sample_target(
            const OdeIntegration & integration,
            int index
        ) {
            return integration.t0 + (integration.t1 - integration.t0) *
                                        static_cast<double>(index) /
                                        static_cast<double>(kOdeSampleCount);
        }

        void run_ode_integration(OdeIntegration & integration) {
            SolverOutput & output = integration.output;
            output.root.kind = TEXSOLVE_RESULT_TRAJECTORY;
            output.root.backend = "sundials";
            output.root.children.push_back(make_ode_sample(
                integration.problem,
                integration.resources.vector,
                integration.t0,
                integration.request.precision
            ));
            double reached = integration.t0;
            const auto started = std::chrono::steady_clock::now();
            for (int index = 1;
                 integration.flag >= 0 && index <= kOdeSampleCount;
                 ++index) {
                if (ode_integration_deadline_hit(integration, started)) {
                    integration.deadline_hit = true;
                    integration.flag = -1;
                    break;
                }
                const double target = ode_sample_target(integration, index);
                integration.flag = CVode(
                    integration.resources.memory,
                    target,
                    integration.resources.vector,
                    &reached,
                    CV_NORMAL
                );
                if (integration.flag >= 0) {
                    output.root.children.push_back(make_ode_sample(
                        integration.problem,
                        integration.resources.vector,
                        reached,
                        integration.request.precision
                    ));
                }
            }
        }

        SolverOutput finalize_ode_integration(OdeIntegration & integration) {
            CVodeGetNumSteps(integration.resources.memory, &integration.steps);
            const bool callback_failed = integration.data.failed;
            release_ode_resources(integration.resources);
            if (integration.deadline_hit) {
                return failure(
                    TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                    TEXSOLVE_DIAGNOSTIC_DEADLINE,
                    "SUNDIALS request deadline exceeded"
                );
            }
            if (callback_failed) {
                return failure(
                    TEXSOLVE_STATUS_NOT_CONVERGED,
                    TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE,
                    "SUNDIALS RHS evaluation failed"
                );
            }
            if (integration.flag < 0) {
                return failure(
                    TEXSOLVE_STATUS_NOT_CONVERGED,
                    TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE,
                    "SUNDIALS integration failed"
                );
            }
            integration.output.root.metadata.push_back(
                integer_node("steps", integration.steps)
            );
            integration.output.root.metadata.push_back(
                exact_scalar("termination_reason", "converged")
            );
            append_precision_metadata(
                integration.output.root,
                integration.request.precision
            );
            return std::move(integration.output);
        }

        SolverOutput integrate_ode(
            const OdeRequest & request,
            OdeProblem & problem,
            double t0,
            double t1
        ) {
            OdeIntegration integration{
                request,
                problem,
                OdeResources{},
                OdeData{},
                0.0,
                0.0,
                0,
                0,
                false,
                SolverOutput{}
            };
            integration.t0 = t0;
            integration.t1 = t1;
            if (auto outcome = create_ode_resources(integration)) {
                return *outcome;
            }
            initialize_ode_integration(integration);
            run_ode_integration(integration);
            return finalize_ode_integration(integration);
        }

        SolverOutput solve_ode(const OdeRequest & request) {
            if (request.root.kind != NodeKind::Ode ||
                request.root.children.size() < 4) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "ODE IVP is incomplete"
                );
            }
            OdeProblem problem;
            if (auto outcome = parse_ode_clauses(request.root, problem)) {
                return *outcome;
            }
            if (auto outcome = validate_ode_problem(problem)) {
                return *outcome;
            }
            double t0 = 0.0;
            double t1 = 0.0;
            if (auto outcome =
                    parse_ode_interval(request.root, problem, t0, t1)) {
                return *outcome;
            }
            return integrate_ode(request, problem, t0, t1);
        }

        Node squared_residuals_sum(const std::vector<Node> & residuals) {
            Node sum;
            for (const auto & residual : residuals) {
                Node exponent;
                exponent.kind = NodeKind::Integer;
                exponent.text = "2";
                Node square;
                square.kind = NodeKind::Binary;
                square.text = "^";
                square.children = {residual, std::move(exponent)};
                if (sum.children.empty()) {
                    sum = std::move(square);
                } else {
                    Node addition;
                    addition.kind = NodeKind::Binary;
                    addition.text = "+";
                    addition.children = {std::move(sum), std::move(square)};
                    sum = std::move(addition);
                }
            }
            return sum;
        }

        Node replace_objective_with_squared_residuals(
            const Node & root,
            const std::vector<Node> & residuals
        ) {
            Node nlopt_root = root;
            auto objective = std::find_if(
                nlopt_root.children.begin(),
                nlopt_root.children.end(),
                is_objective_node
            );
            *objective = squared_residuals_sum(residuals);
            return nlopt_root;
        }

        SolverOutput solve_ceres_least_squares(
            const SolveRequest & request,
            bool has_bounds
        ) {
            if (has_bounds) {
                return failure(
                    TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "Ceres least squares does not accept variable bounds"
                );
            }
            const auto objective = find_objective_position(request.root);
            if (objective != request.root.children.end() &&
                objective + 1 != request.root.children.end()) {
                return failure(
                    TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "Ceres least squares does not accept general relation "
                    "constraints"
                );
            }
            const LeastSquaresRequest least_squares_request{
                request.root,
                request.bindings,
                request.residuals,
                request.max_iterations,
                request.deadline_ms,
                request.precision_digits
            };
            return solve_least_squares(least_squares_request);
        }

        OptimizationRequest make_optimization_request(
            const SolveRequest & request,
            const Node & root
        ) {
            return OptimizationRequest{
                root,
                request.bindings,
                request.lower_bounds,
                request.upper_bounds,
                request.max_iterations,
                request.deadline_ms,
                request.precision_digits
            };
        }

        SolverOutput solve_nlopt_least_squares(const SolveRequest & request) {
            const Node nlopt_root = replace_objective_with_squared_residuals(
                request.root,
                request.residuals
            );
            return solve_optimization(
                make_optimization_request(request, nlopt_root)
            );
        }

        bool should_use_ceres_least_squares(
            const SolveRequest & request,
            bool has_bounds
        ) {
            return request.optimization_kind ==
                       TEXSOLVE_OPTIMIZATION_KIND_LEAST_SQUARES &&
                   request.optimization_backend !=
                       TEXSOLVE_OPTIMIZATION_NLOPT &&
                   !(request.optimization_backend ==
                         TEXSOLVE_OPTIMIZATION_AUTO &&
                     has_bounds);
        }

        SolverOutput solve_optimize_operation(const SolveRequest & request) {
            if (request.optimization_backend == TEXSOLVE_OPTIMIZATION_CERES &&
                request.optimization_kind !=
                    TEXSOLVE_OPTIMIZATION_KIND_LEAST_SQUARES) {
                return failure(
                    TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "Ceres requires a least-squares residual request"
                );
            }
            const bool has_bounds =
                !request.lower_bounds.empty() || !request.upper_bounds.empty();
            if (should_use_ceres_least_squares(request, has_bounds)) {
                return solve_ceres_least_squares(request, has_bounds);
            }
            if (request.optimization_kind ==
                TEXSOLVE_OPTIMIZATION_KIND_LEAST_SQUARES) {
                return solve_nlopt_least_squares(request);
            }
            return solve_optimization(
                make_optimization_request(request, request.root)
            );
        }

    } // namespace

    SolverOutput solve_problem(const SolveRequest & request) {
        if (request.operation == TEXSOLVE_OPERATION_LINEAR_ALGEBRA) {
            return request.linear_algebra_backend ==
                           TEXSOLVE_LINEAR_ALGEBRA_ARMADILLO
                       ? solve_linear_armadillo(
                             request.root,
                             request.precision_digits
                         )
                       : solve_linear(
                             request.root,
                             request.deadline_ms,
                             request.precision_digits
                         );
        }
        if (request.operation == TEXSOLVE_OPERATION_SOLVE) {
            return solve_equation(request);
        }
        if (request.operation == TEXSOLVE_OPERATION_OPTIMIZE) {
            return solve_optimize_operation(request);
        }
        if (request.operation == TEXSOLVE_OPERATION_ODE_IVP) {
            const OdeRequest ode_request{
                request.root,
                request.max_iterations,
                request.deadline_ms,
                request.precision_digits
            };
            return solve_ode(ode_request);
        }
        return failure(
            TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
            TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
            "unsupported solver operation"
        );
    }

} // namespace texsolve
