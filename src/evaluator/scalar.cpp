#include "texsolve/evaluator/scalar.hpp"
#include "texsolve/evaluator/common.hpp"
#include "texsolve/evaluator/fold.hpp"
#include "texsolve/evaluator/rational.hpp"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace texsolve::evaluator {

    constexpr int kMaxIntegerLogExponent = 64;
    constexpr double kIntegerLogSearchBoundFactor = 2.0;

    namespace {
        std::optional<RCP<const Basic>> scalar_log_call(
            const Node & node,
            const ScalarContext & context
        ) {
            auto value = scalar_expression(node.children[0], context);
            if (!value)
                return std::nullopt;
            if (node.children.size() == 1) {
                return SymEngine::log(*value, SymEngine::integer(10));
            }
            auto base = scalar_expression(node.children[1], context);
            if (!base)
                return std::nullopt;
            return SymEngine::log(*value, *base);
        }

        std::optional<RCP<const Basic>> scalar_implicit_symbol_call(
            const Node & node,
            const ScalarContext & context
        ) {
            auto argument = scalar_expression(node.children.front(), context);
            if (!argument)
                return std::nullopt;
            return SymEngine::mul(
                SymEngine::parse(symbol_name(node.text)),
                *argument
            );
        }

        std::optional<RCP<const Basic>> scalar_integer_factorial(
            const SymEngine::Integer & integer,
            const ScalarContext & context
        ) {
            uint64_t value = 0;
            const std::string rendered = SymEngine::str(integer);
            const auto [end, conversion_error] = std::from_chars(
                rendered.data(),
                rendered.data() + rendered.size(),
                value
            );
            if (integer.is_negative()) {
                context.error = failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR,
                    "factorial requires a nonnegative integer",
                    "symengine"
                );
                return std::nullopt;
            }
            if (conversion_error != std::errc{} ||
                end != rendered.data() + rendered.size() ||
                value > context.max_iterations ||
                context.iterations > context.max_iterations - value) {
                context.error = failure(
                    TEXSOLVE_STATUS_RESOURCE_LIMIT,
                    TEXSOLVE_DIAGNOSTIC_ITERATION_LIMIT,
                    "factorial iteration limit exceeded",
                    "symengine"
                );
                return std::nullopt;
            }
            context.iterations += value;
            return SymEngine::factorial(static_cast<unsigned long>(value));
        }

        std::optional<RCP<const Basic>> scalar_factorial_call(
            const Node & node,
            const ScalarContext & context
        ) {
            auto argument = scalar_expression(node.children.front(), context);
            if (!argument)
                return std::nullopt;
            if (!SymEngine::is_a<SymEngine::Integer>(**argument)) {
                if (SymEngine::is_a_Number(**argument)) {
                    context.error = failure(
                        TEXSOLVE_STATUS_SEMANTIC_ERROR,
                        TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR,
                        "factorial requires a nonnegative integer",
                        "symengine"
                    );
                    return std::nullopt;
                }
                return SymEngine::parse(
                    "factorial(" + SymEngine::str(**argument) + ")"
                );
            }
            const auto & integer =
                SymEngine::down_cast<const SymEngine::Integer &>(**argument);
            return scalar_integer_factorial(integer, context);
        }

        std::optional<RCP<const Basic>> scalar_odd_root_call(
            const Node & node,
            std::string_view degree,
            const ScalarContext & context,
            bool & failed
        ) {
            failed = false;
            if (const Node * base =
                    odd_root_power_base(node.children.front(), degree);
                base != nullptr && real_symbol(*base, &context.bindings)) {
                auto result = scalar_expression(*base, context);
                failed = !result;
                return result;
            }
            if (!is_odd_root_degree(degree))
                return std::nullopt;
            const Node * magnitude =
                negative_numeric_literal(node.children.front());
            if (magnitude == nullptr)
                return std::nullopt;
            auto positive = scalar_expression(*magnitude, context);
            if (!positive) {
                failed = true;
                return std::nullopt;
            }
            const auto exponent = SymEngine::div(
                SymEngine::one,
                SymEngine::integer(std::stoul(std::string(degree)))
            );
            const auto root = SymEngine::pow(*positive, exponent);
            return SymEngine::neg(root);
        }

        std::optional<RCP<const Basic>> scalar_nested_root_call(
            const Node & radicand,
            std::string_view degree,
            const ScalarContext & context,
            bool & failed
        ) {
            failed = false;
            if (radicand.kind != NodeKind::Call ||
                !radicand.text.starts_with(kSqrtPrefix) ||
                radicand.children.size() != 1 ||
                radicand.children.front().kind != NodeKind::Symbol ||
                context.bindings.contains(radicand.children.front().text)) {
                return std::nullopt;
            }
            auto value = scalar_expression(radicand.children.front(), context);
            if (!value) {
                failed = true;
                return std::nullopt;
            }
            return SymEngine::pow(
                *value,
                SymEngine::parse(
                    "1/(" + std::string(degree) + "*" +
                    radicand.text.substr(kSqrtPrefix.size()) + ")"
                )
            );
        }

        std::optional<RCP<const Basic>> scalar_root_call(
            const Node & node,
            const ScalarContext & context,
            bool & failed
        ) {
            failed = false;
            const std::string_view degree(
                node.text.data() + kSqrtPrefix.size(),
                node.text.size() - kSqrtPrefix.size()
            );
            if (auto result =
                    scalar_odd_root_call(node, degree, context, failed))
                return result;
            if (failed)
                return std::nullopt;
            const Node & radicand = node.children.front();
            bool nested_failed = false;
            auto result = scalar_nested_root_call(
                radicand,
                degree,
                context,
                nested_failed
            );
            failed = nested_failed;
            return result;
        }

        std::optional<RCP<const Basic>> scalar_square_root_call(
            const Node & node,
            const ScalarContext & context,
            bool & failed
        ) {
            failed = false;
            const Node & radicand = node.children.front();
            const Node * base = real_symbol_square_base(radicand);
            const Node * numerator = nullptr;
            if (radicand.kind == NodeKind::Binary &&
                (radicand.text == "/" || radicand.text == "frac")) {
                base = real_symbol_square_base(radicand.children[1]);
                numerator = &radicand.children[0];
            }
            if (base != nullptr && !context.bindings.contains(base->text)) {
                const auto absolute =
                    SymEngine::parse("abs(" + symbol_name(base->text) + ")");
                if (numerator == nullptr)
                    return absolute;
                auto radicand_value = scalar_expression(*numerator, context);
                if (!radicand_value) {
                    failed = true;
                    return std::nullopt;
                }
                return SymEngine::div(
                    SymEngine::sqrt(*radicand_value),
                    absolute
                );
            }
            return std::nullopt;
        }

        std::optional<RCP<const Basic>> scalar_generic_call(
            const Node & node,
            const ScalarContext & context
        ) {
            const std::string function_name =
                node.text == "ceil" ? "ceiling" : node.text;
            std::string expression =
                node.text.starts_with(kSqrtPrefix) ? "(" : function_name + "(";
            for (std::size_t index = 0; index < node.children.size(); ++index) {
                auto argument =
                    scalar_expression(node.children[index], context);
                if (!argument)
                    return std::nullopt;
                if (index != 0)
                    expression += ',';
                expression += SymEngine::str(**argument);
            }
            expression +=
                node.text.starts_with(kSqrtPrefix)
                    ? ")^(1/" + node.text.substr(kSqrtPrefix.size()) + ")"
                    : ")";
            return SymEngine::parse(expression);
        }

        std::optional<RCP<const Basic>> scalar_call_expression(
            const Node & node,
            const ScalarContext & context
        ) {
            if (node.text == "log" &&
                (node.children.size() == 1 || node.children.size() == 2)) {
                return scalar_log_call(node, context);
            }
            if (node.text.size() == 1 &&
                std::isalpha(static_cast<unsigned char>(node.text.front())) &&
                node.children.size() == 1) {
                return scalar_implicit_symbol_call(node, context);
            }
            if (node.text == "factorial" && node.children.size() == 1) {
                return scalar_factorial_call(node, context);
            }
            if (node.text.starts_with(kSqrtPrefix) &&
                node.children.size() == 1) {
                bool failed = false;
                if (auto result = scalar_root_call(node, context, failed))
                    return result;
                if (failed)
                    return std::nullopt;
            }
            if (node.text == "sqrt:2" && node.children.size() == 1) {
                bool failed = false;
                if (auto result =
                        scalar_square_root_call(node, context, failed))
                    return result;
                if (failed)
                    return std::nullopt;
            }
            return scalar_generic_call(node, context);
        }

        /**
         * Convert a scalar AST to SymEngine while evaluating bounded discrete
         * operations.
         *
         * Args:
         *     node: Scalar AST node to convert.
         *     context: Bindings, lexical fold locals, iteration budget and
         * counter, cooperative deadline, and failure output. Returns: Converted
         * scalar expression, or no value on failure.
         */
        std::optional<RCP<const Basic>> scalar_unary_expression(
            const Node & node,
            const ScalarContext & context
        ) {
            auto child = scalar_expression(node.children[0], context);
            if (!child)
                return std::nullopt;
            return node.text == "-" ? SymEngine::neg(*child) : *child;
        }

        std::optional<RCP<const Basic>> scalar_binary_expression(
            const Node & node,
            const ScalarContext & context
        ) {
            auto left = scalar_expression(node.children[0], context);
            auto right = scalar_expression(node.children[1], context);
            if (!left || !right)
                return std::nullopt;
            if (node.text == "+")
                return SymEngine::add(*left, *right);
            if (node.text == "-")
                return SymEngine::sub(*left, *right);
            if (node.text == "frac" || node.text == "/")
                return SymEngine::div(*left, *right);
            if (node.text == "^")
                return SymEngine::pow(*left, *right);
            return SymEngine::mul(*left, *right);
        }
    } // namespace

    std::optional<RCP<const Basic>> scalar_expression(
        const Node & node,
        const ScalarContext & context
    ) {
        if (std::chrono::steady_clock::now() >= context.deadline) {
            context.error = failure(
                TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                TEXSOLVE_DIAGNOSTIC_DEADLINE,
                "finite fold deadline exceeded",
                "symengine"
            );
            return std::nullopt;
        }
        if (node.kind == NodeKind::Integer)
            return SymEngine::parse(node.text);
        if (node.kind == NodeKind::Real)
            return SymEngine::parse(exact_real_syntax(node.text));
        if (node.kind == NodeKind::Symbol)
            return scalar_symbol_expression(node, context);
        if (node.kind == NodeKind::Fold)
            return scalar_fold_expression(node, context);
        if (node.kind == NodeKind::Unary && node.children.size() == 1) {
            return scalar_unary_expression(node, context);
        }
        if (node.kind == NodeKind::Binary && node.children.size() == 2) {
            return scalar_binary_expression(node, context);
        }
        if (node.kind == NodeKind::Call)
            return scalar_call_expression(node, context);
        context.error = failure(
            TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
            TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
            "AST node is not a scalar expression",
            "symengine"
        );
        return std::nullopt;
    }

    Evaluation evaluate_fold(
        const Node & root,
        const EvaluationConfig & config,
        std::string backend
    ) {
        uint64_t iterations = 0;
        Evaluation error;
        const std::map<std::string, RCP<const Basic>> no_locals;
        const ScalarContext context{
            config.bindings,
            &no_locals,
            config.max_iterations,
            iterations,
            config.deadline,
            error
        };
        auto accumulator = scalar_expression(root, context);
        if (!accumulator)
            return error;
        Evaluation result;
        assign_symengine_scalar(result, **accumulator, config.precision);
        result.backend = std::move(backend);
        if (root.kind == NodeKind::Fold && root.text.starts_with("product:") &&
            root.children.size() == 3 &&
            root.children[0].kind == NodeKind::Integer &&
            root.children[0].text == "1" &&
            root.children[1].kind == NodeKind::Symbol &&
            root.children[2].kind == NodeKind::Symbol) {
            const std::string variable =
                root.text.substr(root.text.find(':') + 1);
            const std::string & bound = root.children[1].text;
            if (root.children[2].text == variable &&
                !config.bindings.contains(bound)) {
                result.domain = bound + " \\in \\mathbb{Z}_{>0}";
            }
        }
        return result;
    }

    namespace {
        bool is_integer_or_rational(const RCP<const Basic> & value) {
            return SymEngine::is_a<SymEngine::Integer>(*value) ||
                   SymEngine::is_a<SymEngine::Rational>(*value);
        }

        bool try_positive_integer_log(
            const RCP<const Basic> & value,
            const RCP<const Basic> & base,
            RCP<const Basic> & expression
        ) {
            RCP<const Basic> power = SymEngine::one;
            for (int exponent = 0; exponent <= kMaxIntegerLogExponent;
                 ++exponent) {
                if (SymEngine::eq(*power, *value)) {
                    expression = SymEngine::integer(exponent);
                    return true;
                }
                power = SymEngine::mul(power, base);
                if (SymEngine::eval_double(*power) >
                    SymEngine::eval_double(*value) *
                        kIntegerLogSearchBoundFactor) {
                    break;
                }
            }
            return false;
        }

        bool try_negative_integer_log(
            const RCP<const Basic> & value,
            const RCP<const Basic> & base,
            RCP<const Basic> & expression
        ) {
            RCP<const Basic> power = SymEngine::one;
            for (int exponent = 1; exponent <= kMaxIntegerLogExponent;
                 ++exponent) {
                power = SymEngine::div(power, base);
                if (SymEngine::eq(*power, *value)) {
                    expression = SymEngine::integer(-exponent);
                    return true;
                }
            }
            return false;
        }

        bool try_exact_integer_log(
            const Node & root,
            const std::map<std::string, Node> & bindings,
            RCP<const Basic> & expression
        ) {
            if (root.kind != NodeKind::Call || root.text != "log" ||
                (root.children.size() != 1 && root.children.size() != 2)) {
                return false;
            }
            try {
                const auto value =
                    symengine_expression(root.children[0], bindings);
                const auto base =
                    root.children.size() == 2
                        ? symengine_expression(root.children[1], bindings)
                        : RCP<const Basic>(SymEngine::integer(10));
                if (!is_integer_or_rational(value) ||
                    !is_integer_or_rational(base) ||
                    SymEngine::eval_double(*value) <= 0.0 ||
                    SymEngine::eval_double(*base) <= 0.0 ||
                    SymEngine::eval_double(*base) == 1.0) {
                    return false;
                }
                return try_positive_integer_log(value, base, expression) ||
                       try_negative_integer_log(value, base, expression);
            } catch (...) {
            }
            return false;
        }
    } // namespace

    ScalarTarget resolve_scalar_target(const Node & root) {
        if (root.kind == NodeKind::Derivative) {
            return ScalarTarget{
                &root.children.front(),
                variables_from_derivative(root.text)
            };
        }
        return ScalarTarget{&root, {}};
    }

    namespace {
        std::optional<RCP<const Basic>> evaluation_scalar_expression(
            const Node & node,
            const EvaluationConfig & config,
            Evaluation & error
        ) {
            uint64_t iterations = 0;
            const std::map<std::string, RCP<const Basic>> no_locals;
            const ScalarContext context{
                config.bindings,
                &no_locals,
                config.max_iterations,
                iterations,
                config.deadline,
                error
            };
            return scalar_expression(node, context);
        }

        void apply_scalar_operation(
            const Node & root,
            ScalarTarget target,
            const EvaluationConfig & config,
            RCP<const Basic> & expression
        ) {
            if (root.kind == NodeKind::Derivative ||
                config.operation == TEXSOLVE_OPERATION_DIFFERENTIATE) {
                if (target.derivative_variables.empty())
                    target.derivative_variables.push_back("x");
                for (const auto & variable : target.derivative_variables) {
                    expression = expression->diff(SymEngine::symbol(variable));
                }
            } else if (config.operation == TEXSOLVE_OPERATION_EXPAND) {
                expression = SymEngine::expand(expression);
            } else if (config.operation == TEXSOLVE_OPERATION_SIMPLIFY) {
                expression = SymEngine::expand(expression);
                expression = cancel_rational_expression(expression);
                expression = reduce_sine_square_identity(expression);
                expression = cancel_rational_expression(expression);
            }
        }

        RCP<const Basic> rewrite_euler_identity(
            const RCP<const Basic> & expression
        ) {
            if (!SymEngine::is_a<SymEngine::Pow>(*expression))
                return expression;
            const auto & power =
                SymEngine::down_cast<const SymEngine::Pow &>(*expression);
            if (!SymEngine::eq(*power.get_base(), *SymEngine::E))
                return expression;
            const auto imaginary_pi = SymEngine::mul(
                SymEngine::rcp_static_cast<const Basic>(SymEngine::I),
                SymEngine::pi
            );
            if (SymEngine::eq(*power.get_exp(), *imaginary_pi) ||
                SymEngine::eq(
                    *power.get_exp(),
                    *SymEngine::neg(imaginary_pi)
                )) {
                return RCP<const Basic>(SymEngine::integer(-1));
            }
            if (SymEngine::eq(
                    *power.get_exp(),
                    *SymEngine::mul(SymEngine::two, imaginary_pi)
                )) {
                return RCP<const Basic>(SymEngine::one);
            }
            return expression;
        }

        std::optional<Evaluation> validate_defined_expression(
            const RCP<const Basic> & expression
        ) {
            if (SymEngine::is_a<SymEngine::Infty>(*expression) &&
                SymEngine::down_cast<const SymEngine::Infty &>(*expression)
                    .is_unsigned_infinity()) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR,
                    "division by zero is undefined",
                    "symengine"
                );
            }
            if (SymEngine::is_a<SymEngine::NaN>(*expression)) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR,
                    "expression is undefined",
                    "symengine"
                );
            }
            return std::nullopt;
        }
    } // namespace

    Evaluation evaluate_scalar_expression(
        const Node & root,
        const EvaluationConfig & config
    ) {
        const ScalarTarget target = resolve_scalar_target(root);
        RCP<const Basic> expression;
        if (contains_fold(*target.expression)) {
            Evaluation error;
            auto expanded =
                evaluation_scalar_expression(*target.expression, config, error);
            if (!expanded)
                return error;
            expression = *expanded;
        } else {
            expression =
                symengine_expression(*target.expression, config.bindings);
        }
        apply_scalar_operation(root, target, config, expression);
        try_exact_integer_log(root, config.bindings, expression);
        expression = rewrite_euler_identity(expression);
        expression = complex_inverse_trig_identity(expression);
        if (auto invalid = validate_defined_expression(expression))
            return *invalid;
        Evaluation result;
        assign_symengine_scalar(result, *expression, config.precision);
        result.backend = "symengine";
        return result;
    }

} // namespace texsolve::evaluator
