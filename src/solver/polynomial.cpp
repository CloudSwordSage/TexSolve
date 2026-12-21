#include "texsolve/solver/polynomial.hpp"
#include "texsolve/solver/common.hpp"
#include <algorithm>
#include <cmath>
#include <complex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace texsolve::solver {

    constexpr int kMaxPolynomialDegree = 64;
    constexpr double kPolynomialImaginaryTolerance = 1e-10;
    constexpr double kPolynomialSortTolerance = 1e-12;
    constexpr double kPolynomialRootClusterTolerance = 1e-7;

    /** Collect free scalar symbols while respecting finite-fold index
     * scope. */
    void collect_symbols(
        const Node & node,
        std::vector<std::string> & symbols,
        const std::vector<std::string> & bound
    ) {
        if (node.kind == NodeKind::Symbol && node.text != "\\pi" &&
            node.text != "e" && node.text != "i" &&
            std::find(bound.begin(), bound.end(), node.text) == bound.end() &&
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

    namespace {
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
    } // namespace

    // SymEngine's closed-form polynomial solver stops at quartic forms; the
    // companion matrix fallback still returns every root for higher
    // degrees.
    std::optional<std::vector<std::complex<double>>> numeric_polynomial_roots(
        const RCP<const Basic> & expression,
        const RCP<const SymEngine::Symbol> & variable
    ) {
        try {
            const auto polynomial = SymEngine::from_basic<SymEngine::UExprPoly>(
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
            const Eigen::EigenSolver<Eigen::MatrixXd> solver(companion, false);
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
        std::vector<std::pair<std::complex<double>, long>> clusters;
        for (const auto & value : roots) {
            const double scale =
                std::max({1.0, std::abs(value.real()), std::abs(value.imag())});
            const double tolerance = kPolynomialRootClusterTolerance * scale;
            bool merged = false;
            for (auto & [representative, multiplicity] : clusters) {
                if (std::abs(value - representative) <= tolerance) {
                    ++multiplicity;
                    merged = true;
                    break;
                }
            }
            if (!merged)
                clusters.emplace_back(value, 1);
        }
        for (const auto & [value, multiplicity] : clusters) {
            const double imaginary =
                std::abs(value.imag()) < kPolynomialImaginaryTolerance
                    ? 0.0
                    : value.imag();
            output.root.children.push_back(make_root_node(
                complex_scalar("value", value.real(), imaginary, precision),
                multiplicity,
                "local"
            ));
        }
        return output;
    }

} // namespace texsolve::solver
