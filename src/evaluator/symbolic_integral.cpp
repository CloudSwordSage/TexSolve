#include "texsolve/evaluator/symbolic_integral.hpp"
#include "texsolve/evaluator/common.hpp"
#include <algorithm>
#include <charconv>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace texsolve::evaluator {

    namespace {
        std::string node_latex(const Node & node) {
            try {
                if (node.kind == NodeKind::Call && node.text == "factorial" &&
                    node.children.size() == 1 &&
                    node.children.front().kind == NodeKind::Integer) {
                    const std::string & digits = node.children.front().text;
                    unsigned long value = 0;
                    const auto [end, error] = std::from_chars(
                        digits.data(),
                        digits.data() + digits.size(),
                        value
                    );
                    if (error == std::errc{} &&
                        end == digits.data() + digits.size() && value <= 20) {
                        return strip_latex_spaces(
                            symengine_latex(*SymEngine::factorial(value))
                        );
                    }
                }
                std::string result =
                    symengine_latex(*SymEngine::parse(to_backend_syntax(node)));
                return strip_latex_spaces(std::move(result));
            } catch (const std::exception &) {
                return to_backend_syntax(node);
            }
        }

        bool contains_variable_named(
            const Node & node,
            std::string_view variable
        ) {
            if (node.kind == NodeKind::Symbol &&
                symbol_name(node.text) == variable)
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
                       candidate.text == "^" &&
                       candidate.children.size() == 2 &&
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

        bool is_negative_even_root(const Node & node) {
            return node.kind == NodeKind::Call &&
                   node.text.starts_with(kSqrtPrefix) &&
                   node.children.size() == 1 &&
                   !is_odd_root_degree(
                       std::string_view(node.text).substr(kSqrtPrefix.size())
                   ) &&
                   negative_numeric_literal(node.children.front()) != nullptr;
        }

        std::optional<std::string> integrate_variable_power(
            const Node & base,
            const Node & exponent,
            const std::string & variable
        ) {
            if (base.kind == NodeKind::Symbol &&
                symbol_name(base.text) == variable &&
                exponent.kind == NodeKind::Integer) {
                const int power = std::stoi(exponent.text);
                if (power == -1)
                    return "\\ln{" + variable + "}";
                return "\\frac{" + variable + "^{" + std::to_string(power + 1) +
                       "}}{" + std::to_string(power + 1) + "}";
            }
            if (base.kind == NodeKind::Call &&
                (base.text == "sin" || base.text == "cos") &&
                base.children.size() == 1 &&
                base.children[0].kind == NodeKind::Symbol &&
                symbol_name(base.children[0].text) == variable &&
                exponent.kind == NodeKind::Integer && exponent.text == "2") {
                if (base.text == "cos") {
                    return "\\frac{" + variable + "}{2}+\\frac{\\sin{2" +
                           variable + "}}{4}";
                }
                return "\\frac{" + variable + "}{2}-\\frac{\\sin{2" + variable +
                       "}}{4}";
            }
            return std::nullopt;
        }

        std::optional<std::string> integrate_exponential_power(
            const Node & base,
            const Node & exponent,
            const std::string & variable
        ) {
            if (base.kind != NodeKind::Symbol || base.text != "e")
                return std::nullopt;
            if (exponent.kind == NodeKind::Symbol &&
                symbol_name(exponent.text) == variable) {
                return "e^{" + variable + "}";
            }
            if (exponent.kind == NodeKind::Binary &&
                is_product_operator(exponent.text) &&
                exponent.children.size() == 2) {
                const bool left_has_variable =
                    contains_variable_named(exponent.children[0], variable);
                const bool right_has_variable =
                    contains_variable_named(exponent.children[1], variable);
                if (left_has_variable != right_has_variable) {
                    const Node & constant = left_has_variable
                                                ? exponent.children[1]
                                                : exponent.children[0];
                    return "\\frac{e^{" + node_latex(exponent) + "}}{" +
                           node_latex(constant) + "}";
                }
            }
            if (exponent.kind == NodeKind::Unary && exponent.text == "-" &&
                exponent.children.size() == 1 &&
                exponent.children[0].kind == NodeKind::Symbol &&
                symbol_name(exponent.children[0].text) == variable) {
                return "-e^{-" + variable + "}";
            }
            return std::nullopt;
        }

        std::optional<std::string> integrate_power(
            const Node & node,
            const std::string & variable
        ) {
            if (node.kind != NodeKind::Binary || node.text != "^" ||
                node.children.size() != 2) {
                return std::nullopt;
            }
            const Node & base = node.children[0];
            const Node & exponent = node.children[1];
            if (auto result =
                    integrate_variable_power(base, exponent, variable))
                return result;
            return integrate_exponential_power(base, exponent, variable);
        }

        std::optional<std::string> integrate_sum(
            const Node & node,
            const std::string & variable
        ) {
            if (node.kind != NodeKind::Binary ||
                (node.text != "+" && node.text != "-") ||
                node.children.size() != 2) {
                return std::nullopt;
            }
            auto left = integrate_simple(node.children[0], variable);
            auto right = integrate_simple(node.children[1], variable);
            if (left && right)
                return *left + node.text + *right;
            return std::nullopt;
        }

        std::optional<std::string> integrate_product(
            const Node & node,
            const std::string & variable
        ) {
            if (node.kind != NodeKind::Binary ||
                !is_product_operator(node.text))
                return std::nullopt;
            const auto is_variable_symbol = [&](const Node & candidate) {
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
            const bool left_has_variable =
                contains_variable_named(node.children[0], variable);
            const bool right_has_variable =
                contains_variable_named(node.children[1], variable);
            if (left_has_variable != right_has_variable) {
                const Node & constant =
                    left_has_variable ? node.children[1] : node.children[0];
                const Node & dependent =
                    left_has_variable ? node.children[0] : node.children[1];
                if (auto integrated = integrate_simple(dependent, variable)) {
                    return "\\left(" + node_latex(constant) +
                           "\\right)\\cdot\\left(" + *integrated + "\\right)";
                }
            }
            return std::nullopt;
        }

        std::optional<std::string> integrate_quotient(
            const Node & node,
            const std::string & variable
        ) {
            if (node.kind != NodeKind::Binary ||
                (node.text != "frac" && node.text != "/") ||
                node.children.size() != 2) {
                return std::nullopt;
            }
            const Node & numerator = node.children[0];
            const Node & denominator = node.children[1];
            if (is_one_literal(numerator) &&
                denominator.kind == NodeKind::Symbol &&
                symbol_name(denominator.text) == variable) {
                return "\\ln{" + variable + "}";
            }
            if (is_one_literal(numerator) &&
                is_x_squared_plus_one(denominator, variable)) {
                return "\\arctan{" + variable + "}";
            }
            if (!contains_variable_named(denominator, variable)) {
                if (auto integrated = integrate_simple(numerator, variable)) {
                    return "\\left(" + *integrated + "\\right)/\\left(" +
                           node_latex(denominator) + "\\right)";
                }
            }
            return std::nullopt;
        }

        std::optional<std::string> integrate_call(
            const Node & node,
            const std::string & variable
        ) {
            if (node.kind != NodeKind::Call || node.children.size() < 1)
                return std::nullopt;
            const Node & argument = node.children[0];
            if (argument.kind != NodeKind::Symbol ||
                symbol_name(argument.text) != variable) {
                return std::nullopt;
            }
            if (node.text == "sin")
                return "-\\cos{" + variable + "}";
            if (node.text == "cos")
                return "\\sin{" + variable + "}";
            if (node.text == "exp")
                return "\\exp{" + variable + "}";
            if (node.text == "ln")
                return variable + "\\cdot\\ln{" + variable + "}-" + variable;
            if (node.text == "log") {
                std::string base = "10";
                if (node.children.size() == 2) {
                    if (contains_variable_named(node.children[1], variable))
                        return std::nullopt;
                    base = node_latex(node.children[1]);
                }
                return "\\frac{" + variable + "\\cdot\\ln{" + variable + "}-" +
                       variable + "}{\\ln{" + base + "}}";
            }
            return std::nullopt;
        }

        std::optional<std::string> integrate_unary(
            const Node & node,
            const std::string & variable
        ) {
            if (node.kind != NodeKind::Unary || node.text != "-" ||
                node.children.size() != 1) {
                return std::nullopt;
            }
            if (auto inner =
                    integrate_simple(node.children.front(), variable)) {
                return "-\\left(" + *inner + "\\right)";
            }
            return std::nullopt;
        }

        std::optional<std::string> integrate_binary(
            const Node & node,
            const std::string & variable
        ) {
            if (node.kind != NodeKind::Binary)
                return std::nullopt;
            if (node.text == "^" && node.children.size() == 2) {
                if (auto result = integrate_power(node, variable))
                    return result;
            }
            if ((node.text == "+" || node.text == "-") &&
                node.children.size() == 2) {
                return integrate_sum(node, variable);
            }
            if (is_product_operator(node.text)) {
                if (auto result = integrate_product(node, variable))
                    return result;
            }
            if ((node.text == "frac" || node.text == "/") &&
                node.children.size() == 2) {
                return integrate_quotient(node, variable);
            }
            return std::nullopt;
        }
    } // namespace

    std::optional<std::string> integrate_simple(
        const Node & node,
        const std::string & variable
    ) {
        const bool has_negative_even_root = is_negative_even_root(node);
        if (!contains_variable_named(node, variable) &&
            !has_negative_even_root) {
            return node_latex(node) + "\\cdot " + variable;
        }
        if (node.kind == NodeKind::Symbol &&
            symbol_name(node.text) == variable) {
            return "\\frac{" + variable + "^{2}}{2}";
        }
        if (node.kind == NodeKind::Unary && node.text == "-" &&
            node.children.size() == 1) {
            return integrate_unary(node, variable);
        }
        if (node.kind == NodeKind::Binary) {
            return integrate_binary(node, variable);
        }
        if (node.kind == NodeKind::Call && node.children.size() >= 1) {
            return integrate_call(node, variable);
        }
        return std::nullopt;
    }

} // namespace texsolve::evaluator
