#include "texsolve/solver/common.hpp"
#include "texsolve/evaluator/api.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace texsolve::solver {

    constexpr double kScalarIntegerTolerance = 1e-12;
    constexpr double kComplexImaginaryTolerance = 1e-12;
    constexpr std::size_t kMaxRadicandDigits = 12;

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

    namespace {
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
    } // namespace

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

    namespace {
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
    } // namespace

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

    namespace {
        SolverNode boolean_node(std::string name, bool value) {
            SolverNode result;
            result.kind = TEXSOLVE_RESULT_BOOLEAN;
            result.name = std::move(name);
            result.exact = value ? "true" : "false";
            return result;
        }
    } // namespace

    SolverOutput failure(int status, int code, std::string message) {
        SolverOutput output;
        output.status = status;
        output.diagnostic_code = code;
        output.message = std::move(message);
        return output;
    }

    bool is_deadline_exceeded(std::chrono::steady_clock::time_point deadline) {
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
        node.metadata.push_back(integer_node("precision_digits", precision));
    }

    void append_precision_metadata_if_empty(
        SolverNode & node,
        uint32_t precision
    ) {
        if (node.metadata.empty())
            append_precision_metadata(node, precision);
    }

    SolverOutput make_root_set_output(std::string backend, uint32_t precision) {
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

} // namespace texsolve::solver
