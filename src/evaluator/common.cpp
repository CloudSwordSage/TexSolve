#include "texsolve/evaluator/common.hpp"
#include <mpfr.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace texsolve::evaluator {

    constexpr std::string_view kOperatorNamePrefix = "operatorname{";
    constexpr std::string_view kPartialPrefix = "\\partial";
    constexpr double kLog2OfTen = 3.3219280948873626;
    constexpr int kMpfrGuardBits = 8;
    constexpr std::size_t kMpfrBufferExtraDigits = 32;
    constexpr double kUnitCircleBound = 1.0;

    /** Convert a finite decimal literal to exact backend arithmetic. */
    std::string exact_real_syntax(std::string_view value) {
        const auto exponent = value.find_first_of("eE");
        const auto mantissa = value.substr(0, exponent);
        const auto point = mantissa.find('.');
        std::string digits(mantissa);
        if (point != std::string_view::npos)
            digits.erase(point, 1);
        const auto first_nonzero = digits.find_first_not_of('0');
        digits = first_nonzero == std::string::npos
                     ? "0"
                     : digits.substr(first_nonzero);
        const std::size_t decimal_places =
            point == std::string_view::npos ? 0 : mantissa.size() - point - 1;
        std::string result =
            decimal_places == 0
                ? digits
                : "(" + digits + "/10^" + std::to_string(decimal_places) + ")";
        if (exponent != std::string_view::npos) {
            result = "(" + result + "*10^(" +
                     std::string(value.substr(exponent + 1)) + "))";
        }
        return result;
    }

    bool is_odd_root_degree(std::string_view degree) {
        return !degree.empty() && ((degree.back() - '0') % 2) == 1;
    }

    /** Return the magnitude of a negative numeric literal such as -8, or
     * null. */
    const Node * negative_numeric_literal(const Node & node) {
        if (node.kind != NodeKind::Unary || node.text != "-" ||
            node.children.size() != 1)
            return nullptr;
        const Node & child = node.children.front();
        return child.kind == NodeKind::Integer || child.kind == NodeKind::Real
                   ? &child
                   : nullptr;
    }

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

    bool is_product_operator(std::string_view op) {
        return op == "*" || op == "implicit" || op == "\\cdot" ||
               op == "\\times";
    }

    /** Return whether two AST subtrees represent the same expression,
     * ignoring source spans. */
    namespace {
        bool same_expression(const Node & left, const Node & right) {
            if (left.kind != right.kind || left.text != right.text ||
                left.children.size() != right.children.size()) {
                return false;
            }
            for (std::size_t index = 0; index < left.children.size(); ++index) {
                if (!same_expression(
                        left.children[index],
                        right.children[index]
                    ))
                    return false;
            }
            return true;
        }
    } // namespace

    /** Find the real symbol squared by a multiplication or power node. */
    const Node * real_symbol_square_base(const Node & node) {
        if (node.kind != NodeKind::Binary || node.children.size() != 2)
            return nullptr;
        const bool product = is_product_operator(node.text);
        const Node * base = nullptr;
        if (product && same_expression(node.children[0], node.children[1]))
            base = &node.children[0];
        if (node.text == "^" && node.children[1].kind == NodeKind::Integer &&
            node.children[1].text == "2")
            base = &node.children[0];
        return base != nullptr && base->kind == NodeKind::Symbol &&
                       base->text != "i"
                   ? base
                   : nullptr;
    }

    std::string symbol_name(std::string value) {
        if (value == "\\pi")
            return "pi";
        if (value == "\\infty")
            return "oo";
        if (value == "e")
            return "E";
        if (value == "i")
            return "I";
        if (!value.empty() && value.front() == '\\')
            value.erase(value.begin());
        if (value.starts_with(kOperatorNamePrefix)) {
            value = value.substr(
                kOperatorNamePrefix.size(),
                value.size() - kOperatorNamePrefix.size() - 1
            );
        }
        return value;
    }

    namespace {
        std::string normalize_derivative_variable(std::string text) {
            if (text.starts_with(kPartialPrefix))
                text.erase(0, kPartialPrefix.size());
            else if (!text.empty() && text.front() == 'd')
                text.erase(0, 1);
            text.erase(
                std::remove_if(
                    text.begin(),
                    text.end(),
                    [](char ch) {
                        return ch == ' ' || ch == '^' ||
                               std::isdigit(static_cast<unsigned char>(ch));
                    }
                ),
                text.end()
            );
            return symbol_name(text);
        }
    } // namespace

    std::vector<std::string> variables_from_derivative(std::string_view text) {
        std::vector<std::string> variables;
        for (std::size_t begin = 0; begin <= text.size();) {
            const auto end = text.find(',', begin);
            variables.push_back(normalize_derivative_variable(
                std::string(text.substr(
                    begin,
                    end == std::string_view::npos ? text.size() - begin
                                                  : end - begin
                ))
            ));
            if (end == std::string_view::npos)
                break;
            begin = end + 1;
        }
        return variables;
    }

    const Node * odd_root_power_base(
        const Node & radicand,
        std::string_view degree
    ) {
        if (degree.empty() || (degree.back() - '0') % 2 == 0 ||
            radicand.kind != NodeKind::Binary || radicand.text != "^" ||
            radicand.children.size() != 2 ||
            radicand.children[1].kind != NodeKind::Integer ||
            radicand.children[1].text != degree) {
            return nullptr;
        }
        const Node & base = radicand.children[0];
        return base.kind == NodeKind::Symbol && base.text != "i" ? &base
                                                                 : nullptr;
    }

    namespace {
        bool is_provably_real(const Node & node) {
            if (node.kind == NodeKind::Integer || node.kind == NodeKind::Real)
                return true;
            if (node.kind == NodeKind::Symbol)
                return node.text == "\\pi" || node.text == "e";
            if (node.kind == NodeKind::Unary && node.children.size() == 1) {
                return is_provably_real(node.children.front());
            }
            if (node.kind == NodeKind::Binary && node.children.size() == 2) {
                if (node.text == "^") {
                    return is_provably_real(node.children[0]) &&
                           node.children[1].kind == NodeKind::Integer;
                }
                return is_provably_real(node.children[0]) &&
                       is_provably_real(node.children[1]);
            }
            return false;
        }
    } // namespace

    bool real_symbol(
        const Node & symbol,
        const std::map<std::string, Node> * bindings
    ) {
        if (bindings == nullptr)
            return false;
        const auto binding = bindings->find(symbol.text);
        return binding == bindings->end() || is_provably_real(binding->second);
    }

    namespace {
        int classify_symengine(const Basic & expression) {
            if (SymEngine::is_a<SymEngine::Integer>(expression))
                return TEXSOLVE_RESULT_INTEGER;
            if (SymEngine::is_a<SymEngine::Rational>(expression))
                return TEXSOLVE_RESULT_RATIONAL;
            if (SymEngine::is_a_Complex(expression))
                return TEXSOLVE_RESULT_COMPLEX;
            return SymEngine::is_a_Number(expression)
                       ? TEXSOLVE_RESULT_REAL
                       : TEXSOLVE_RESULT_SYMBOLIC;
        }

        std::string mpfr_approximation(
            const Basic & expression,
            uint32_t digits
        ) {
            const auto bits =
                static_cast<mpfr_prec_t>(
                    std::ceil(static_cast<double>(digits) * kLog2OfTen)
                ) +
                kMpfrGuardBits;
            mpfr_t value;
            mpfr_init2(value, bits);
            try {
                SymEngine::eval_mpfr(value, expression, MPFR_RNDN);
                std::string buffer(
                    static_cast<std::size_t>(digits) + kMpfrBufferExtraDigits,
                    '\0'
                );
                const int written = mpfr_snprintf(
                    buffer.data(),
                    buffer.size(),
                    "%.*Rg",
                    static_cast<int>(digits),
                    value
                );
                mpfr_clear(value);
                if (written < 0)
                    return {};
                buffer.resize(static_cast<std::size_t>(written));
                return buffer;
            } catch (...) {
                mpfr_clear(value);
                return {};
            }
        }
    } // namespace

    void assign_symengine_scalar(
        Evaluation & result,
        const Basic & expression,
        uint32_t precision
    ) {
        result.exact = symengine_latex(expression);
        result.kind = classify_symengine(expression);
        result.approximation = mpfr_approximation(expression, precision);
        if (result.approximation == "nan" || result.approximation == "NaN") {
            result.approximation.clear();
        }
        if (result.kind != TEXSOLVE_RESULT_COMPLEX)
            return;
        const auto & complex =
            SymEngine::down_cast<const SymEngine::ComplexBase &>(expression);
        const auto real = complex.real_part();
        const auto imag = complex.imaginary_part();
        result.real_kind = classify_symengine(*real);
        result.imag_kind = classify_symengine(*imag);
        result.real = symengine_latex(*real);
        result.imag = symengine_latex(*imag);
    }

    namespace {
        RCP<const Basic> complex_inverse_trig_log(
            const RCP<const Basic> & argument,
            double numeric
        ) {
            const RCP<const Basic> magnitude =
                numeric < 0 ? SymEngine::neg(argument) : argument;
            const RCP<const Basic> logarithm = SymEngine::log(
                SymEngine::add(
                    magnitude,
                    SymEngine::sqrt(
                        SymEngine::sub(
                            SymEngine::mul(magnitude, magnitude),
                            SymEngine::one
                        )
                    )
                )
            );
            return SymEngine::mul(
                SymEngine::rcp_static_cast<const Basic>(SymEngine::I),
                logarithm
            );
        }

        RCP<const Basic> arcsine_inverse_identity(
            const RCP<const Basic> & imaginary_log,
            double numeric
        ) {
            const auto half_pi =
                SymEngine::div(SymEngine::pi, SymEngine::integer(2));
            return numeric > 0
                       ? SymEngine::sub(half_pi, imaginary_log)
                       : SymEngine::add(SymEngine::neg(half_pi), imaginary_log);
        }
    } // namespace

    RCP<const Basic> complex_inverse_trig_identity(
        const RCP<const Basic> & expression
    ) {
        try {
            RCP<const Basic> argument;
            bool is_arcsine = false;
            if (SymEngine::is_a<SymEngine::ASin>(*expression)) {
                argument =
                    SymEngine::down_cast<const SymEngine::ASin &>(*expression)
                        .get_arg();
                is_arcsine = true;
            } else if (SymEngine::is_a<SymEngine::ACos>(*expression)) {
                argument =
                    SymEngine::down_cast<const SymEngine::ACos &>(*expression)
                        .get_arg();
            } else {
                return expression;
            }
            if (!SymEngine::is_a<SymEngine::Integer>(*argument) &&
                !SymEngine::is_a<SymEngine::Rational>(*argument)) {
                return expression;
            }
            const double numeric = SymEngine::eval_double(*argument);
            if (std::abs(numeric) <= kUnitCircleBound)
                return expression;
            const RCP<const Basic> imaginary_log =
                complex_inverse_trig_log(argument, numeric);
            if (is_arcsine)
                return arcsine_inverse_identity(imaginary_log, numeric);
            if (numeric > 0)
                return imaginary_log;
            return SymEngine::sub(SymEngine::pi, imaginary_log);
        } catch (...) {
            return expression;
        }
    }

    RCP<const Basic> symengine_expression(
        const Node & node,
        const std::map<std::string, Node> & bindings
    ) {
        auto expression = SymEngine::parse(to_backend_syntax(node, &bindings));
        SymEngine::map_basic_basic substitutions;
        for (const auto & [name, value] : bindings) {
            substitutions[SymEngine::symbol(symbol_name(name))] =
                SymEngine::parse(to_backend_syntax(value));
        }
        return substitutions.empty() ? expression
                                     : expression->subs(substitutions);
    }

    std::string node_latex(const Node & node) {
        try {
            std::string result =
                SymEngine::latex(*SymEngine::parse(to_backend_syntax(node)));
            // Generated LaTeX is fed back through the TexSolve parser,
            // which does not treat a space between a number and a symbol as
            // implicit multiplication; whitespace is never significant in
            // these results.
            return strip_latex_spaces(std::move(result));
        } catch (...) {
            return to_backend_syntax(node);
        }
    }

    bool contains_variable_named(const Node & node, std::string_view variable) {
        if (node.kind == NodeKind::Symbol && symbol_name(node.text) == variable)
            return true;
        return std::any_of(
            node.children.begin(),
            node.children.end(),
            [&](const auto & child) {
                return contains_variable_named(child, variable);
            }
        );
    }

    bool is_one_literal(const Node & node) {
        if (node.kind == NodeKind::Integer)
            return node.text == "1";
        return node.kind == NodeKind::Real && node.text == "1";
    }

    bool is_x_squared_plus_one(
        const Node & node,
        const std::string & variable
    ) {
        if (node.kind != NodeKind::Binary || node.text != "+" ||
            node.children.size() != 2)
            return false;
        const auto is_variable_square = [&](const Node & candidate) {
            return candidate.kind == NodeKind::Binary &&
                   candidate.text == "^" && candidate.children.size() == 2 &&
                   candidate.children[0].kind == NodeKind::Symbol &&
                   symbol_name(candidate.children[0].text) == variable &&
                   candidate.children[1].kind == NodeKind::Integer &&
                   candidate.children[1].text == "2";
        };
        const bool first = is_variable_square(node.children[0]) &&
                           is_one_literal(node.children[1]);
        const bool second = is_variable_square(node.children[1]) &&
                            is_one_literal(node.children[0]);
        return first || second;
    }

    bool is_exponential_of_variable(
        const Node & node,
        const std::string & variable
    ) {
        if (node.kind == NodeKind::Call && node.text == "exp" &&
            node.children.size() == 1) {
            return node.children[0].kind == NodeKind::Symbol &&
                   symbol_name(node.children[0].text) == variable;
        }
        return node.kind == NodeKind::Binary && node.text == "^" &&
               node.children.size() == 2 &&
               node.children[0].kind == NodeKind::Symbol &&
               node.children[0].text == "e" &&
               node.children[1].kind == NodeKind::Symbol &&
               symbol_name(node.children[1].text) == variable;
    }

    Evaluation failure(
        int32_t status,
        int32_t code,
        std::string message,
        std::string backend
    ) {
        Evaluation result;
        result.status = status;
        result.diagnostic_code = code;
        result.message = std::move(message);
        result.backend = std::move(backend);
        return result;
    }

} // namespace texsolve::evaluator
