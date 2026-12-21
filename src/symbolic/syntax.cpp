#include "texsolve/symbolic/syntax.hpp"

#include <symengine/basic.h>
#include <symengine/complex.h>
#include <symengine/integer.h>
#include <symengine/number.h>
#include <symengine/printers.h>
#include <symengine/rational.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "common/texsolve.h"

namespace texsolve::symbolic {

    namespace {
        constexpr std::string_view kOperatorNamePrefix = "operatorname{";
        constexpr std::string_view kPartialPrefix = "\\partial";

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

        bool contains_imaginary_unit(const SymEngine::Basic & expression) {
            if (SymEngine::is_a_Complex(expression))
                return true;
            for (const auto & argument : expression.get_args()) {
                if (contains_imaginary_unit(*argument))
                    return true;
            }
            return false;
        }

        std::optional<std::string> backend_square_root_simplification(
            const Node & node,
            const Node & radicand,
            const std::map<std::string, Node> * real_bindings
        ) {
            if (node.text != "sqrt:2")
                return std::nullopt;
            if (const Node * base = real_symbol_square_base(radicand);
                base != nullptr && real_bindings != nullptr &&
                !real_bindings->contains(base->text)) {
                return "abs(" + to_backend_syntax(*base, real_bindings) + ")";
            }
            if (radicand.kind == NodeKind::Binary &&
                (radicand.text == "/" || radicand.text == "frac")) {
                if (const Node * base =
                        real_symbol_square_base(radicand.children[1]);
                    base != nullptr && real_bindings != nullptr &&
                    !real_bindings->contains(base->text)) {
                    return "((" +
                           to_backend_syntax(
                               radicand.children[0],
                               real_bindings
                           ) +
                           ")^(1/2)/abs(" +
                           to_backend_syntax(*base, real_bindings) + "))";
                }
            }
            return std::nullopt;
        }

        std::optional<std::string> backend_odd_root_syntax(
            const Node & node,
            std::string_view degree,
            const std::map<std::string, Node> * real_bindings
        ) {
            if (is_odd_root_degree(degree)) {
                if (const Node * magnitude =
                        negative_numeric_literal(node.children.front())) {
                    return "(-(" +
                           to_backend_syntax(*magnitude, real_bindings) +
                           ")^(1/" + std::string(degree) + "))";
                }
            }
            if (const Node * base =
                    odd_root_power_base(node.children.front(), degree);
                base != nullptr && real_symbol(*base, real_bindings)) {
                return to_backend_syntax(*base, real_bindings);
            }
            return std::nullopt;
        }

        std::optional<std::string> backend_nested_root_syntax(
            const Node & radicand,
            std::string_view degree,
            const std::map<std::string, Node> * real_bindings
        ) {
            if (radicand.kind != NodeKind::Call ||
                !radicand.text.starts_with(kSqrtPrefix) ||
                radicand.children.size() != 1 ||
                radicand.children.front().kind != NodeKind::Symbol ||
                real_bindings == nullptr ||
                real_bindings->contains(radicand.children.front().text)) {
                return std::nullopt;
            }
            return "(" +
                   to_backend_syntax(radicand.children.front(), real_bindings) +
                   ")^(1/(" + std::string(degree) + "*" +
                   radicand.text.substr(kSqrtPrefix.size()) + "))";
        }

        std::string backend_root_syntax(
            const Node & node,
            const std::map<std::string, Node> * real_bindings
        ) {
            const std::string_view degree(
                node.text.data() + kSqrtPrefix.size(),
                node.text.size() - kSqrtPrefix.size()
            );
            if (auto odd = backend_odd_root_syntax(node, degree, real_bindings))
                return *odd;
            const Node & radicand = node.children.front();
            if (auto nested =
                    backend_nested_root_syntax(radicand, degree, real_bindings))
                return *nested;
            if (auto simplified = backend_square_root_simplification(
                    node,
                    radicand,
                    real_bindings
                )) {
                return *simplified;
            }
            return "(" + to_backend_syntax(radicand, real_bindings) + ")^(1/" +
                   node.text.substr(kSqrtPrefix.size()) + ")";
        }

