#include "texsolve/evaluator/asymptotic.hpp"
#include "texsolve/evaluator/common.hpp"
#include <charconv>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace texsolve::evaluator {

    namespace {
        AsymptoticInfo finite_asymptotic(const RCP<const Basic> & value) {
            return {GrowthClass::Bounded, 0, value, std::nullopt};
        }
    } // namespace

    RCP<const Basic> integer_basic(int value) {
        return RCP<const Basic>(SymEngine::integer(value));
    }

    namespace {
        AsymptoticInfo bounded_asymptotic(bool oscillatory = false) {
            return {
                GrowthClass::Bounded,
                0,
                std::nullopt,
                std::nullopt,
                oscillatory
            };
        }

        AsymptoticInfo unknown_asymptotic(bool oscillatory = false) {
            return {
                GrowthClass::Unknown,
                0,
                std::nullopt,
                std::nullopt,
                oscillatory
            };
        }

        AsymptoticInfo logarithmic_asymptotic() {
            return {
                GrowthClass::Logarithmic,
                0,
                std::nullopt,
                integer_basic(1)
            };
        }

        AsymptoticInfo exponential_asymptotic() {
            return {
                GrowthClass::Exponential,
                0,
                std::nullopt,
                integer_basic(1)
            };
        }
    } // namespace

    int growth_rank(const AsymptoticInfo & value) {
        switch (value.growth) {
            case GrowthClass::Bounded:
                return 0;
            case GrowthClass::Logarithmic:
                return 1;
            case GrowthClass::Polynomial:
                return 2;
            case GrowthClass::Exponential:
                return 3;
            case GrowthClass::Unknown:
                return -1;
        }
        return -1;
    }

    namespace {
        int compare_growth(
            const AsymptoticInfo & left,
            const AsymptoticInfo & right
        ) {
            // Unknown growth is incomparable; callers must keep the result
            // unknown.
            if (left.growth == GrowthClass::Unknown ||
                right.growth == GrowthClass::Unknown)
                return 0;
            const int rank_difference = growth_rank(left) - growth_rank(right);
            if (rank_difference != 0)
                return rank_difference < 0 ? -1 : 1;
            if (left.growth == GrowthClass::Polynomial &&
                left.degree != right.degree) {
                return left.degree < right.degree ? -1 : 1;
            }
            return 0;
        }
    } // namespace

    int numeric_sign(const RCP<const Basic> & value) {
        try {
            const double number = SymEngine::eval_double(*value);
            return (number > 0.0) - (number < 0.0);
        } catch (...) {
            return 0;
        }
    }

    namespace {
        AsymptoticInfo negate_asymptotic(AsymptoticInfo value) {
            if (value.limit)
                value.limit = SymEngine::neg(*value.limit);
            if (value.leading)
                value.leading = SymEngine::neg(*value.leading);
            return value;
        }
    } // namespace

    /**
     * Recursively infer finite limits and coarse growth at signed infinity.
     *
     * Args:
     *     node: Scalar AST to analyze.
     *     context: Limit variable spelling, infinity direction, and
     * bindings. Returns: Known limit and growth information; Unknown when
     * no safe rule applies.
     */
    AsymptoticInfo asymptotic_info(
        const Node & node,
        const AsymptoticContext & context
    );

    namespace {
        AsymptoticInfo symbol_asymptotic(
            const Node & node,
            const AsymptoticContext & context
        ) {
            if (symbol_name(node.text) == context.variable) {
                return {
                    GrowthClass::Polynomial,
                    1,
                    std::nullopt,
                    integer_basic(context.infinity_sign)
                };
            }
            if (const auto binding = context.bindings.find(node.text);
                binding != context.bindings.end()) {
                return asymptotic_info(binding->second, context);
            }
            return finite_asymptotic(
                symengine_expression(node, context.bindings)
            );
        }

        AsymptoticInfo call_with_finite_limit(
            const Node & node,
            const AsymptoticInfo & argument
        ) {
            try {
                if (node.text == "ln") {
                    return finite_asymptotic(SymEngine::log(*argument.limit));
                }
                if (node.text == "log") {
                    return finite_asymptotic(
                        SymEngine::div(
                            SymEngine::log(*argument.limit),
                            SymEngine::log(SymEngine::integer(10))
                        )
                    );
                }
                const std::string function = node.text;
                return finite_asymptotic(
                    SymEngine::parse(
                        function + "(" + SymEngine::str(**argument.limit) + ")"
                    )
                );
            } catch (...) {
                return {};
            }
        }

        AsymptoticInfo call_infinite_limit_asymptotic(
            const Node & node,
            const AsymptoticInfo & argument,
            bool trigonometric
        ) {
            if (node.text == "tanh") {
                const auto & infinity =
                    SymEngine::down_cast<const SymEngine::Infty &>(
                        **argument.limit
                    );
                return finite_asymptotic(
                    integer_basic(infinity.is_negative_infinity() ? -1 : 1)
                );
            }
            if (trigonometric)
                return bounded_asymptotic(true);
            return {};
        }

        AsymptoticInfo call_without_limit_asymptotic(
            const Node & node,
            const AsymptoticInfo & argument,
            bool trigonometric
        ) {
            if (trigonometric)
                return bounded_asymptotic(true);
            if (node.text == "tanh") {
                if (argument.oscillatory)
                    return bounded_asymptotic(true);
                if (argument.leading) {
                    const int sign = numeric_sign(*argument.leading);
                    if (sign != 0)
                        return finite_asymptotic(integer_basic(sign));
                }
                return bounded_asymptotic();
            }
            if (node.text == "ln" || node.text == "log") {
                if (growth_rank(argument) > 0)
                    return logarithmic_asymptotic();
                return {};
            }
            if (node.text == "exp" && argument.leading) {
                const int sign = numeric_sign(*argument.leading);
                if (sign < 0)
                    return finite_asymptotic(integer_basic(0));
                if (sign > 0)
                    return exponential_asymptotic();
            }
            return {};
        }

        AsymptoticInfo call_asymptotic(
            const Node & node,
            const Node & child,
            const AsymptoticContext & context
        ) {
            auto argument = asymptotic_info(child, context);
            const bool trigonometric =
                node.text == "sin" || node.text == "cos" || node.text == "tan";
            if (argument.limit) {
                if (SymEngine::is_a<SymEngine::Infty>(**argument.limit)) {
                    return call_infinite_limit_asymptotic(
                        node,
                        argument,
                        trigonometric
                    );
                }
                return call_with_finite_limit(node, argument);
            }
            return call_without_limit_asymptotic(node, argument, trigonometric);
        }

        AsymptoticInfo additive_asymptotic(
            std::string_view op,
            AsymptoticInfo left,
            AsymptoticInfo right
        ) {
            if (left.limit && right.limit) {
                return finite_asymptotic(
                    op == "+" ? SymEngine::add(*left.limit, *right.limit)
                              : SymEngine::sub(*left.limit, *right.limit)
                );
            }
            const int comparison = compare_growth(left, right);
            if (comparison > 0)
                return left;
            if (comparison < 0)
                return op == "-" ? negate_asymptotic(std::move(right)) : right;
            if (left.growth == GrowthClass::Polynomial && left.leading &&
                right.leading) {
                auto leading =
                    op == "+" ? SymEngine::add(*left.leading, *right.leading)
                              : SymEngine::sub(*left.leading, *right.leading);
                if (!SymEngine::is_number_and_zero(*leading)) {
                    return {
                        GrowthClass::Polynomial,
                        left.degree,
                        std::nullopt,
                        leading
                    };
                }
            }
            return left.growth == GrowthClass::Bounded
                       ? bounded_asymptotic(
                             left.oscillatory || right.oscillatory
                         )
                       : unknown_asymptotic(
                             left.oscillatory || right.oscillatory
                         );
        }

        AsymptoticInfo limit_power_asymptotic(
            const AsymptoticInfo & left,
            int exponent
        ) {
            if (exponent < 0 && SymEngine::is_number_and_zero(**left.limit))
                return {};
            return finite_asymptotic(
                SymEngine::pow(*left.limit, SymEngine::integer(exponent))
            );
        }

        AsymptoticInfo polynomial_power_asymptotic(
            const AsymptoticInfo & left,
            int exponent
        ) {
            return {
                GrowthClass::Polynomial,
                left.degree * exponent,
                std::nullopt,
                left.leading ? std::optional<RCP<const Basic>>(SymEngine::pow(
                                   *left.leading,
                                   SymEngine::integer(exponent)
                               ))
                             : std::nullopt
            };
        }

        AsymptoticInfo integer_power_asymptotic(
            const Node & exponent_node,
            int exponent_sign,
            AsymptoticInfo left
        ) {
            int exponent = 0;
            const auto [end, error] = std::from_chars(
                exponent_node.text.data(),
                exponent_node.text.data() + exponent_node.text.size(),
                exponent
            );
            if (error != std::errc{} ||
                end != exponent_node.text.data() + exponent_node.text.size()) {
                return {};
            }
            exponent *= exponent_sign;
            if (left.limit)
                return limit_power_asymptotic(left, exponent);
            if (exponent == 0)
                return finite_asymptotic(integer_basic(1));
            if (exponent < 0 && growth_rank(left) > 0) {
                return finite_asymptotic(integer_basic(0));
            }
            if (exponent > 0 && left.growth == GrowthClass::Polynomial) {
                return polynomial_power_asymptotic(left, exponent);
            }
            return {};
        }

        AsymptoticInfo symbolic_power_asymptotic(
            const AsymptoticInfo & left,
            const AsymptoticInfo & right
        ) {
            if (!left.limit)
                return {};
            if (right.limit) {
                try {
                    return finite_asymptotic(
                        SymEngine::pow(*left.limit, *right.limit)
                    );
                } catch (const std::exception &) {
                    return {};
                }
            }
            if (!right.oscillatory && right.leading && growth_rank(right) > 0) {
                const int exponent_direction = numeric_sign(*right.leading);
                if (exponent_direction != 0) {
                    try {
                        const double base_value =
                            SymEngine::eval_double(**left.limit);
                        if (std::isfinite(base_value) && base_value > 0.0) {
                            if (base_value > 1.0) {
                                if (exponent_direction > 0)
                                    return exponential_asymptotic();
                                return finite_asymptotic(integer_basic(0));
                            }
                            if (base_value < 1.0) {
                                if (exponent_direction > 0)
                                    return finite_asymptotic(integer_basic(0));
                                return exponential_asymptotic();
                            }
                        }
                    } catch (const std::exception &) {
                        return {};
                    }
                }
            }
            return {};
        }

        AsymptoticInfo power_asymptotic(
            const Node & node,
            AsymptoticInfo left,
            AsymptoticInfo right
        ) {
            const Node * exponent_node = &node.children[1];
            int exponent_sign = 1;
            if (exponent_node->kind == NodeKind::Unary &&
                exponent_node->text == "-" &&
                exponent_node->children.size() == 1) {
                exponent_sign = -1;
                exponent_node = &exponent_node->children.front();
            }
            if (exponent_node->kind == NodeKind::Integer) {
                return integer_power_asymptotic(
                    *exponent_node,
                    exponent_sign,
                    std::move(left)
                );
            }
            return symbolic_power_asymptotic(left, right);
        }

        AsymptoticInfo quotient_asymptotic(
            AsymptoticInfo left,
            const AsymptoticInfo & right
        ) {
            if (right.limit && !SymEngine::is_number_and_zero(**right.limit)) {
                if (left.limit)
                    return finite_asymptotic(
                        SymEngine::div(*left.limit, *right.limit)
                    );
                if (left.leading)
                    left.leading = SymEngine::div(*left.leading, *right.limit);
                return left;
            }
            const int comparison = compare_growth(left, right);
            if (comparison < 0)
                return finite_asymptotic(integer_basic(0));
            if (comparison == 0 && left.growth == GrowthClass::Polynomial &&
                left.leading && right.leading) {
                return finite_asymptotic(
                    SymEngine::div(*left.leading, *right.leading)
                );
            }
            if (comparison > 0 && left.growth == GrowthClass::Polynomial &&
                right.growth == GrowthClass::Polynomial && left.leading &&
                right.leading) {
                return {
                    GrowthClass::Polynomial,
                    left.degree - right.degree,
                    std::nullopt,
                    SymEngine::div(*left.leading, *right.leading)
                };
            }
            return {};
        }

        AsymptoticInfo oscillatory_product_asymptotic(
            const AsymptoticInfo & left,
            const AsymptoticInfo & right
        ) {
            const auto & other = left.oscillatory ? right : left;
            if (other.limit) {
                if (SymEngine::is_number_and_zero(**other.limit)) {
                    return finite_asymptotic(integer_basic(0));
                }
                return bounded_asymptotic(true);
            }
            if (other.growth == GrowthClass::Bounded)
                return bounded_asymptotic(true);
            return unknown_asymptotic(true);
        }

        AsymptoticInfo polynomial_product_asymptotic(
            const AsymptoticInfo & left,
            const AsymptoticInfo & right
        ) {
            return {
                GrowthClass::Polynomial,
                left.degree + right.degree,
                std::nullopt,
                left.leading && right.leading
                    ? std::optional<RCP<const Basic>>(
                          SymEngine::mul(*left.leading, *right.leading)
                      )
                    : std::nullopt
            };
        }

        AsymptoticInfo product_asymptotic(
            AsymptoticInfo left,
            AsymptoticInfo right
        ) {
            if (left.limit && right.limit) {
                return finite_asymptotic(
                    SymEngine::mul(*left.limit, *right.limit)
                );
            }
            if (left.limit && right.growth == GrowthClass::Bounded &&
                SymEngine::is_number_and_zero(**left.limit))
                return left;
            if (right.limit && left.growth == GrowthClass::Bounded &&
                SymEngine::is_number_and_zero(**right.limit))
                return right;
            if (left.limit) {
                if (right.leading)
                    right.leading = SymEngine::mul(*left.limit, *right.leading);
                return right;
            }
            if (right.limit) {
                if (left.leading)
                    left.leading = SymEngine::mul(*left.leading, *right.limit);
                return left;
            }
            if (left.oscillatory || right.oscillatory)
                return oscillatory_product_asymptotic(left, right);
            if (left.growth == GrowthClass::Polynomial &&
                right.growth == GrowthClass::Polynomial) {
                return polynomial_product_asymptotic(left, right);
            }
            return growth_rank(left) >= growth_rank(right) ? left : right;
        }

        AsymptoticInfo binary_asymptotic(
            const Node & node,
            const AsymptoticContext & context
        ) {
            if (node.kind != NodeKind::Binary || node.children.size() != 2)
                return {};
            auto left = asymptotic_info(node.children[0], context);
            auto right = asymptotic_info(node.children[1], context);
            if (node.text == "+" || node.text == "-") {
                return additive_asymptotic(
                    node.text,
                    std::move(left),
                    std::move(right)
                );
            }
            if (node.text == "^")
                return power_asymptotic(
                    node,
                    std::move(left),
                    std::move(right)
                );
            if (node.text == "frac" || node.text == "/") {
                return quotient_asymptotic(std::move(left), std::move(right));
            }
            return product_asymptotic(std::move(left), std::move(right));
        }
    } // namespace

    AsymptoticInfo asymptotic_info(
        const Node & node,
        const AsymptoticContext & context
    ) {
        if (node.kind == NodeKind::Integer || node.kind == NodeKind::Real) {
            return finite_asymptotic(
                symengine_expression(node, context.bindings)
            );
        }
        if (node.kind == NodeKind::Symbol)
            return symbol_asymptotic(node, context);
        if (node.kind == NodeKind::Unary && node.children.size() == 1) {
            auto child = asymptotic_info(node.children.front(), context);
            return node.text == "-" ? negate_asymptotic(std::move(child))
                                    : child;
        }
        if (node.kind == NodeKind::Call && node.children.size() == 1) {
            return call_asymptotic(node, node.children.front(), context);
        }
        return binary_asymptotic(node, context);
    }

} // namespace texsolve::evaluator
