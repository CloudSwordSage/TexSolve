#include "evaluator.hpp"

#include <texsolve/texsolve.h>

#include <boost/math/quadrature/gauss_kronrod.hpp>
#include <gsl/gsl_errno.h>
#include <gsl/gsl_integration.h>
#include <ginac/factor.h>
#include <ginac/ginac.h>
#include <mpfr.h>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcpp"
#include <symengine/add.h>
#include <symengine/complex.h>
#include <symengine/constants.h>
#include <symengine/eval_mpfr.h>
#include <symengine/functions.h>
#include <symengine/integer.h>
#include <symengine/infinity.h>
#include <symengine/mul.h>
#include <symengine/ntheory.h>
#include <symengine/number.h>
#include <symengine/parser.h>
#include <symengine/polys/basic_conversions.h>
#include <symengine/polys/uexprpoly.h>
#include <symengine/pow.h>
#include <symengine/printers.h>
#include <symengine/rational.h>
#include <symengine/series.h>
#include <symengine/simplify.h>
#include <symengine/subs.h>
#include <symengine/symbol.h>
#include <symengine/visitor.h>
#pragma GCC diagnostic pop

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace texsolve {
namespace {

using SymEngine::Basic;
using SymEngine::RCP;

/** Convert a finite decimal literal to exact backend arithmetic. */
std::string exact_real_syntax(std::string_view value) {
    const auto exponent = value.find_first_of("eE");
    const auto mantissa = value.substr(0, exponent);
    const auto point = mantissa.find('.');
    std::string digits(mantissa);
    if (point != std::string_view::npos) digits.erase(point, 1);
    const auto first_nonzero = digits.find_first_not_of('0');
    digits = first_nonzero == std::string::npos ? "0" : digits.substr(first_nonzero);
    const std::size_t decimal_places = point == std::string_view::npos ? 0 : mantissa.size() - point - 1;
    std::string result = decimal_places == 0
                             ? digits
                             : "(" + digits + "/10^" + std::to_string(decimal_places) + ")";
    if (exponent != std::string_view::npos) {
        result = "(" + result + "*10^(" + std::string(value.substr(exponent + 1)) + "))";
    }
    return result;
}

bool is_odd_root_degree(std::string_view degree) {
    return !degree.empty() && ((degree.back() - '0') % 2) == 1;
}

/** Return the magnitude of a negative numeric literal such as -8, or null. */
const Node *negative_numeric_literal(const Node &node) {
    if (node.kind != NodeKind::Unary || node.text != "-" || node.children.size() != 1) return nullptr;
    const Node &child = node.children.front();
    return child.kind == NodeKind::Integer || child.kind == NodeKind::Real ? &child : nullptr;
}

std::string strip_latex_spaces(std::string text) {
    text.erase(std::remove_if(text.begin(), text.end(), [](unsigned char ch) {
        return std::isspace(ch) != 0;
    }), text.end());
    return text;
}

/** Return whether two AST subtrees represent the same expression, ignoring source spans. */
bool same_expression(const Node &left, const Node &right) {
    if (left.kind != right.kind || left.text != right.text || left.children.size() != right.children.size()) {
        return false;
    }
    for (std::size_t index = 0; index < left.children.size(); ++index) {
        if (!same_expression(left.children[index], right.children[index])) return false;
    }
    return true;
}

/** Find the real symbol squared by a multiplication or power node. */
const Node *real_symbol_square_base(const Node &node) {
    if (node.kind != NodeKind::Binary || node.children.size() != 2) return nullptr;
    const bool product = node.text == "*" || node.text == "implicit" ||
                         node.text == "\\cdot" || node.text == "\\times";
    const Node *base = nullptr;
    if (product && same_expression(node.children[0], node.children[1])) base = &node.children[0];
    if (node.text == "^" && node.children[1].kind == NodeKind::Integer &&
        node.children[1].text == "2") base = &node.children[0];
    return base != nullptr && base->kind == NodeKind::Symbol && base->text != "i" ? base : nullptr;
}

std::string symbol_name(std::string value) {
    if (value == "\\pi") return "pi";
    if (value == "\\infty") return "oo";
    if (value == "e") return "E";
    if (value == "i") return "I";
    if (!value.empty() && value.front() == '\\') value.erase(value.begin());
    if (value.starts_with("operatorname{")) value = value.substr(13, value.size() - 14);
    return value;
}

std::string normalize_derivative_variable(std::string text) {
    if (text.starts_with("\\partial")) text.erase(0, 8);
    else if (!text.empty() && text.front() == 'd') text.erase(0, 1);
    text.erase(std::remove_if(text.begin(), text.end(), [](char ch) {
        return ch == ' ' || ch == '^' || std::isdigit(static_cast<unsigned char>(ch));
    }), text.end());
    return symbol_name(text);
}

std::vector<std::string> variables_from_derivative(std::string_view text) {
    std::vector<std::string> variables;
    for (std::size_t begin = 0; begin <= text.size();) {
        const auto end = text.find(',', begin);
        variables.push_back(normalize_derivative_variable(
            std::string(text.substr(begin, end == std::string_view::npos ? text.size() - begin : end - begin))));
        if (end == std::string_view::npos) break;
        begin = end + 1;
    }
    return variables;
}

const Node *odd_root_power_base(const Node &radicand, std::string_view degree) {
    if (degree.empty() || (degree.back() - '0') % 2 == 0 ||
        radicand.kind != NodeKind::Binary || radicand.text != "^" ||
        radicand.children.size() != 2 || radicand.children[1].kind != NodeKind::Integer ||
        radicand.children[1].text != degree) {
        return nullptr;
    }
    const Node &base = radicand.children[0];
    return base.kind == NodeKind::Symbol && base.text != "i" ? &base : nullptr;
}

bool is_provably_real(const Node &node) {
    if (node.kind == NodeKind::Integer || node.kind == NodeKind::Real) return true;
    if (node.kind == NodeKind::Symbol) return node.text == "\\pi" || node.text == "e";
    if (node.kind == NodeKind::Unary && node.children.size() == 1) {
        return is_provably_real(node.children.front());
    }
    if (node.kind == NodeKind::Binary && node.children.size() == 2) {
        if (node.text == "^") {
            return is_provably_real(node.children[0]) &&
                   node.children[1].kind == NodeKind::Integer;
        }
        return is_provably_real(node.children[0]) && is_provably_real(node.children[1]);
    }
    return false;
}

bool real_symbol(const Node &symbol, const std::map<std::string, Node> *bindings) {
    if (bindings == nullptr) return false;
    const auto binding = bindings->find(symbol.text);
    return binding == bindings->end() || is_provably_real(binding->second);
}

int classify_symengine(const Basic &expression) {
    if (SymEngine::is_a<SymEngine::Integer>(expression)) return TEXSOLVE_RESULT_INTEGER;
    if (SymEngine::is_a<SymEngine::Rational>(expression)) return TEXSOLVE_RESULT_RATIONAL;
    if (SymEngine::is_a_Complex(expression)) return TEXSOLVE_RESULT_COMPLEX;
    return SymEngine::is_a_Number(expression) ? TEXSOLVE_RESULT_REAL : TEXSOLVE_RESULT_SYMBOLIC;
}

std::string mpfr_approximation(const Basic &expression, uint32_t digits) {
    const auto bits = static_cast<mpfr_prec_t>(std::ceil(static_cast<double>(digits) * 3.3219280948873626)) + 8;
    mpfr_t value;
    mpfr_init2(value, bits);
    try {
        SymEngine::eval_mpfr(value, expression, MPFR_RNDN);
        std::string buffer(static_cast<std::size_t>(digits) + 32, '\0');
        const int written = mpfr_snprintf(buffer.data(), buffer.size(), "%.*Rg", static_cast<int>(digits), value);
        mpfr_clear(value);
        if (written < 0) return {};
        buffer.resize(static_cast<std::size_t>(written));
        return buffer;
    } catch (...) {
        mpfr_clear(value);
        return {};
    }
}

void assign_symengine_scalar(Evaluation &result, const Basic &expression, uint32_t precision) {
    result.exact = symengine_latex(expression);
    result.kind = classify_symengine(expression);
    result.approximation = mpfr_approximation(expression, precision);
    if (result.approximation == "nan" || result.approximation == "NaN") {
        result.approximation.clear();
    }
    if (result.kind != TEXSOLVE_RESULT_COMPLEX) return;
    const auto &complex = SymEngine::down_cast<const SymEngine::ComplexBase &>(expression);
    const auto real = complex.real_part();
    const auto imag = complex.imaginary_part();
    result.real_kind = classify_symengine(*real);
    result.imag_kind = classify_symengine(*imag);
    result.real = symengine_latex(*real);
    result.imag = symengine_latex(*imag);
}

RCP<const Basic> complex_inverse_trig_identity(const RCP<const Basic> &expression) {
    try {
        RCP<const Basic> argument;
        bool is_arcsine = false;
        if (SymEngine::is_a<SymEngine::ASin>(*expression)) {
            argument = SymEngine::down_cast<const SymEngine::ASin &>(*expression).get_arg();
            is_arcsine = true;
        } else if (SymEngine::is_a<SymEngine::ACos>(*expression)) {
            argument = SymEngine::down_cast<const SymEngine::ACos &>(*expression).get_arg();
        } else {
            return expression;
        }
        if (!SymEngine::is_a<SymEngine::Integer>(*argument) &&
            !SymEngine::is_a<SymEngine::Rational>(*argument)) {
            return expression;
        }
        const double numeric = SymEngine::eval_double(*argument);
        if (std::abs(numeric) <= 1.0) return expression;
        const RCP<const Basic> magnitude = numeric < 0
            ? SymEngine::neg(argument) : argument;
        const RCP<const Basic> logarithm = SymEngine::log(SymEngine::add(magnitude,
            SymEngine::sqrt(SymEngine::sub(SymEngine::mul(magnitude, magnitude),
                                           SymEngine::one))));
        const RCP<const Basic> imaginary_log = SymEngine::mul(
            SymEngine::rcp_static_cast<const Basic>(SymEngine::I), logarithm);
        if (is_arcsine) {
            const auto half_pi = SymEngine::div(SymEngine::pi, SymEngine::integer(2));
            return numeric > 0
                ? SymEngine::sub(half_pi, imaginary_log)
                : SymEngine::add(SymEngine::neg(half_pi), imaginary_log);
        }
        if (numeric > 0) return imaginary_log;
        return SymEngine::sub(SymEngine::pi, imaginary_log);
    } catch (...) {
        return expression;
    }
}

Evaluation failure(int32_t status, int32_t code, std::string message, std::string backend = {});

RCP<const Basic> symengine_expression(const Node &node, const std::map<std::string, Node> &bindings) {
    auto expression = SymEngine::parse(to_backend_syntax(node, &bindings));
    SymEngine::map_basic_basic substitutions;
    for (const auto &[name, value] : bindings) {
        substitutions[SymEngine::symbol(symbol_name(name))] = SymEngine::parse(to_backend_syntax(value));
    }
    return substitutions.empty() ? expression : expression->subs(substitutions);
}

std::string node_latex(const Node &node) {
    try {
        std::string result = SymEngine::latex(*SymEngine::parse(to_backend_syntax(node)));
        // Generated LaTeX is fed back through the TexSolve parser, which does
        // not treat a space between a number and a symbol as implicit
        // multiplication; whitespace is never significant in these results.
        result.erase(std::remove_if(result.begin(), result.end(), [](unsigned char ch) {
            return std::isspace(ch) != 0;
        }), result.end());
        return result;
    } catch (...) {
        return to_backend_syntax(node);
    }
}

bool contains_variable_named(const Node &node, std::string_view variable) {
    if (node.kind == NodeKind::Symbol && symbol_name(node.text) == variable) return true;
    return std::any_of(node.children.begin(), node.children.end(),
                       [&](const auto &child) { return contains_variable_named(child, variable); });
}

bool is_one_literal(const Node &node) {
    if (node.kind == NodeKind::Integer) return node.text == "1";
    return node.kind == NodeKind::Real && node.text == "1";
}

bool is_x_squared_plus_one(const Node &node, const std::string &variable) {
    if (node.kind != NodeKind::Binary || node.text != "+" || node.children.size() != 2) return false;
    const auto is_variable_square = [&](const Node &candidate) {
        return candidate.kind == NodeKind::Binary && candidate.text == "^" &&
               candidate.children.size() == 2 &&
               candidate.children[0].kind == NodeKind::Symbol &&
               symbol_name(candidate.children[0].text) == variable &&
               candidate.children[1].kind == NodeKind::Integer && candidate.children[1].text == "2";
    };
    const bool first = is_variable_square(node.children[0]) && is_one_literal(node.children[1]);
    const bool second = is_variable_square(node.children[1]) && is_one_literal(node.children[0]);
    return first || second;
}

bool is_exponential_of_variable(const Node &node, const std::string &variable) {
    if (node.kind == NodeKind::Call && node.text == "exp" && node.children.size() == 1) {
        return node.children[0].kind == NodeKind::Symbol &&
               symbol_name(node.children[0].text) == variable;
    }
    return node.kind == NodeKind::Binary && node.text == "^" && node.children.size() == 2 &&
           node.children[0].kind == NodeKind::Symbol && node.children[0].text == "e" &&
           node.children[1].kind == NodeKind::Symbol && symbol_name(node.children[1].text) == variable;
}

std::optional<std::string> integrate_simple(const Node &node, const std::string &variable) {
    const bool is_negative_even_root = node.kind == NodeKind::Call && node.text.starts_with("sqrt:") &&
        node.children.size() == 1 &&
        !is_odd_root_degree(std::string_view(node.text).substr(5)) &&
        negative_numeric_literal(node.children.front()) != nullptr;
    if (!contains_variable_named(node, variable) && !is_negative_even_root) {
        return node_latex(node) + "\\cdot " + variable;
    }
    if (node.kind == NodeKind::Symbol && symbol_name(node.text) == variable) {
        return "\\frac{" + variable + "^{2}}{2}";
    }
    if (node.kind == NodeKind::Unary && node.text == "-" && node.children.size() == 1) {
        if (auto inner = integrate_simple(node.children.front(), variable)) {
            return "-\\left(" + *inner + "\\right)";
        }
        return std::nullopt;
    }
    if (node.kind == NodeKind::Binary && node.text == "^" && node.children.size() == 2) {
        const Node &base = node.children[0];
        const Node &exponent = node.children[1];
        if (base.kind == NodeKind::Symbol && symbol_name(base.text) == variable &&
            exponent.kind == NodeKind::Integer) {
            const int power = std::stoi(exponent.text);
            if (power == -1) return "\\ln{" + variable + "}";
            return "\\frac{" + variable + "^{" + std::to_string(power + 1) + "}}{" +
                   std::to_string(power + 1) + "}";
        }
        if (base.kind == NodeKind::Call && (base.text == "sin" || base.text == "cos") &&
            base.children.size() == 1 && base.children[0].kind == NodeKind::Symbol &&
            symbol_name(base.children[0].text) == variable &&
            exponent.kind == NodeKind::Integer && exponent.text == "2") {
            if (base.text == "cos") {
                return "\\frac{" + variable + "}{2}+\\frac{\\sin{2" + variable + "}}{4}";
            }
            return "\\frac{" + variable + "}{2}-\\frac{\\sin{2" + variable + "}}{4}";
        }
        if (base.kind == NodeKind::Symbol && base.text == "e") {
            if (exponent.kind == NodeKind::Symbol && symbol_name(exponent.text) == variable) {
                return "e^{" + variable + "}";
            }
            if (exponent.kind == NodeKind::Binary &&
                (exponent.text == "implicit" || exponent.text == "\\cdot" ||
                 exponent.text == "\\times" || exponent.text == "*") &&
                exponent.children.size() == 2) {
                const bool left_has_variable = contains_variable_named(exponent.children[0], variable);
                const bool right_has_variable = contains_variable_named(exponent.children[1], variable);
                if (left_has_variable != right_has_variable) {
                    const Node &constant = left_has_variable ? exponent.children[1] : exponent.children[0];
                    return "\\frac{e^{" + node_latex(exponent) + "}}{" + node_latex(constant) + "}";
                }
            }
            if (exponent.kind == NodeKind::Unary && exponent.text == "-" &&
                exponent.children.size() == 1 && exponent.children[0].kind == NodeKind::Symbol &&
                symbol_name(exponent.children[0].text) == variable) {
                return "-e^{-" + variable + "}";
            }
        }
    }
    if (node.kind == NodeKind::Binary && (node.text == "+" || node.text == "-") && node.children.size() == 2) {
        auto left = integrate_simple(node.children[0], variable);
        auto right = integrate_simple(node.children[1], variable);
        if (left && right) return *left + node.text + *right;
        return std::nullopt;
    }
    if (node.kind == NodeKind::Binary &&
        (node.text == "implicit" || node.text == "\\cdot" || node.text == "\\times" ||
         node.text == "*")) {
        const auto is_variable_symbol = [&](const Node &candidate) {
            return candidate.kind == NodeKind::Symbol &&
                   symbol_name(candidate.text) == variable;
        };
        if (is_variable_symbol(node.children[0]) &&
            is_exponential_of_variable(node.children[1], variable)) {
            return "\\left(" + variable + "-1\\right)\\cdot " +
                   node_latex(node.children[1]);
        }
        if (is_exponential_of_variable(node.children[0], variable) &&
            is_variable_symbol(node.children[1])) {
            return "\\left(" + variable + "-1\\right)\\cdot " +
                   node_latex(node.children[0]);
        }
        const bool left_has_variable = contains_variable_named(node.children[0], variable);
        const bool right_has_variable = contains_variable_named(node.children[1], variable);
        if (left_has_variable != right_has_variable) {
            const Node &constant = left_has_variable ? node.children[1] : node.children[0];
            const Node &dependent = left_has_variable ? node.children[0] : node.children[1];
            if (auto integrated = integrate_simple(dependent, variable)) {
                return "\\left(" + node_latex(constant) + "\\right)\\cdot\\left(" + *integrated + "\\right)";
            }
        }
    }
    if (node.kind == NodeKind::Binary && (node.text == "frac" || node.text == "/") &&
        node.children.size() == 2) {
        const Node &numerator = node.children[0];
        const Node &denominator = node.children[1];
        if (is_one_literal(numerator) && denominator.kind == NodeKind::Symbol &&
            symbol_name(denominator.text) == variable) {
            return "\\ln{" + variable + "}";
        }
        if (is_one_literal(numerator) && is_x_squared_plus_one(denominator, variable)) {
            return "\\arctan{" + variable + "}";
        }
        if (!contains_variable_named(denominator, variable)) {
            if (auto integrated = integrate_simple(numerator, variable)) {
                return "\\left(" + *integrated + "\\right)/\\left(" + node_latex(denominator) + "\\right)";
            }
        }
    }
    if (node.kind == NodeKind::Call && node.children.size() >= 1) {
        const Node &argument = node.children[0];
        if (argument.kind == NodeKind::Symbol && symbol_name(argument.text) == variable) {
            if (node.text == "sin") return "-\\cos{" + variable + "}";
            if (node.text == "cos") return "\\sin{" + variable + "}";
            if (node.text == "exp") return "\\exp{" + variable + "}";
            if (node.text == "ln") {
                return variable + "\\cdot\\ln{" + variable + "}-" + variable;
            }
            if (node.text == "log") {
                std::string base = "10";
                if (node.children.size() == 2 && !contains_variable_named(node.children[1], variable)) {
                    base = node_latex(node.children[1]);
                }
                return "\\frac{" + variable + "\\cdot\\ln{" + variable + "}-" + variable +
                       "}{\\ln{" + base + "}}";
            }
        }
    }
    return std::nullopt;
}

bool is_zero_basic(const RCP<const Basic> &value) {
    return SymEngine::is_number_and_zero(*value);
}

std::vector<RCP<const Basic>> trim_polynomial(std::vector<RCP<const Basic>> coefficients) {
    while (!coefficients.empty() && is_zero_basic(coefficients.back())) coefficients.pop_back();
    return coefficients;
}

std::vector<RCP<const Basic>> polynomial_remainder(std::vector<RCP<const Basic>> dividend,
                                                   const std::vector<RCP<const Basic>> &divisor) {
    auto result = trim_polynomial(std::move(dividend));
    const auto divisor_trimmed = trim_polynomial(divisor);
    if (divisor_trimmed.empty()) return result;
    while (result.size() >= divisor_trimmed.size()) {
        const auto factor = SymEngine::div(result.back(), divisor_trimmed.back());
        const std::size_t shift = result.size() - divisor_trimmed.size();
        for (std::size_t index = 0; index < divisor_trimmed.size(); ++index) {
            result[index + shift] = SymEngine::sub(
                result[index + shift], SymEngine::mul(factor, divisor_trimmed[index]));
        }
        result = trim_polynomial(std::move(result));
    }
    return result;
}

std::vector<RCP<const Basic>> polynomial_gcd(std::vector<RCP<const Basic>> left,
                                             std::vector<RCP<const Basic>> right) {
    left = trim_polynomial(std::move(left));
    right = trim_polynomial(std::move(right));
    while (!right.empty()) {
        auto remainder = polynomial_remainder(left, right);
        left = std::move(right);
        right = std::move(remainder);
    }
    if (!left.empty() && !is_zero_basic(left.back())) {
        const auto leading = left.back();
        for (auto &coefficient : left) coefficient = SymEngine::div(coefficient, leading);
    }
    return left;
}

std::vector<RCP<const Basic>> polynomial_quotient(const std::vector<RCP<const Basic>> &dividend,
                                                  const std::vector<RCP<const Basic>> &divisor) {
    auto remaining = trim_polynomial(dividend);
    const auto divisor_trimmed = trim_polynomial(divisor);
    if (divisor_trimmed.empty() || remaining.size() < divisor_trimmed.size()) return {};
    std::vector<RCP<const Basic>> quotient(remaining.size() - divisor_trimmed.size() + 1,
                                           SymEngine::zero);
    while (remaining.size() >= divisor_trimmed.size()) {
        const auto factor = SymEngine::div(remaining.back(), divisor_trimmed.back());
        const std::size_t shift = remaining.size() - divisor_trimmed.size();
        quotient[shift] = SymEngine::add(quotient[shift], factor);
        for (std::size_t index = 0; index < divisor_trimmed.size(); ++index) {
            remaining[index + shift] = SymEngine::sub(
                remaining[index + shift], SymEngine::mul(factor, divisor_trimmed[index]));
        }
        remaining = trim_polynomial(std::move(remaining));
    }
    return remaining.empty() ? quotient : std::vector<RCP<const Basic>>{};
}

std::vector<RCP<const Basic>> polynomial_coefficients(const RCP<const Basic> &expression,
                                                      const RCP<const Basic> &generator) {
    const auto poly = SymEngine::from_basic<SymEngine::UExprPoly>(expression, generator, true);
    std::vector<RCP<const Basic>> coefficients(
        static_cast<std::size_t>(poly->get_degree()) + 1, SymEngine::zero);
    for (auto it = poly->begin(); it != poly->end(); ++it) {
        const auto degree = static_cast<std::size_t>(it->first);
        if (degree < coefficients.size()) coefficients[degree] = it->second.get_basic();
    }
    return trim_polynomial(std::move(coefficients));
}

RCP<const Basic> polynomial_expression(const std::vector<RCP<const Basic>> &coefficients,
                                       const RCP<const Basic> &generator) {
    RCP<const Basic> result = SymEngine::zero;
    for (std::size_t degree = 0; degree < coefficients.size(); ++degree) {
        if (is_zero_basic(coefficients[degree])) continue;
        result = SymEngine::add(result, SymEngine::mul(
            coefficients[degree], SymEngine::pow(generator, SymEngine::integer(
                static_cast<long>(degree)))));
    }
    return result;
}

RCP<const Basic> cancel_rational_expression(const RCP<const Basic> &expression) {
    RCP<const Basic> numerator;
    RCP<const Basic> denominator;
    SymEngine::as_numer_denom(expression, SymEngine::outArg(numerator), SymEngine::outArg(denominator));
    if (SymEngine::eq(*denominator, *SymEngine::one)) return expression;
    const auto symbols = SymEngine::free_symbols(*expression);
    if (symbols.size() != 1) return expression;
    const auto generator = *symbols.begin();
    try {
        auto numerator_coefficients = polynomial_coefficients(numerator, generator);
        auto denominator_coefficients = polynomial_coefficients(denominator, generator);
        if (denominator_coefficients.empty()) return expression;
        const auto divisor = polynomial_gcd(numerator_coefficients, denominator_coefficients);
        if (divisor.size() <= 1) return expression;
        const auto reduced_numerator = polynomial_quotient(numerator_coefficients, divisor);
        const auto reduced_denominator = polynomial_quotient(denominator_coefficients, divisor);
        if (reduced_numerator.empty() || reduced_denominator.empty()) return expression;
        return SymEngine::div(polynomial_expression(reduced_numerator, generator),
                              polynomial_expression(reduced_denominator, generator));
    } catch (...) {
        return expression;
    }
}

void collect_sine_square_substitutions(const RCP<const Basic> &expression,
                                       SymEngine::map_basic_basic &replacements) {
    if (SymEngine::is_a<SymEngine::Pow>(*expression)) {
        const auto &power = SymEngine::down_cast<const SymEngine::Pow &>(*expression);
        if (SymEngine::is_a<SymEngine::Sin>(*power.get_base()) &&
            SymEngine::eq(*power.get_exp(), *SymEngine::integer(2))) {
            const auto &sine = SymEngine::down_cast<const SymEngine::Sin &>(*power.get_base());
            const auto cosine_square = SymEngine::pow(SymEngine::cos(sine.get_arg()),
                                                      SymEngine::integer(2));
            replacements[expression] = SymEngine::sub(SymEngine::one, cosine_square);
            return;
        }
    }
    for (const auto &argument : expression->get_args()) {
        collect_sine_square_substitutions(argument, replacements);
    }
}

RCP<const Basic> reduce_sine_square_identity(const RCP<const Basic> &expression) {
    SymEngine::map_basic_basic replacements;
    collect_sine_square_substitutions(expression, replacements);
    if (replacements.empty()) return expression;
    return SymEngine::expand(expression->subs(replacements));
}

std::optional<std::string> normalize_latex_expression(const std::string &latex) {
    const auto parsed = parse_for_debug(latex, 128, 50000);
    if (!parsed.ok) return std::nullopt;
    try {
        const auto expression = SymEngine::parse(to_backend_syntax(parsed.root));
        return strip_latex_spaces(symengine_latex(*expression));
    } catch (...) {
        return std::nullopt;
    }
}

enum class GrowthClass { Bounded, Logarithmic, Polynomial, Exponential, Unknown };

struct AsymptoticInfo {
    GrowthClass growth = GrowthClass::Unknown;
    int degree = 0;
    std::optional<RCP<const Basic>> limit;
    std::optional<RCP<const Basic>> leading;
    bool oscillatory = false;
};

AsymptoticInfo finite_asymptotic(const RCP<const Basic> &value) {
    return {GrowthClass::Bounded, 0, value, std::nullopt};
}

int growth_rank(const AsymptoticInfo &value) {
    switch (value.growth) {
        case GrowthClass::Bounded: return 0;
        case GrowthClass::Logarithmic: return 1;
        case GrowthClass::Polynomial: return 2;
        case GrowthClass::Exponential: return 3;
        case GrowthClass::Unknown: return -1;
    }
    return -1;
}

int compare_growth(const AsymptoticInfo &left, const AsymptoticInfo &right) {
    // Unknown growth is incomparable; callers must keep the result unknown.
    if (left.growth == GrowthClass::Unknown || right.growth == GrowthClass::Unknown) return 0;
    const int rank_difference = growth_rank(left) - growth_rank(right);
    if (rank_difference != 0) return rank_difference < 0 ? -1 : 1;
    if (left.growth == GrowthClass::Polynomial && left.degree != right.degree) {
        return left.degree < right.degree ? -1 : 1;
    }
    return 0;
}

int numeric_sign(const RCP<const Basic> &value) {
    try {
        const double number = SymEngine::eval_double(*value);
        return (number > 0.0) - (number < 0.0);
    } catch (...) {
        return 0;
    }
}

AsymptoticInfo negate_asymptotic(AsymptoticInfo value) {
    if (value.limit) value.limit = SymEngine::neg(*value.limit);
    if (value.leading) value.leading = SymEngine::neg(*value.leading);
    return value;
}

/**
 * Recursively infer finite limits and coarse growth at signed infinity.
 *
 * Args:
 *     node: Scalar AST to analyze.
 *     variable: Limit variable in backend spelling.
 *     infinity_sign: Positive or negative infinity direction.
 *     bindings: Request and context substitutions.
 * Returns:
 *     Known limit and growth information; Unknown when no safe rule applies.
 */
AsymptoticInfo asymptotic_info(const Node &node, std::string_view variable, int infinity_sign,
                               const std::map<std::string, Node> &bindings) {
    if (node.kind == NodeKind::Integer || node.kind == NodeKind::Real) {
        return finite_asymptotic(symengine_expression(node, bindings));
    }
    if (node.kind == NodeKind::Symbol) {
        if (symbol_name(node.text) == variable) {
            return {GrowthClass::Polynomial, 1, std::nullopt,
                    RCP<const Basic>(SymEngine::integer(infinity_sign))};
        }
        if (const auto binding = bindings.find(node.text); binding != bindings.end()) {
            return asymptotic_info(binding->second, variable, infinity_sign, bindings);
        }
        return finite_asymptotic(symengine_expression(node, bindings));
    }
    if (node.kind == NodeKind::Unary && node.children.size() == 1) {
        auto child = asymptotic_info(node.children.front(), variable, infinity_sign, bindings);
        return node.text == "-" ? negate_asymptotic(std::move(child)) : child;
    }
    if (node.kind == NodeKind::Call && node.children.size() == 1) {
        auto argument = asymptotic_info(node.children.front(), variable, infinity_sign, bindings);
        const bool trigonometric = node.text == "sin" || node.text == "cos" || node.text == "tan";
        if (argument.limit) {
            if (SymEngine::is_a<SymEngine::Infty>(**argument.limit)) {
                if (node.text == "tanh") {
                    const auto &infinity = SymEngine::down_cast<const SymEngine::Infty &>(
                        **argument.limit);
                    return finite_asymptotic(RCP<const Basic>(
                        SymEngine::integer(infinity.is_negative_infinity() ? -1 : 1)));
                }
                if (trigonometric) {
                    return {GrowthClass::Bounded, 0, std::nullopt, std::nullopt, true};
                }
                return {};
            }
            try {
                if (node.text == "ln") {
                    return finite_asymptotic(SymEngine::log(*argument.limit));
                }
                if (node.text == "log") {
                    return finite_asymptotic(SymEngine::div(
                        SymEngine::log(*argument.limit), SymEngine::log(SymEngine::integer(10))));
                }
                const std::string function = node.text;
                return finite_asymptotic(SymEngine::parse(
                    function + "(" + SymEngine::str(**argument.limit) + ")"));
            } catch (...) {
                return {};
            }
        }
        if (trigonometric) {
            return {GrowthClass::Bounded, 0, std::nullopt, std::nullopt, true};
        }
        if (node.text == "tanh") {
            if (argument.oscillatory) return {GrowthClass::Bounded, 0, std::nullopt, std::nullopt, true};
            if (argument.leading) {
                const int sign = numeric_sign(*argument.leading);
                if (sign != 0) {
                    return finite_asymptotic(RCP<const Basic>(SymEngine::integer(sign)));
                }
            }
            return {GrowthClass::Bounded, 0, std::nullopt, std::nullopt};
        }
        if (node.text == "ln" || node.text == "log") {
            if (growth_rank(argument) > 0) {
                return {GrowthClass::Logarithmic, 0, std::nullopt,
                        RCP<const Basic>(SymEngine::integer(1))};
            }
            return {};
        }
        if (node.text == "exp" && argument.leading) {
            const int sign = numeric_sign(*argument.leading);
            if (sign < 0) return finite_asymptotic(RCP<const Basic>(SymEngine::integer(0)));
            if (sign > 0) {
                return {GrowthClass::Exponential, 0, std::nullopt,
                        RCP<const Basic>(SymEngine::integer(1))};
            }
        }
        return {};
    }
    if (node.kind != NodeKind::Binary || node.children.size() != 2) return {};

    auto left = asymptotic_info(node.children[0], variable, infinity_sign, bindings);
    auto right = asymptotic_info(node.children[1], variable, infinity_sign, bindings);
    if (node.text == "+" || node.text == "-") {
        if (left.limit && right.limit) {
            return finite_asymptotic(node.text == "+"
                ? SymEngine::add(*left.limit, *right.limit)
                : SymEngine::sub(*left.limit, *right.limit));
        }
        const int comparison = compare_growth(left, right);
        if (comparison > 0) return left;
        if (comparison < 0) return node.text == "-" ? negate_asymptotic(std::move(right)) : right;
        if (left.growth == GrowthClass::Polynomial && left.leading && right.leading) {
            auto leading = node.text == "+"
                ? SymEngine::add(*left.leading, *right.leading)
                : SymEngine::sub(*left.leading, *right.leading);
            if (!SymEngine::is_number_and_zero(*leading)) {
                return {GrowthClass::Polynomial, left.degree, std::nullopt, leading};
            }
        }
        return left.growth == GrowthClass::Bounded
            ? AsymptoticInfo{GrowthClass::Bounded, 0, std::nullopt, std::nullopt,
                             left.oscillatory || right.oscillatory}
            : AsymptoticInfo{GrowthClass::Unknown, 0, std::nullopt, std::nullopt,
                             left.oscillatory || right.oscillatory};
    }
    if (node.text == "^") {
        const Node *exponent_node = &node.children[1];
        int exponent_sign = 1;
        if (exponent_node->kind == NodeKind::Unary && exponent_node->text == "-" &&
            exponent_node->children.size() == 1) {
            exponent_sign = -1;
            exponent_node = &exponent_node->children.front();
        }
        if (exponent_node->kind == NodeKind::Integer) {
            int exponent = 0;
            const auto [end, error] = std::from_chars(exponent_node->text.data(),
                exponent_node->text.data() + exponent_node->text.size(), exponent);
            if (error != std::errc{} || end != exponent_node->text.data() + exponent_node->text.size()) return {};
            exponent *= exponent_sign;
            if (left.limit) {
                if (exponent < 0 && SymEngine::is_number_and_zero(**left.limit)) return {};
                return finite_asymptotic(SymEngine::pow(*left.limit, SymEngine::integer(exponent)));
            }
            if (exponent == 0) return finite_asymptotic(RCP<const Basic>(SymEngine::integer(1)));
            if (exponent < 0 && growth_rank(left) > 0) {
                return finite_asymptotic(RCP<const Basic>(SymEngine::integer(0)));
            }
            if (exponent > 0 && left.growth == GrowthClass::Polynomial) {
                return {GrowthClass::Polynomial, left.degree * exponent, std::nullopt,
                        left.leading ? std::optional<RCP<const Basic>>(
                            SymEngine::pow(*left.leading, SymEngine::integer(exponent))) : std::nullopt};
            }
            return {};
        }
        if (left.limit) {
            if (right.limit) {
                try {
                    return finite_asymptotic(SymEngine::pow(*left.limit, *right.limit));
                } catch (...) {
                    return {};
                }
            }
            if (!right.oscillatory && right.leading && growth_rank(right) > 0) {
                const int exponent_direction = numeric_sign(*right.leading);
                if (exponent_direction != 0) {
                    try {
                        const double base_value = SymEngine::eval_double(**left.limit);
                        if (std::isfinite(base_value) && base_value > 0.0) {
                            if (base_value > 1.0) {
                                if (exponent_direction > 0) {
                                    return {GrowthClass::Exponential, 0, std::nullopt,
                                            RCP<const Basic>(SymEngine::integer(1))};
                                }
                                return finite_asymptotic(RCP<const Basic>(SymEngine::integer(0)));
                            }
                            if (base_value < 1.0) {
                                if (exponent_direction > 0) {
                                    return finite_asymptotic(RCP<const Basic>(SymEngine::integer(0)));
                                }
                                return {GrowthClass::Exponential, 0, std::nullopt,
                                        RCP<const Basic>(SymEngine::integer(1))};
                            }
                        }
                    } catch (...) {
                    }
                }
            }
        }
        return {};
    }
    if (node.text == "frac" || node.text == "/") {
        if (right.limit && !SymEngine::is_number_and_zero(**right.limit)) {
            if (left.limit) return finite_asymptotic(SymEngine::div(*left.limit, *right.limit));
            if (left.leading) left.leading = SymEngine::div(*left.leading, *right.limit);
            return left;
        }
        const int comparison = compare_growth(left, right);
        if (comparison < 0) return finite_asymptotic(RCP<const Basic>(SymEngine::integer(0)));
        if (comparison == 0 && left.growth == GrowthClass::Polynomial &&
            left.leading && right.leading) {
            return finite_asymptotic(SymEngine::div(*left.leading, *right.leading));
        }
        if (comparison > 0 && left.growth == GrowthClass::Polynomial &&
            right.growth == GrowthClass::Polynomial && left.leading && right.leading) {
            return {GrowthClass::Polynomial, left.degree - right.degree, std::nullopt,
                    SymEngine::div(*left.leading, *right.leading)};
        }
        return {};
    }

    if (left.limit && right.limit) {
        return finite_asymptotic(SymEngine::mul(*left.limit, *right.limit));
    }
    if (left.limit && right.growth == GrowthClass::Bounded &&
        SymEngine::is_number_and_zero(**left.limit)) return left;
    if (right.limit && left.growth == GrowthClass::Bounded &&
        SymEngine::is_number_and_zero(**right.limit)) return right;
    if (left.limit) {
        if (right.leading) right.leading = SymEngine::mul(*left.limit, *right.leading);
        return right;
    }
    if (right.limit) {
        if (left.leading) left.leading = SymEngine::mul(*left.leading, *right.limit);
        return left;
    }
    if (left.oscillatory || right.oscillatory) {
        const auto &other = left.oscillatory ? right : left;
        if (other.limit) {
            if (SymEngine::is_number_and_zero(**other.limit)) {
                return finite_asymptotic(RCP<const Basic>(SymEngine::integer(0)));
            }
            return {GrowthClass::Bounded, 0, std::nullopt, std::nullopt, true};
        }
        if (other.growth == GrowthClass::Bounded) {
            return {GrowthClass::Bounded, 0, std::nullopt, std::nullopt, true};
        }
        return {GrowthClass::Unknown, 0, std::nullopt, std::nullopt, true};
    }
    if (left.growth == GrowthClass::Polynomial && right.growth == GrowthClass::Polynomial) {
        return {GrowthClass::Polynomial, left.degree + right.degree, std::nullopt,
                left.leading && right.leading
                    ? std::optional<RCP<const Basic>>(SymEngine::mul(*left.leading, *right.leading))
                    : std::nullopt};
    }
    return growth_rank(left) >= growth_rank(right) ? left : right;
}

bool finite_backend_value(const RCP<const Basic> &value) {
    const std::string rendered = SymEngine::str(*value);
    return rendered != "nan" && rendered != "NaN" &&
           rendered.find("ComplexInf") == std::string::npos &&
           rendered.find("oo") == std::string::npos;
}

struct LimitSearch {
    std::optional<RCP<const Basic>> value;
    bool does_not_exist = false;
};

bool is_infinity_value(const RCP<const Basic> &value) {
    return SymEngine::is_a<SymEngine::Infty>(*value);
}

RCP<const Basic> product_of(const std::vector<RCP<const Basic>> &factors) {
    RCP<const Basic> result = SymEngine::one;
    for (const auto &factor : factors) result = SymEngine::mul(result, factor);
    return result;
}

RCP<const SymEngine::Symbol> fresh_limit_symbol(const RCP<const Basic> &expression) {
    std::string name = "__texsolve_limit_h";
    for (;;) {
        const auto candidate = SymEngine::symbol(name);
        if (!SymEngine::has_symbol(*expression, *candidate)) return candidate;
        name.push_back('_');
    }
}

LimitSearch one_sided_limit_series(const RCP<const Basic> &expression,
                                   const RCP<const SymEngine::Symbol> &h);

bool is_oscillatory_factor(const RCP<const Basic> &factor,
                           const RCP<const SymEngine::Symbol> &h) {
    const auto check_function = [&](const RCP<const Basic> &candidate) -> std::optional<bool> {
        if (!SymEngine::is_a<SymEngine::Sin>(*candidate) &&
            !SymEngine::is_a<SymEngine::Cos>(*candidate) &&
            !SymEngine::is_a<SymEngine::Tan>(*candidate)) {
            return std::nullopt;
        }
        const auto &function = SymEngine::down_cast<const SymEngine::OneArgFunction &>(*candidate);
        const auto argument_limit = one_sided_limit_series(function.get_arg(), h);
        if (argument_limit.does_not_exist) return true;
        if (argument_limit.value &&
            (is_infinity_value(*argument_limit.value) ||
             !finite_backend_value(*argument_limit.value))) {
            return true;
        }
        return false;
    };
    if (const auto direct = check_function(factor); direct.has_value()) return *direct;
    if (SymEngine::is_a<SymEngine::Pow>(*factor)) {
        const auto &power = SymEngine::down_cast<const SymEngine::Pow &>(*factor);
        if (SymEngine::is_a<SymEngine::Integer>(*power.get_exp()) &&
            SymEngine::eval_double(*power.get_exp()) > 0.0) {
            if (const auto nested = check_function(power.get_base()); nested.has_value()) {
                return *nested;
            }
        }
    }
    return false;
}

// Evaluate h -> 0+ using Laurent series, Euler base-one powers, and bounded
// oscillatory product rules. Shifted series let SymEngine expand poles.
LimitSearch one_sided_limit_series(const RCP<const Basic> &expression,
                                   const RCP<const SymEngine::Symbol> &h) {
    if (!SymEngine::has_symbol(*expression, *h)) return {expression, false};
    try {
        if (SymEngine::is_a<SymEngine::Sin>(*expression) ||
            SymEngine::is_a<SymEngine::Cos>(*expression) ||
            SymEngine::is_a<SymEngine::Tan>(*expression)) {
            const auto &function = SymEngine::down_cast<const SymEngine::OneArgFunction &>(*expression);
            const auto argument_limit = one_sided_limit_series(function.get_arg(), h);
            if (argument_limit.does_not_exist) return {std::nullopt, true};
            if (argument_limit.value) {
                if (is_infinity_value(*argument_limit.value) ||
                    !finite_backend_value(*argument_limit.value)) {
                    return {std::nullopt, true};
                }
                if (SymEngine::is_a<SymEngine::Sin>(*expression)) {
                    return {RCP<const Basic>(SymEngine::sin(*argument_limit.value)), false};
                }
                if (SymEngine::is_a<SymEngine::Cos>(*expression)) {
                    return {RCP<const Basic>(SymEngine::cos(*argument_limit.value)), false};
                }
                return {RCP<const Basic>(SymEngine::tan(*argument_limit.value)), false};
            }
            return {};
        }
        if (SymEngine::is_a<SymEngine::Mul>(*expression)) {
            std::vector<RCP<const Basic>> remaining_factors;
            bool has_oscillatory_factor = false;
            for (const auto &factor : expression->get_args()) {
                if (is_oscillatory_factor(factor, h)) has_oscillatory_factor = true;
                else remaining_factors.push_back(factor);
            }
            if (has_oscillatory_factor) {
                const auto remainder_limit = one_sided_limit_series(
                    product_of(remaining_factors), h);
                if (remainder_limit.does_not_exist) return {std::nullopt, true};
                if (remainder_limit.value) {
                    if (is_zero_basic(*remainder_limit.value)) {
                        return {RCP<const Basic>(SymEngine::integer(0)), false};
                    }
                    return {std::nullopt, true};
                }
                return {};
            }
        }
        if (SymEngine::is_a<SymEngine::Pow>(*expression)) {
            const auto &power = SymEngine::down_cast<const SymEngine::Pow &>(*expression);
            try {
                const auto base_at_zero = power.get_base()->subs({{h, SymEngine::zero}});
                if (SymEngine::eq(*base_at_zero, *SymEngine::one)) {
                    const auto exponent_expression = SymEngine::mul(
                        power.get_exp(), SymEngine::log(power.get_base()));
                    const auto exponent_limit = one_sided_limit_series(exponent_expression, h);
                    if (exponent_limit.does_not_exist) return {std::nullopt, true};
                    if (exponent_limit.value) {
                        if (is_infinity_value(*exponent_limit.value) ||
                            !finite_backend_value(*exponent_limit.value)) {
                            return {};
                        }
                        return {RCP<const Basic>(SymEngine::exp(*exponent_limit.value)), false};
                    }
                }
            } catch (...) {
            }
        }
        constexpr unsigned kSeriesOrder = 8;
        for (unsigned shift = 0; shift <= 4; ++shift) {
            try {
                const auto shifted_expression = shift == 0
                    ? expression
                    : SymEngine::mul(expression, SymEngine::pow(
                        h, SymEngine::integer(static_cast<long>(shift))));
                const auto representation = SymEngine::series(
                    shifted_expression, h, kSeriesOrder + shift);
                const auto coefficients = representation->as_dict();
                int lowest_order = std::numeric_limits<int>::max();
                RCP<const Basic> leading;
                for (const auto &[order, coefficient] : coefficients) {
                    if (is_zero_basic(coefficient)) continue;
                    if (order < lowest_order) {
                        lowest_order = order;
                        leading = coefficient;
                    }
                }
                if (leading.is_null()) {
                    return {RCP<const Basic>(SymEngine::integer(0)), false};
                }
                lowest_order -= static_cast<int>(shift);
                if (lowest_order > 0) {
                    return {RCP<const Basic>(SymEngine::integer(0)), false};
                }
                if (lowest_order == 0) return {leading, false};
                const int sign = numeric_sign(leading);
                if (sign == 0) return {};
                return {RCP<const Basic>(SymEngine::infty(sign)), false};
            } catch (...) {
            }
        }
    } catch (...) {
    }
    return {};
}

void collect_abs_replacements(const RCP<const Basic> &expression,
                              const RCP<const SymEngine::Symbol> &variable, double sample,
                              SymEngine::map_basic_basic &replacements) {
    if (SymEngine::is_a<SymEngine::Abs>(*expression)) {
        const auto argument = SymEngine::down_cast<const SymEngine::Abs &>(*expression).get_arg();
        try {
            const double value = SymEngine::eval_double(
                *argument->subs({{variable, SymEngine::real_double(sample)}}));
            if (std::isfinite(value) && std::abs(value) > 1e-12) {
                replacements[expression] = value > 0.0 ? argument : SymEngine::neg(argument);
            }
        } catch (...) {
        }
        return;
    }
    for (const auto &argument : expression->get_args()) {
        collect_abs_replacements(argument, variable, sample, replacements);
    }
}

bool same_limit_value(const RCP<const Basic> &left, const RCP<const Basic> &right) {
    if (is_infinity_value(left) || is_infinity_value(right)) {
        return is_infinity_value(left) && is_infinity_value(right) &&
               SymEngine::eq(*left, *right);
    }
    if (SymEngine::eq(*left, *right)) return true;
    try {
        return SymEngine::is_number_and_zero(*SymEngine::simplify(SymEngine::sub(left, right)));
    } catch (...) {
        return false;
    }
}

/**
 * Evaluate a finite or infinite symbolic limit without leaking backend failures.
 *
 * Args:
 *     root: Limit AST.
 *     bindings: Request and context substitutions.
 *     max_iterations: Derivative budget for finite indeterminate forms.
 *     deadline: Absolute cooperative deadline.
 * Returns:
 *     Exact limit, a proven non-existence result, or no value when the
 *     available rules cannot decide.
 */
LimitSearch analytic_limit(
    const Node &root, const std::map<std::string, Node> &bindings,
    uint32_t max_iterations, std::chrono::steady_clock::time_point deadline) {
    (void)max_iterations;
    if (root.children.size() != 2) return {};
    try {
        const auto direction_marker = root.text.find(':');
        const auto variable_name = root.text.substr(0, direction_marker);
        const auto direction = direction_marker == std::string::npos
                                   ? std::string{} : root.text.substr(direction_marker + 1);
        const auto variable = SymEngine::symbol(symbol_name(variable_name));
        const auto target = SymEngine::parse(to_backend_syntax(root.children[0]));
        const std::string target_text = SymEngine::str(*target);
        const Node &body = root.children[1];
        if (target_text.find("oo") != std::string::npos) {
            const int infinity_sign = target_text.starts_with("-") ? -1 : 1;
            auto info = asymptotic_info(body, symbol_name(variable_name), infinity_sign, bindings);
            if (info.limit) return {info.limit, false};
            if (info.leading && growth_rank(info) > 0) {
                const int sign = numeric_sign(*info.leading);
                if (sign != 0) return {RCP<const Basic>(SymEngine::infty(sign)), false};
            }
            if (info.oscillatory) return {std::nullopt, true};
            try {
                const auto expression = symengine_expression(body, bindings);
                const auto h = fresh_limit_symbol(expression);
                const auto reciprocal = SymEngine::div(
                    SymEngine::integer(infinity_sign), h);
                const auto substituted = expression->subs({{variable, reciprocal}});
                auto outcome = one_sided_limit_series(substituted, h);
                if (outcome.value || outcome.does_not_exist) return outcome;
            } catch (...) {
            }
            return {};
        }
        const auto expression = symengine_expression(body, bindings);
        const auto evaluate_side = [&](int side) -> LimitSearch {
            if (std::chrono::steady_clock::now() >= deadline) return {};
            auto rewritten = expression;
            double target_value = 0.0;
            try {
                target_value = SymEngine::eval_double(*target);
                if (std::isfinite(target_value)) {
                    const double sample = target_value + static_cast<double>(side) * 1e-5 *
                        std::max(1.0, std::abs(target_value));
                    SymEngine::map_basic_basic replacements;
                    collect_abs_replacements(expression, variable, sample, replacements);
                    if (!replacements.empty()) {
                        rewritten = expression->subs(replacements);
                        if (SymEngine::has_symbol(*rewritten, *variable)) {
                            rewritten = SymEngine::simplify(rewritten);
                        }
                    }
                }
            } catch (...) {
            }
            try {
                const auto direct = rewritten->subs({{variable, target}});
                if (finite_backend_value(direct)) return {direct, false};
            } catch (...) {
            }
            try {
                const auto h = fresh_limit_symbol(rewritten);
                const auto offset = SymEngine::add(
                    target, SymEngine::mul(SymEngine::integer(side), h));
                const auto substituted = rewritten->subs({{variable, offset}});
                auto outcome = one_sided_limit_series(substituted, h);
                if (outcome.value || outcome.does_not_exist) return outcome;
            } catch (...) {
            }
            return {};
        };
        std::vector<int> sides;
        if (direction == "+") sides.push_back(1);
        else if (direction == "-") sides.push_back(-1);
        else {
            sides.push_back(1);
            sides.push_back(-1);
        }
        std::vector<LimitSearch> results;
        for (const int side : sides) results.push_back(evaluate_side(side));
        if (results.size() == 1) return results.front();
        const auto &positive = results[0];
        const auto &negative = results[1];
        if (positive.does_not_exist || negative.does_not_exist) {
            return {std::nullopt, true};
        }
        if (positive.value && negative.value) {
            if (same_limit_value(*positive.value, *negative.value)) {
                return {positive.value, false};
            }
            return {std::nullopt, true};
        }
        return {};
    } catch (...) {
    }
    return {};
}

struct NumericIntegrand {
    RCP<const Basic> expression;
    RCP<const SymEngine::Symbol> variable;
    bool failed = false;
};

double numeric_integrand(double value, void *raw) noexcept {
    auto &data = *static_cast<NumericIntegrand *>(raw);
    try {
        return SymEngine::eval_double(*data.expression->subs({{data.variable, SymEngine::real_double(value)}}));
    } catch (...) {
        data.failed = true;
        return std::numeric_limits<double>::quiet_NaN();
    }
}

Evaluation numeric_integral(const Node &root, const std::map<std::string, Node> &bindings,
                            int32_t backend, uint32_t precision) {
    if (root.children.size() != 3 || root.text.starts_with("iint")) {
        return failure(TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION, TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                       "numeric integration requires one finite interval");
    }
    const auto separator = root.text.find(':');
    NumericIntegrand data{symengine_expression(root.children[2], bindings),
                          SymEngine::symbol(symbol_name(root.text.substr(separator + 1))), false};
    const double lower = SymEngine::eval_double(*symengine_expression(root.children[0], bindings));
    const double upper = SymEngine::eval_double(*symengine_expression(root.children[1], bindings));
    // Double-precision quadrature cannot resolve more than max_digits10 digits;
    // clamp the tolerance before it falls below the representable precision.
    // A 1e-12 floor is the practical limit for the fixed GSL/Boost workspaces.
    const double tolerance =
        std::max(1e-12, std::pow(10.0, -static_cast<double>(std::min<uint32_t>(precision, 12))));
    double value = 0.0;
    double error = 0.0;
    std::string backend_name;
    if (backend == TEXSOLVE_INTEGRATION_BOOST_MATH) {
        value = boost::math::quadrature::gauss_kronrod<double, 61>::integrate(
            [&](double x) { return numeric_integrand(x, &data); }, lower, upper, 15, tolerance, &error);
        backend_name = "boost_math";
    } else {
        static std::once_flag gsl_error_handler;
        std::call_once(gsl_error_handler, [] { gsl_set_error_handler_off(); });
        std::unique_ptr<gsl_integration_workspace, decltype(&gsl_integration_workspace_free)> workspace(
            gsl_integration_workspace_alloc(1000), gsl_integration_workspace_free);
        if (!workspace) return failure(TEXSOLVE_STATUS_INTERNAL_ERROR, TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                                       "GSL workspace allocation failed", "gsl");
        gsl_function function{numeric_integrand, &data};
        const int status = gsl_integration_qag(&function, lower, upper, tolerance, tolerance, 1000,
                                               GSL_INTEG_GAUSS61, workspace.get(), &value, &error);
        if (data.failed) return failure(TEXSOLVE_STATUS_NOT_CONVERGED,
            TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE, "numeric integrand evaluation failed", "gsl");
        if (status != GSL_SUCCESS) return failure(TEXSOLVE_STATUS_NOT_CONVERGED,
            TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE, gsl_strerror(status), "gsl");
        backend_name = "gsl";
    }
    if (data.failed || !std::isfinite(value)) return failure(TEXSOLVE_STATUS_NOT_CONVERGED,
        TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE, "numeric integrand evaluation failed", backend_name);
    Evaluation result;
    result.kind = TEXSOLVE_RESULT_REAL;
    result.name = "value";
    result.precision_digits = precision;
    const auto digits = std::min<uint32_t>(precision, std::numeric_limits<double>::max_digits10);
    std::ostringstream rendered;
    rendered << std::setprecision(digits) << value;
    result.approximation = rendered.str();
    result.backend = std::move(backend_name);
    std::ostringstream error_text;
    error_text << std::setprecision(digits) << error;
    result.error_estimate = error_text.str();
    return result;
}

Evaluation failure(int32_t status, int32_t code, std::string message, std::string backend) {
    Evaluation result;
    result.status = status;
    result.diagnostic_code = code;
    result.message = std::move(message);
    result.backend = std::move(backend);
    return result;
}

/** Return whether a scalar AST contains a finite sum or product node. */
bool contains_fold(const Node &node) {
    if (node.kind == NodeKind::Fold) return true;
    return std::any_of(node.children.begin(), node.children.end(), contains_fold);
}

bool contains_factorial(const Node &node) {
    if (node.kind == NodeKind::Call && node.text == "factorial") return true;
    return std::any_of(node.children.begin(), node.children.end(), contains_factorial);
}

/**
 * Convert a scalar AST to SymEngine while evaluating bounded discrete operations.
 *
 * Args:
 *     node: Scalar AST node to convert.
 *     bindings: Request and context substitutions.
 *     locals: Lexically scoped fold indices.
 *     max_iterations: Shared finite-fold iteration budget.
 *     iterations: Iterations consumed by this expression.
 *     deadline: Absolute cooperative deadline.
 *     error: Failure result populated when conversion fails.
 * Returns:
 *     Converted scalar expression, or no value on failure.
 */
std::optional<RCP<const Basic>> scalar_expression(
    const Node &node, const std::map<std::string, Node> &bindings,
    const std::map<std::string, RCP<const Basic>> &locals, uint32_t max_iterations,
    uint64_t &iterations, std::chrono::steady_clock::time_point deadline,
    Evaluation &error) {
    if (std::chrono::steady_clock::now() >= deadline) {
        error = failure(TEXSOLVE_STATUS_DEADLINE_EXCEEDED, TEXSOLVE_DIAGNOSTIC_DEADLINE,
                        "finite fold deadline exceeded", "symengine");
        return std::nullopt;
    }
    if (node.kind == NodeKind::Integer) return SymEngine::parse(node.text);
    if (node.kind == NodeKind::Real) return SymEngine::parse(exact_real_syntax(node.text));
    if (node.kind == NodeKind::Symbol) {
        if (const auto local = locals.find(node.text); local != locals.end()) return local->second;
        if (const auto binding = bindings.find(node.text); binding != bindings.end()) {
            return SymEngine::parse(to_backend_syntax(binding->second));
        }
        return SymEngine::parse(symbol_name(node.text));
    }
    if (node.kind == NodeKind::Fold) {
        if (node.children.size() != 3) {
            error = failure(TEXSOLVE_STATUS_SEMANTIC_ERROR, TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                            "finite fold is incomplete", "symengine");
            return std::nullopt;
        }
        auto lower_value = scalar_expression(node.children[0], bindings, locals, max_iterations,
                                             iterations, deadline, error);
        auto upper_value = scalar_expression(node.children[1], bindings, locals, max_iterations,
                                             iterations, deadline, error);
        if (!lower_value || !upper_value) return std::nullopt;
        const auto exact_integer = [](const RCP<const Basic> &value, int64_t &output) {
            if (!SymEngine::is_a<SymEngine::Integer>(*value)) return false;
            const std::string rendered = SymEngine::str(*value);
            const auto [end, error] = std::from_chars(
                rendered.data(), rendered.data() + rendered.size(), output);
            return error == std::errc{} && end == rendered.data() + rendered.size();
        };
        int64_t lower = 0;
        int64_t upper = 0;
        if (!exact_integer(*lower_value, lower)) {
            error = failure(TEXSOLVE_STATUS_SEMANTIC_ERROR, TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR,
                            "finite fold bounds must evaluate to integers", "symengine");
            return std::nullopt;
        }
        const auto separator = node.text.find(':');
        const std::string variable = separator == std::string::npos ? std::string{} : node.text.substr(separator + 1);
        if (!exact_integer(*upper_value, upper)) {
            const bool symbolic_product = node.text.starts_with("product") && lower == 1 &&
                SymEngine::is_a<SymEngine::Symbol>(**upper_value) &&
                node.children[2].kind == NodeKind::Symbol && node.children[2].text == variable;
            if (!symbolic_product) {
                error = failure(TEXSOLVE_STATUS_SEMANTIC_ERROR, TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR,
                                "finite fold bounds must evaluate to integers", "symengine");
                return std::nullopt;
            }
            return SymEngine::gamma(SymEngine::add(*upper_value, SymEngine::one));
        }
        if (upper < lower) {
            return node.text.starts_with("product") ? RCP<const Basic>(SymEngine::integer(1))
                                                    : RCP<const Basic>(SymEngine::integer(0));
        }
        const long double count = static_cast<long double>(upper) - static_cast<long double>(lower) + 1.0L;
        if (iterations >= max_iterations ||
            count > static_cast<long double>(max_iterations - iterations)) {
            error = failure(TEXSOLVE_STATUS_RESOURCE_LIMIT, TEXSOLVE_DIAGNOSTIC_ITERATION_LIMIT,
                            "finite fold iteration limit exceeded", "symengine");
            return std::nullopt;
        }
        auto accumulator = node.text.starts_with("product") ? RCP<const Basic>(SymEngine::integer(1))
                                                            : RCP<const Basic>(SymEngine::integer(0));
        auto fold_locals = locals;
        for (int64_t value = lower;; ++value) {
            ++iterations;
            fold_locals[variable] = SymEngine::parse(std::to_string(value));
            auto term = scalar_expression(node.children[2], bindings, fold_locals, max_iterations,
                                          iterations, deadline, error);
            if (!term) return std::nullopt;
            accumulator = node.text.starts_with("product")
                              ? SymEngine::mul(accumulator, *term)
                              : SymEngine::add(accumulator, *term);
            if (value == upper) break;
        }
        return accumulator;
    }
    if (node.kind == NodeKind::Unary && node.children.size() == 1) {
        auto child = scalar_expression(node.children[0], bindings, locals, max_iterations,
                                       iterations, deadline, error);
        if (!child) return std::nullopt;
        return node.text == "-" ? SymEngine::neg(*child) : *child;
    }
    if (node.kind == NodeKind::Binary && node.children.size() == 2) {
        auto left = scalar_expression(node.children[0], bindings, locals, max_iterations,
                                      iterations, deadline, error);
        auto right = scalar_expression(node.children[1], bindings, locals, max_iterations,
                                       iterations, deadline, error);
        if (!left || !right) return std::nullopt;
        if (node.text == "+") return SymEngine::add(*left, *right);
        if (node.text == "-") return SymEngine::sub(*left, *right);
        if (node.text == "frac" || node.text == "/") return SymEngine::div(*left, *right);
        if (node.text == "^") return SymEngine::pow(*left, *right);
        return SymEngine::mul(*left, *right);
    }
    if (node.kind == NodeKind::Call) {
        if (node.text == "log" && (node.children.size() == 1 || node.children.size() == 2)) {
            auto value = scalar_expression(node.children[0], bindings, locals, max_iterations,
                                           iterations, deadline, error);
            if (!value) return std::nullopt;
            if (node.children.size() == 1) {
                return SymEngine::log(*value, SymEngine::integer(10));
            }
            auto base = scalar_expression(node.children[1], bindings, locals, max_iterations,
                                          iterations, deadline, error);
            if (!base) return std::nullopt;
            return SymEngine::log(*value, *base);
        }
        if (node.text.size() == 1 &&
            std::isalpha(static_cast<unsigned char>(node.text.front())) &&
            node.children.size() == 1) {
            auto argument = scalar_expression(node.children.front(), bindings, locals, max_iterations,
                                              iterations, deadline, error);
            if (!argument) return std::nullopt;
            return SymEngine::mul(SymEngine::parse(symbol_name(node.text)), *argument);
        }
        if (node.text == "factorial" && node.children.size() == 1) {
            auto argument = scalar_expression(node.children.front(), bindings, locals, max_iterations,
                                              iterations, deadline, error);
            if (!argument) return std::nullopt;
            if (!SymEngine::is_a<SymEngine::Integer>(**argument)) {
                if (SymEngine::is_a_Number(**argument)) {
                    error = failure(TEXSOLVE_STATUS_SEMANTIC_ERROR, TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR,
                                    "factorial requires a nonnegative integer", "symengine");
                    return std::nullopt;
                }
                return SymEngine::parse("factorial(" + SymEngine::str(**argument) + ")");
            }
            const auto &integer = SymEngine::down_cast<const SymEngine::Integer &>(**argument);
            uint64_t value = 0;
            const std::string rendered = SymEngine::str(integer);
            const auto [end, conversion_error] = std::from_chars(
                rendered.data(), rendered.data() + rendered.size(), value);
            if (integer.is_negative()) {
                error = failure(TEXSOLVE_STATUS_SEMANTIC_ERROR, TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR,
                                "factorial requires a nonnegative integer", "symengine");
                return std::nullopt;
            }
            if (conversion_error != std::errc{} || end != rendered.data() + rendered.size() ||
                value > max_iterations || iterations > max_iterations - value) {
                error = failure(TEXSOLVE_STATUS_RESOURCE_LIMIT, TEXSOLVE_DIAGNOSTIC_ITERATION_LIMIT,
                                "factorial iteration limit exceeded", "symengine");
                return std::nullopt;
            }
            iterations += value;
            return SymEngine::factorial(static_cast<unsigned long>(value));
        }
        if (node.text.starts_with("sqrt:") && node.children.size() == 1) {
            const std::string_view degree(node.text.data() + 5, node.text.size() - 5);
            if (const Node *base = odd_root_power_base(node.children.front(), degree);
                base != nullptr && real_symbol(*base, &bindings)) {
                return scalar_expression(*base, bindings, locals, max_iterations, iterations, deadline, error);
            }
            if (is_odd_root_degree(degree)) {
                if (const Node *magnitude = negative_numeric_literal(node.children.front())) {
                    auto positive = scalar_expression(*magnitude, bindings, locals, max_iterations,
                                                      iterations, deadline, error);
                    if (!positive) return std::nullopt;
                    const auto exponent = SymEngine::div(SymEngine::one,
                        SymEngine::integer(std::stoul(std::string(degree))));
                    const auto root = SymEngine::pow(*positive, exponent);
                    return SymEngine::neg(root);
                }
            }
            const Node &radicand = node.children.front();
            if (radicand.kind == NodeKind::Call && radicand.text.starts_with("sqrt:") &&
                radicand.children.size() == 1 && radicand.children.front().kind == NodeKind::Symbol &&
                !bindings.contains(radicand.children.front().text)) {
                auto value = scalar_expression(radicand.children.front(), bindings, locals, max_iterations,
                                               iterations, deadline, error);
                if (!value) return std::nullopt;
                return SymEngine::pow(*value, SymEngine::parse(
                    "1/(" + std::string(degree) + "*" + radicand.text.substr(5) + ")"));
            }
        }
        if (node.text == "sqrt:2" && node.children.size() == 1) {
            const Node &radicand = node.children.front();
            const Node *base = real_symbol_square_base(radicand);
            const Node *numerator = nullptr;
            if (radicand.kind == NodeKind::Binary &&
                (radicand.text == "/" || radicand.text == "frac")) {
                base = real_symbol_square_base(radicand.children[1]);
                numerator = &radicand.children[0];
            }
            if (base != nullptr && !bindings.contains(base->text)) {
                const auto absolute = SymEngine::parse("abs(" + symbol_name(base->text) + ")");
                if (numerator == nullptr) return absolute;
                auto radicand_value = scalar_expression(*numerator, bindings, locals, max_iterations,
                                                        iterations, deadline, error);
                if (!radicand_value) return std::nullopt;
                return SymEngine::div(SymEngine::sqrt(*radicand_value), absolute);
            }
        }
        const std::string function_name = node.text == "ceil" ? "ceiling" : node.text;
        std::string expression = node.text.starts_with("sqrt:") ? "(" : function_name + "(";
        for (std::size_t index = 0; index < node.children.size(); ++index) {
            auto argument = scalar_expression(node.children[index], bindings, locals, max_iterations,
                                              iterations, deadline, error);
            if (!argument) return std::nullopt;
            if (index != 0) expression += ',';
            expression += SymEngine::str(**argument);
        }
        expression += node.text.starts_with("sqrt:") ? ")^(1/" + node.text.substr(5) + ")" : ")";
        return SymEngine::parse(expression);
    }
    error = failure(TEXSOLVE_STATUS_BACKEND_UNSUPPORTED, TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "AST node is not a scalar expression", "symengine");
    return std::nullopt;
}

Evaluation evaluate_fold(const Node &root, bool product, const std::map<std::string, Node> &bindings,
                         uint32_t precision, uint32_t max_iterations,
                         std::chrono::steady_clock::time_point deadline, std::string backend) {
    (void)product;
    uint64_t iterations = 0;
    Evaluation error;
    auto accumulator = scalar_expression(root, bindings, {}, max_iterations, iterations, deadline, error);
    if (!accumulator) return error;
    Evaluation result;
    assign_symengine_scalar(result, **accumulator, precision);
    result.backend = std::move(backend);
    if (root.kind == NodeKind::Fold && root.text.starts_with("product:") && root.children.size() == 3 &&
        root.children[0].kind == NodeKind::Integer && root.children[0].text == "1" &&
        root.children[1].kind == NodeKind::Symbol && root.children[2].kind == NodeKind::Symbol) {
        const std::string variable = root.text.substr(root.text.find(':') + 1);
        const std::string &bound = root.children[1].text;
        if (root.children[2].text == variable && !bindings.contains(bound)) {
            result.domain = bound + " \\in \\mathbb{Z}_{>0}";
        }
    }
    return result;
}

bool try_exact_integer_log(const Node &root, const std::map<std::string, Node> &bindings,
                           RCP<const Basic> &expression) {
    if (root.kind != NodeKind::Call || root.text != "log" ||
        (root.children.size() != 1 && root.children.size() != 2)) {
        return false;
    }
    try {
        const auto value = symengine_expression(root.children[0], bindings);
        const auto base = root.children.size() == 2
            ? symengine_expression(root.children[1], bindings)
            : RCP<const Basic>(SymEngine::integer(10));
        const auto is_rational = [](const RCP<const Basic> &candidate) {
            return SymEngine::is_a<SymEngine::Integer>(*candidate) ||
                   SymEngine::is_a<SymEngine::Rational>(*candidate);
        };
        if (!is_rational(value) || !is_rational(base) ||
            SymEngine::eval_double(*value) <= 0.0 ||
            SymEngine::eval_double(*base) <= 0.0 ||
            SymEngine::eval_double(*base) == 1.0) {
            return false;
        }
        RCP<const Basic> power = SymEngine::one;
        for (int exponent = 0; exponent <= 64; ++exponent) {
            if (SymEngine::eq(*power, *value)) {
                expression = SymEngine::integer(exponent);
                return true;
            }
            power = SymEngine::mul(power, base);
            if (SymEngine::eval_double(*power) > SymEngine::eval_double(*value) * 2.0) break;
        }
        power = SymEngine::one;
        for (int exponent = 1; exponent <= 64; ++exponent) {
            power = SymEngine::div(power, base);
            if (SymEngine::eq(*power, *value)) {
                expression = SymEngine::integer(-exponent);
                return true;
            }
        }
    } catch (...) {
    }
    return false;
}

Evaluation evaluate_symengine(const Node &root, int32_t operation,
                              const std::map<std::string, Node> &bindings, uint32_t precision,
                              uint32_t max_iterations,
                              std::chrono::steady_clock::time_point deadline,
                              int32_t integration_backend) {
    const std::string backend = "symengine";
    if (contains_fold(root) || contains_factorial(root)) {
        return evaluate_fold(root, root.text.starts_with("product"), bindings, precision,
                             max_iterations, deadline, backend);
    }
    if (root.kind == NodeKind::Integral) {
        const auto separator = root.text.find(':');
        const std::string variables = separator == std::string::npos ? "x" : root.text.substr(separator + 1);
        const std::string variable = variables.substr(0, variables.find(','));
        const Node &body = root.children.back();
        auto antiderivative = integrate_simple(body, variable);
        if (!antiderivative && root.children.size() == 3) {
            return numeric_integral(root, bindings, integration_backend == TEXSOLVE_INTEGRATION_AUTO
                                                        ? TEXSOLVE_INTEGRATION_GSL : integration_backend,
                                    precision);
        }
        if (!antiderivative) return failure(TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION,
            TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY, "no analytic antiderivative is available", backend);
        if (variables.find(',') != std::string::npos) {
            const auto second = variables.substr(variables.find(',') + 1);
            const auto lower = SymEngine::parse(to_backend_syntax(root.children[0]));
            const auto upper = SymEngine::parse(to_backend_syntax(root.children[1]));
            const auto first_variable = SymEngine::symbol(variable);
            auto primitive_ast = parse_for_debug(*antiderivative, 128, 50000);
            if (!primitive_ast.ok) return failure(TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY, "multiple integral normalization failed", backend);
            auto primitive = SymEngine::parse(to_backend_syntax(primitive_ast.root));
            const auto bounded = SymEngine::sub(primitive->subs({{first_variable, upper}}),
                                                primitive->subs({{first_variable, lower}}));
            const auto second_variable = SymEngine::symbol(second);
            const auto second_lower = SymEngine::parse(to_backend_syntax(root.children[0]));
            const auto second_upper = SymEngine::parse(to_backend_syntax(root.children[1]));
            auto bounded_latex = SymEngine::latex(*bounded);
            bounded_latex.erase(std::remove_if(bounded_latex.begin(), bounded_latex.end(), [](unsigned char ch) {
                return std::isspace(ch);
            }), bounded_latex.end());
            auto bounded_ast = parse_for_debug(bounded_latex, 128, 50000);
            if (!bounded_ast.ok) return failure(TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                "multiple integral normalization failed: " + bounded_latex, backend);
            auto second_integral = integrate_simple(bounded_ast.root, second);
            if (!second_integral) return failure(TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY, "no analytic multiple integral is available", backend);
            auto second_ast = parse_for_debug(*second_integral, 128, 50000);
            if (!second_ast.ok) return failure(TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY, "multiple integral normalization failed", backend);
            const auto second_primitive = SymEngine::parse(to_backend_syntax(second_ast.root));
            const auto value = SymEngine::sub(second_primitive->subs({{second_variable, second_upper}}),
                                              second_primitive->subs({{second_variable, second_lower}}));
            Evaluation result;
            assign_symengine_scalar(result, *value, precision);
            result.backend = backend;
            return result;
        }
        Evaluation result;
        result.kind = TEXSOLVE_RESULT_SYMBOLIC;
        const auto normalized = normalize_latex_expression(*antiderivative);
        result.exact = normalized ? *normalized : *antiderivative;
        result.backend = backend;
        if (root.children.size() == 3 && variables.find(',') == std::string::npos) {
            auto primitive = SymEngine::parse(to_backend_syntax(body));
            const auto symbol = SymEngine::symbol(variable);
            const auto upper = SymEngine::parse(to_backend_syntax(root.children[1]));
            const auto lower = SymEngine::parse(to_backend_syntax(root.children[0]));
            const auto integrated = SymEngine::parse(to_backend_syntax(parse_for_debug(*antiderivative, 128, 50000).root));
            primitive = SymEngine::sub(integrated->subs({{symbol, upper}}), integrated->subs({{symbol, lower}}));
            const bool non_finite =
                (SymEngine::is_a<SymEngine::Infty>(*primitive) ||
                 SymEngine::is_a<SymEngine::NaN>(*primitive)) ||
                SymEngine::str(*primitive).find("zoo") != std::string::npos;
            if (non_finite) {
                return failure(TEXSOLVE_STATUS_NOT_CONVERGED, TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE,
                               "definite integral diverged or is undefined", backend);
            }
            assign_symengine_scalar(result, *primitive, precision);
        }
        return result;
    }
    if (root.kind == NodeKind::Limit) {
        const auto limited = analytic_limit(root, bindings, max_iterations, deadline);
        if (!limited.value) {
            if (limited.does_not_exist) {
                return failure(TEXSOLVE_STATUS_SEMANTIC_ERROR, TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR,
                               "limit does not exist", backend);
            }
            return failure(TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY, "no analytic limit is available", backend);
        }
        Evaluation result;
        assign_symengine_scalar(result, **limited.value, precision);
        result.backend = backend;
        return result;
    }

    const Node *expression_node = &root;
    std::vector<std::string> derivative_variables;
    if (root.kind == NodeKind::Derivative) {
        expression_node = &root.children.front();
        derivative_variables = variables_from_derivative(root.text);
    }
    RCP<const Basic> expression;
    if (contains_fold(*expression_node)) {
        uint64_t iterations = 0;
        Evaluation error;
        auto expanded = scalar_expression(*expression_node, bindings, {}, max_iterations,
                                          iterations, deadline, error);
        if (!expanded) return error;
        expression = *expanded;
    } else {
        expression = symengine_expression(*expression_node, bindings);
    }
    if (root.kind == NodeKind::Derivative || operation == TEXSOLVE_OPERATION_DIFFERENTIATE) {
        if (derivative_variables.empty()) derivative_variables.push_back("x");
        for (const auto &variable : derivative_variables) {
            expression = expression->diff(SymEngine::symbol(variable));
        }
    } else if (operation == TEXSOLVE_OPERATION_EXPAND) {
        expression = SymEngine::expand(expression);
    } else if (operation == TEXSOLVE_OPERATION_SIMPLIFY) {
        expression = SymEngine::expand(expression);
        expression = cancel_rational_expression(expression);
        expression = reduce_sine_square_identity(expression);
        expression = cancel_rational_expression(expression);
    }
    try_exact_integer_log(root, bindings, expression);
    if (SymEngine::is_a<SymEngine::Pow>(*expression)) {
        const auto &power = SymEngine::down_cast<const SymEngine::Pow &>(*expression);
        if (SymEngine::eq(*power.get_base(), *SymEngine::E)) {
            const auto imaginary_pi = SymEngine::mul(
                SymEngine::rcp_static_cast<const Basic>(SymEngine::I), SymEngine::pi);
            if (SymEngine::eq(*power.get_exp(), *imaginary_pi) ||
                SymEngine::eq(*power.get_exp(), *SymEngine::neg(imaginary_pi))) {
                expression = SymEngine::integer(-1);
            } else if (SymEngine::eq(*power.get_exp(),
                                     *SymEngine::mul(SymEngine::two, imaginary_pi))) {
                expression = SymEngine::one;
            }
        }
    }
    expression = complex_inverse_trig_identity(expression);
    if (SymEngine::is_a<SymEngine::Infty>(*expression) &&
        SymEngine::down_cast<const SymEngine::Infty &>(*expression).is_unsigned_infinity()) {
        return failure(TEXSOLVE_STATUS_SEMANTIC_ERROR, TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR,
                       "division by zero is undefined", backend);
    }
    if (SymEngine::is_a<SymEngine::NaN>(*expression)) {
        return failure(TEXSOLVE_STATUS_SEMANTIC_ERROR, TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR,
                       "expression is undefined", backend);
    }
    Evaluation result;
    assign_symengine_scalar(result, *expression, precision);
    result.backend = backend;
    return result;
}

Evaluation evaluate_ginac(const Node &root, int32_t operation,
                          const std::map<std::string, Node> &bindings, uint32_t precision,
                          uint32_t max_iterations,
                          std::chrono::steady_clock::time_point deadline,
                          int32_t integration_backend) {
    // GiNaC::Digits is process-global, so the lock covers precision selection and evaluation.
    static std::mutex ginac_mutex;
    const std::lock_guard lock(ginac_mutex);
    if (root.kind == NodeKind::Limit) {
        return failure(TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                       TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                       "GiNaC limit evaluation is unavailable", "ginac");
    }
    if (contains_fold(root) || root.kind == NodeKind::Integral) {
        auto result = evaluate_symengine(root, operation, bindings, precision, max_iterations,
                                         deadline, integration_backend);
        result.backend = "ginac";
        return result;
    }
    const Node *expression_node = &root;
    std::vector<std::string> derivative_variables;
    if (root.kind == NodeKind::Derivative) {
        expression_node = &root.children.front();
        derivative_variables = variables_from_derivative(root.text);
    }
    GiNaC::parser parser;
    GiNaC::ex expression = parser(to_backend_syntax(*expression_node, &bindings));
    for (const auto &[name, value] : bindings) {
        expression = expression.subs(parser(symbol_name(name)) == parser(to_backend_syntax(value)));
    }
    if (root.kind == NodeKind::Derivative || operation == TEXSOLVE_OPERATION_DIFFERENTIATE) {
        if (derivative_variables.empty()) derivative_variables.push_back("x");
        for (const auto &variable : derivative_variables) {
            const auto symbol_expression = parser(variable);
            if (!GiNaC::is_a<GiNaC::symbol>(symbol_expression)) {
                throw std::runtime_error("invalid derivative variable");
            }
            expression = expression.diff(GiNaC::ex_to<GiNaC::symbol>(symbol_expression));
        }
    } else if (operation == TEXSOLVE_OPERATION_EXPAND) {
        expression = expression.expand();
    } else if (operation == TEXSOLVE_OPERATION_FACTOR) {
        expression = GiNaC::factor(expression);
    } else if (operation == TEXSOLVE_OPERATION_SIMPLIFY) {
        expression = expression.normal();
        try {
            GiNaC::wildcard argument;
            GiNaC::exmap sine_square;
            sine_square[GiNaC::pow(GiNaC::sin(argument), 2)] =
                GiNaC::numeric(1) - GiNaC::pow(GiNaC::cos(argument), 2);
            expression = expression.subs(sine_square).expand();
        } catch (...) {
        }
    } else {
        expression = expression.normal();
    }
    std::ostringstream latex;
    latex << GiNaC::latex << expression;
    Evaluation result;
    result.exact = latex.str();
    result.kind = TEXSOLVE_RESULT_SYMBOLIC;
    if (GiNaC::is_a<GiNaC::numeric>(expression)) {
        const auto &number = GiNaC::ex_to<GiNaC::numeric>(expression);
        result.kind = number.is_integer() ? TEXSOLVE_RESULT_INTEGER
                    : number.is_rational() ? TEXSOLVE_RESULT_RATIONAL
                    : number.is_real() ? TEXSOLVE_RESULT_REAL : TEXSOLVE_RESULT_COMPLEX;
        if (result.kind == TEXSOLVE_RESULT_COMPLEX) {
            std::ostringstream real;
            std::ostringstream imag;
            real << GiNaC::latex << number.real();
            imag << GiNaC::latex << number.imag();
            result.real_kind = number.real().is_integer() ? TEXSOLVE_RESULT_INTEGER : TEXSOLVE_RESULT_REAL;
            result.imag_kind = number.imag().is_integer() ? TEXSOLVE_RESULT_INTEGER : TEXSOLVE_RESULT_REAL;
            result.real = real.str();
            result.imag = imag.str();
        }
    }
    result.backend = "ginac";
    std::ostringstream approximate;
    GiNaC::Digits = precision;
    approximate << expression.evalf();
    result.approximation = approximate.str();
    return result;
}

}  // namespace

namespace {

bool contains_imaginary_unit(const SymEngine::Basic &expression) {
    if (SymEngine::is_a_Complex(expression)) return true;
    for (const auto &argument : expression.get_args()) {
        if (contains_imaginary_unit(*argument)) return true;
    }
    return false;
}

}  // namespace

std::string symengine_latex(const SymEngine::Basic &expression) {
    std::string rendered = SymEngine::latex(expression);
    if (!contains_imaginary_unit(expression)) return rendered;
    for (std::size_t index = 0; index < rendered.size(); ++index) {
        if (rendered[index] != 'j') continue;
        const bool left_alpha = index > 0 &&
            std::isalpha(static_cast<unsigned char>(rendered[index - 1]));
        const bool right_alpha = index + 1 < rendered.size() &&
            std::isalpha(static_cast<unsigned char>(rendered[index + 1]));
        if (!left_alpha && !right_alpha) rendered[index] = 'i';
    }
    return rendered;
}

std::string to_backend_syntax(const Node &node,
                              const std::map<std::string, Node> *real_bindings) {
    switch (node.kind) {
        case NodeKind::Integer:
            return node.text;
        case NodeKind::Real:
            return exact_real_syntax(node.text);
        case NodeKind::Symbol: return symbol_name(node.text);
        case NodeKind::Unary: return "(" + node.text + to_backend_syntax(node.children.front(), real_bindings) + ")";
        case NodeKind::Binary: {
            const std::string op = node.text == "frac" ? "/" :
                                   (node.text == "implicit" || node.text == "\\cdot" || node.text == "\\times") ? "*" : node.text;
            // Parenthesize each operand: nested powers, subtraction, and
            // division are otherwise re-associated by the backend parser
            // (for example (sqrt(2))^2 would become 2^(1/(2^2))).
            return "((" + to_backend_syntax(node.children[0], real_bindings) + ")" + op + "(" +
                   to_backend_syntax(node.children[1], real_bindings) + "))";
        }
        case NodeKind::Call: {
            if (node.text.starts_with("sqrt:")) {
                const std::string_view degree(node.text.data() + 5, node.text.size() - 5);
                if (is_odd_root_degree(degree)) {
                    if (const Node *magnitude = negative_numeric_literal(node.children.front())) {
                        return "(-(" + to_backend_syntax(*magnitude, real_bindings) + ")^(1/" +
                               std::string(degree) + "))";
                    }
                }
                if (const Node *base = odd_root_power_base(node.children.front(), degree);
                    base != nullptr && real_symbol(*base, real_bindings)) {
                    return to_backend_syntax(*base, real_bindings);
                }
                const Node &radicand = node.children.front();
                if (radicand.kind == NodeKind::Call && radicand.text.starts_with("sqrt:") &&
                    radicand.children.size() == 1 && radicand.children.front().kind == NodeKind::Symbol &&
                    real_bindings != nullptr && !real_bindings->contains(radicand.children.front().text)) {
                    return "(" + to_backend_syntax(radicand.children.front(), real_bindings) + ")^(1/(" +
                           std::string(degree) + "*" + radicand.text.substr(5) + "))";
                }
                if (node.text == "sqrt:2") {
                    const Node &radicand = node.children.front();
                    if (const Node *base = real_symbol_square_base(radicand);
                        base != nullptr && real_bindings != nullptr && !real_bindings->contains(base->text)) {
                        return "abs(" + to_backend_syntax(*base, real_bindings) + ")";
                    }
                    if (radicand.kind == NodeKind::Binary &&
                        (radicand.text == "/" || radicand.text == "frac")) {
                        if (const Node *base = real_symbol_square_base(radicand.children[1]);
                            base != nullptr && real_bindings != nullptr && !real_bindings->contains(base->text)) {
                            return "((" + to_backend_syntax(radicand.children[0], real_bindings) +
                                   ")^(1/2)/abs(" + to_backend_syntax(*base, real_bindings) + "))";
                        }
                    }
                }
                return "(" + to_backend_syntax(node.children.front(), real_bindings) + ")^(1/" +
                       node.text.substr(5) + ")";
            }
            if (node.text == "log" && (node.children.size() == 1 || node.children.size() == 2)) {
                const std::string value = to_backend_syntax(node.children[0], real_bindings);
                const std::string base = node.children.size() == 2
                    ? to_backend_syntax(node.children[1], real_bindings) : "10";
                return "(log(" + value + ")/log(" + base + "))";
            }
            if (node.text.size() == 1 &&
                std::isalpha(static_cast<unsigned char>(node.text.front())) &&
                node.children.size() == 1) {
                return "((" + symbol_name(node.text) + ")*(" +
                       to_backend_syntax(node.children.front(), real_bindings) + "))";
            }
            const std::string function_name = node.text == "ceil" ? "ceiling" : node.text;
            std::string result = function_name + "(";
            for (std::size_t index = 0; index < node.children.size(); ++index) {
                if (index != 0) result += ',';
                result += to_backend_syntax(node.children[index], real_bindings);
            }
            return result + ')';
        }
        default: throw std::invalid_argument("AST node is not a scalar expression");
    }
}

Evaluation evaluate(const Node &root, int32_t operation, int32_t symbolic_backend,
                    const std::map<std::string, Node> &bindings, uint32_t precision_digits,
                    uint32_t max_iterations, uint32_t deadline_ms, int32_t integration_backend) {
    try {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(deadline_ms);
        const int32_t selected = symbolic_backend == TEXSOLVE_SYMBOLIC_AUTO
                                     ? (operation == TEXSOLVE_OPERATION_FACTOR
                                            ? TEXSOLVE_SYMBOLIC_GINAC
                                            : TEXSOLVE_SYMBOLIC_SYMENGINE)
                                     : symbolic_backend;
        if (selected == TEXSOLVE_SYMBOLIC_SYMENGINE) {
            if (operation == TEXSOLVE_OPERATION_FACTOR) {
                return failure(TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                               TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                               "SymEngine does not provide polynomial factorization", "symengine");
            }
            return evaluate_symengine(root, operation, bindings, precision_digits, max_iterations,
                                      deadline, integration_backend);
        }
        if (selected == TEXSOLVE_SYMBOLIC_GINAC) {
            return evaluate_ginac(root, operation, bindings, precision_digits, max_iterations,
                                  deadline, integration_backend);
        }
        return failure(TEXSOLVE_STATUS_INVALID_ARGUMENT, TEXSOLVE_DIAGNOSTIC_BACKEND_MISSING,
                       "unknown symbolic backend");
    } catch (const std::exception &error) {
        return failure(TEXSOLVE_STATUS_BACKEND_UNSUPPORTED, TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                       error.what(), symbolic_backend == TEXSOLVE_SYMBOLIC_GINAC ? "ginac" : "symengine");
    }
}

}  // namespace texsolve