        std::string backend_call_syntax(
            const Node & node,
            const std::map<std::string, Node> * real_bindings
        ) {
            if (node.text.starts_with(kSqrtPrefix)) {
                return backend_root_syntax(node, real_bindings);
            }
            if (node.text == "log" &&
                (node.children.size() == 1 || node.children.size() == 2)) {
                const std::string value =
                    to_backend_syntax(node.children[0], real_bindings);
                const std::string base =
                    node.children.size() == 2
                        ? to_backend_syntax(node.children[1], real_bindings)
                        : "10";
                return "(log(" + value + ")/log(" + base + "))";
            }
            if (node.text.size() == 1 &&
                std::isalpha(static_cast<unsigned char>(node.text.front())) &&
                node.children.size() == 1) {
                return "((" + symbol_name(node.text) + ")*(" +
                       to_backend_syntax(node.children.front(), real_bindings) +
                       "))";
            }
            const std::string function_name =
                node.text == "ceil" ? "ceiling" : node.text;
            std::string result = function_name + "(";
            for (std::size_t index = 0; index < node.children.size(); ++index) {
                if (index != 0)
                    result += ',';
                result +=
                    to_backend_syntax(node.children[index], real_bindings);
            }
            return result + ')';
        }
    } // namespace

    /** Convert a finite decimal literal to exact backend arithmetic. */
    std::string exact_real_syntax(std::string_view value) {
        const auto exponent = value.find_first_of("eE");
        const auto mantissa = value.substr(0, exponent);
        const auto point = mantissa.find('.');
        std::string digits(mantissa);
        if (point != std::string_view::npos)
            digits.erase(point, 1);
        const auto first_nonzero = digits.find_first_not_of('0');
        digits = first_nonzero == std::string_view::npos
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

    bool real_symbol(
        const Node & symbol,
        const std::map<std::string, Node> * bindings
    ) {
        if (bindings == nullptr)
            return false;
        const auto binding = bindings->find(symbol.text);
        return binding == bindings->end() || is_provably_real(binding->second);
    }

    std::string symengine_latex(const SymEngine::Basic & expression) {
        std::string rendered = SymEngine::latex(expression);
        if (!contains_imaginary_unit(expression))
            return rendered;
        for (std::size_t index = 0; index < rendered.size(); ++index) {
            if (rendered[index] != 'j')
                continue;
            const bool left_alpha =
                index > 0 &&
                std::isalpha(static_cast<unsigned char>(rendered[index - 1]));
            const bool right_alpha =
                index + 1 < rendered.size() &&
                std::isalpha(static_cast<unsigned char>(rendered[index + 1]));
            if (!left_alpha && !right_alpha)
                rendered[index] = 'i';
        }
        return rendered;
    }

    std::string to_backend_syntax(
        const Node & node,
        const std::map<std::string, Node> * real_bindings
    ) {
        switch (node.kind) {
            case NodeKind::Integer:
                return node.text;
            case NodeKind::Real:
                return exact_real_syntax(node.text);
            case NodeKind::Symbol:
                return symbol_name(node.text);
            case NodeKind::Unary:
                return "(" + node.text +
                       to_backend_syntax(node.children.front(), real_bindings) +
                       ")";
            case NodeKind::Binary: {
                const std::string op = node.text == "frac" ? "/"
                                       : is_product_operator(node.text)
                                           ? "*"
                                           : node.text;
                // Parenthesize each operand: nested powers, subtraction, and
                // division are otherwise re-associated by the backend parser.
                return "((" +
                       to_backend_syntax(node.children[0], real_bindings) +
                       ")" + op + "(" +
                       to_backend_syntax(node.children[1], real_bindings) +
                       "))";
            }
            case NodeKind::Call:
                return backend_call_syntax(node, real_bindings);
            default:
                throw std::invalid_argument(
                    "AST node is not a scalar expression"
                );
        }
    }

    int classify_symengine_scalar(const SymEngine::Basic & expression) {
        if (SymEngine::is_a<SymEngine::Integer>(expression))
            return TEXSOLVE_RESULT_INTEGER;
        if (SymEngine::is_a<SymEngine::Rational>(expression))
            return TEXSOLVE_RESULT_RATIONAL;
        if (SymEngine::is_a_Complex(expression))
            return TEXSOLVE_RESULT_COMPLEX;
        return SymEngine::is_a_Number(expression) ? TEXSOLVE_RESULT_REAL
                                                  : TEXSOLVE_RESULT_SYMBOLIC;
    }

} // namespace texsolve::symbolic
