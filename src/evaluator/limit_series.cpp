#include "texsolve/evaluator/limit_series.hpp"
#include "texsolve/evaluator/asymptotic.hpp"
#include "texsolve/evaluator/common.hpp"
#include "texsolve/evaluator/rational.hpp"
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace texsolve::evaluator {

    namespace {
        constexpr double kAbsoluteValueSampleTolerance = 1e-12;
        constexpr double kLimitSampleOffset = 1e-5;
        constexpr double kMinimumSampleScale = 1.0;
        constexpr unsigned kSeriesOrder = 8;
        constexpr unsigned kMaxSeriesShift = 4;

        bool finite_backend_value(const RCP<const Basic> & value) {
            return !SymEngine::is_a<SymEngine::NaN>(*value) &&
                   !SymEngine::is_a<SymEngine::Infty>(*value);
        }

        struct LimitSearch {
                std::optional<RCP<const Basic>> value;
                bool does_not_exist = false;
        };

        bool is_infinity_value(const RCP<const Basic> & value) {
            return SymEngine::is_a<SymEngine::Infty>(*value);
        }

        RCP<const Basic> product_of(
            const std::vector<RCP<const Basic>> & factors
        ) {
            RCP<const Basic> result = SymEngine::one;
            for (const auto & factor : factors)
                result = SymEngine::mul(result, factor);
            return result;
        }

        RCP<const SymEngine::Symbol> fresh_limit_symbol(
            const RCP<const Basic> & expression
        ) {
            std::string name = "__texsolve_limit_h";
            for (;;) {
                const auto candidate = SymEngine::symbol(name);
                if (!SymEngine::has_symbol(*expression, *candidate))
                    return candidate;
                name.push_back('_');
            }
        }

        LimitSearch one_sided_limit_series(
            const RCP<const Basic> & expression,
            const RCP<const SymEngine::Symbol> & h,
            uint32_t max_iterations = kMaxSeriesShift
        );

        std::optional<bool> oscillatory_function_status(
            const RCP<const Basic> & candidate,
            const RCP<const SymEngine::Symbol> & h
        ) {
            if (!SymEngine::is_a<SymEngine::Sin>(*candidate) &&
                !SymEngine::is_a<SymEngine::Cos>(*candidate) &&
                !SymEngine::is_a<SymEngine::Tan>(*candidate)) {
                return std::nullopt;
            }
            const auto & function =
                SymEngine::down_cast<const SymEngine::OneArgFunction &>(
                    *candidate
                );
            const auto argument_limit =
                one_sided_limit_series(function.get_arg(), h);
            if (argument_limit.does_not_exist)
                return true;
            if (argument_limit.value &&
                (is_infinity_value(*argument_limit.value) ||
                 !finite_backend_value(*argument_limit.value))) {
                return true;
            }
            return false;
        }

        bool is_oscillatory_factor(
            const RCP<const Basic> & factor,
            const RCP<const SymEngine::Symbol> & h
        ) {
            if (const auto direct = oscillatory_function_status(factor, h);
                direct.has_value())
                return *direct;
            if (SymEngine::is_a<SymEngine::Pow>(*factor)) {
                const auto & power =
                    SymEngine::down_cast<const SymEngine::Pow &>(*factor);
                if (SymEngine::is_a<SymEngine::Integer>(*power.get_exp()) &&
                    SymEngine::eval_double(*power.get_exp()) > 0.0) {
                    if (const auto nested =
                            oscillatory_function_status(power.get_base(), h);
                        nested.has_value()) {
                        return *nested;
                    }
                }
            }
            return false;
        }

        LimitSearch trig_series_value(
            const RCP<const Basic> & expression,
            const LimitSearch & argument_limit
        ) {
            if (is_infinity_value(*argument_limit.value) ||
                !finite_backend_value(*argument_limit.value)) {
                return LimitSearch{std::nullopt, true};
            }
            if (SymEngine::is_a<SymEngine::Sin>(*expression)) {
                return LimitSearch{
                    RCP<const Basic>(SymEngine::sin(*argument_limit.value)),
                    false
                };
            }
            if (SymEngine::is_a<SymEngine::Cos>(*expression)) {
                return LimitSearch{
                    RCP<const Basic>(SymEngine::cos(*argument_limit.value)),
                    false
                };
            }
            return LimitSearch{
                RCP<const Basic>(SymEngine::tan(*argument_limit.value)),
                false
            };
        }

        std::optional<LimitSearch> trig_series_limit(
            const RCP<const Basic> & expression,
            const RCP<const SymEngine::Symbol> & h
        ) {
            if (!SymEngine::is_a<SymEngine::Sin>(*expression) &&
                !SymEngine::is_a<SymEngine::Cos>(*expression) &&
                !SymEngine::is_a<SymEngine::Tan>(*expression)) {
                return std::nullopt;
            }
            const auto & function =
                SymEngine::down_cast<const SymEngine::OneArgFunction &>(
                    *expression
                );
            const auto argument_limit =
                one_sided_limit_series(function.get_arg(), h);
            if (argument_limit.does_not_exist)
                return LimitSearch{std::nullopt, true};
            if (argument_limit.value)
                return trig_series_value(expression, argument_limit);
            return LimitSearch{};
        }

        std::optional<LimitSearch> product_series_limit(
            const RCP<const Basic> & expression,
            const RCP<const SymEngine::Symbol> & h
        ) {
            if (!SymEngine::is_a<SymEngine::Mul>(*expression))
                return std::nullopt;
            std::vector<RCP<const Basic>> remaining_factors;
            bool has_oscillatory_factor = false;
            for (const auto & factor : expression->get_args()) {
                if (is_oscillatory_factor(factor, h))
                    has_oscillatory_factor = true;
                else
                    remaining_factors.push_back(factor);
            }
            if (!has_oscillatory_factor)
                return std::nullopt;
            const auto remainder_limit =
                one_sided_limit_series(product_of(remaining_factors), h);
            if (remainder_limit.does_not_exist)
                return LimitSearch{std::nullopt, true};
            if (remainder_limit.value) {
                if (is_zero_basic(*remainder_limit.value)) {
                    return LimitSearch{integer_basic(0), false};
                }
                return LimitSearch{std::nullopt, true};
            }
            return LimitSearch{};
        }

        std::optional<LimitSearch> base_one_power_series_limit(
            const RCP<const Basic> & expression,
            const RCP<const SymEngine::Symbol> & h
        ) {
            if (!SymEngine::is_a<SymEngine::Pow>(*expression))
                return std::nullopt;
            const auto & power =
                SymEngine::down_cast<const SymEngine::Pow &>(*expression);
            try {
                const auto base_at_zero = power.get_base()->subs({
                    {h, SymEngine::zero}
                });
                if (!SymEngine::eq(*base_at_zero, *SymEngine::one))
                    return std::nullopt;
                const auto exponent_expression = SymEngine::mul(
                    power.get_exp(),
                    SymEngine::log(power.get_base())
                );
                const auto exponent_limit =
                    one_sided_limit_series(exponent_expression, h);
                if (exponent_limit.does_not_exist)
                    return LimitSearch{std::nullopt, true};
                if (exponent_limit.value) {
                    if (is_infinity_value(*exponent_limit.value) ||
                        !finite_backend_value(*exponent_limit.value)) {
                        return LimitSearch{};
                    }
                    return LimitSearch{
                        RCP<const Basic>(SymEngine::exp(*exponent_limit.value)),
                        false
                    };
                }
                return std::nullopt;
            } catch (...) {
                return std::nullopt;
            }
        }

        LimitSearch series_limit_from_expression(
            const RCP<const Basic> & shifted_expression,
            const RCP<const SymEngine::Symbol> & h,
            unsigned shift
        ) {
            const auto representation =
                SymEngine::series(shifted_expression, h, kSeriesOrder + shift);
            const auto coefficients = representation->as_dict();
            int lowest_order = std::numeric_limits<int>::max();
            RCP<const Basic> leading;
            for (const auto & [order, coefficient] : coefficients) {
                if (is_zero_basic(coefficient))
                    continue;
                if (order < lowest_order) {
                    lowest_order = order;
                    leading = coefficient;
                }
            }
            if (leading.is_null())
                return LimitSearch{integer_basic(0), false};
            lowest_order -= static_cast<int>(shift);
            if (lowest_order > 0)
                return LimitSearch{integer_basic(0), false};
            if (lowest_order == 0)
                return LimitSearch{leading, false};
            const int sign = numeric_sign(leading);
            if (sign == 0)
                return LimitSearch{};
            return LimitSearch{RCP<const Basic>(SymEngine::infty(sign)), false};
        }

        LimitSearch laurent_series_limit(
            const RCP<const Basic> & expression,
            const RCP<const SymEngine::Symbol> & h,
            uint32_t max_iterations
        ) {
            const unsigned shift_limit =
                static_cast<unsigned>((std::min<uint32_t>)(kMaxSeriesShift,
                                                           max_iterations));
            for (unsigned shift = 0; shift <= shift_limit; ++shift) {
                try {
                    const auto shifted_expression =
                        shift == 0 ? expression
                                   : SymEngine::mul(
                                         expression,
                                         SymEngine::pow(
                                             h,
                                             SymEngine::integer(
                                                 static_cast<long>(shift)
                                             )
                                         )
                                     );
                    return series_limit_from_expression(
                        shifted_expression,
                        h,
                        shift
                    );
                } catch (const std::exception &) {
                    if (shift == shift_limit)
                        return {};
                }
            }
            return LimitSearch{};
        }

        // Evaluate h -> 0+ using Laurent series, Euler base-one powers, and
        // bounded oscillatory product rules. Shifted series let SymEngine
        // expand poles.
        LimitSearch one_sided_limit_series(
            const RCP<const Basic> & expression,
            const RCP<const SymEngine::Symbol> & h,
            uint32_t max_iterations
        ) {
            if (!SymEngine::has_symbol(*expression, *h))
                return {expression, false};
            try {
                if (auto result = trig_series_limit(expression, h))
                    return *result;
                if (auto result = product_series_limit(expression, h))
                    return *result;
                if (auto result = base_one_power_series_limit(expression, h))
                    return *result;
                return laurent_series_limit(expression, h, max_iterations);
            } catch (const std::exception &) {
                return {};
            }
            return {};
        }

        void collect_abs_replacements(
            const RCP<const Basic> & expression,
            const RCP<const SymEngine::Symbol> & variable,
            double sample,
            SymEngine::map_basic_basic & replacements
        ) {
            if (SymEngine::is_a<SymEngine::Abs>(*expression)) {
                const auto argument =
                    SymEngine::down_cast<const SymEngine::Abs &>(*expression)
                        .get_arg();
                try {
                    const double value =
                        SymEngine::eval_double(*argument->subs({
                            {variable, SymEngine::real_double(sample)}
                    }));
                    if (std::isfinite(value) &&
                        std::abs(value) > kAbsoluteValueSampleTolerance) {
                        replacements[expression] =
                            value > 0.0 ? argument : SymEngine::neg(argument);
                    }
                } catch (const std::exception &) {
                    return;
                }
                return;
            }
            for (const auto & argument : expression->get_args()) {
                collect_abs_replacements(
                    argument,
                    variable,
                    sample,
                    replacements
                );
            }
        }

        bool same_limit_value(
            const RCP<const Basic> & left,
            const RCP<const Basic> & right
        ) {
            if (is_infinity_value(left) || is_infinity_value(right)) {
                return is_infinity_value(left) && is_infinity_value(right) &&
                       SymEngine::eq(*left, *right);
            }
            if (SymEngine::eq(*left, *right))
                return true;
            try {
                return SymEngine::is_number_and_zero(
                    *SymEngine::simplify(SymEngine::sub(left, right))
                );
            } catch (...) {
                return false;
            }
        }

        struct LimitContext {
                const std::map<std::string, Node> & bindings;
                const RCP<const SymEngine::Symbol> & variable;
                std::string variable_name;
                std::chrono::steady_clock::time_point deadline;
                uint32_t max_iterations = kMaxSeriesShift;
        };

        LimitSearch limit_at_infinity(
            const Node & body,
            int infinity_sign,
            const LimitContext & context
        ) {
            AsymptoticContext asymptotic_context{
                symbol_name(context.variable_name),
                infinity_sign,
                context.bindings
            };
            auto info = asymptotic_info(body, asymptotic_context);
            if (info.limit)
                return {info.limit, false};
            if (info.leading && growth_rank(info) > 0) {
                const int sign = numeric_sign(*info.leading);
                if (sign != 0)
                    return {RCP<const Basic>(SymEngine::infty(sign)), false};
            }
            if (info.oscillatory)
                return {std::nullopt, true};
            try {
                const auto expression =
                    symengine_expression(body, context.bindings);
                const auto h = fresh_limit_symbol(expression);
                const auto reciprocal =
                    SymEngine::div(SymEngine::integer(infinity_sign), h);
                const auto substituted = expression->subs({
                    {context.variable, reciprocal}
                });
                auto outcome = one_sided_limit_series(
                    substituted,
                    h,
                    context.max_iterations
                );
                if (outcome.value || outcome.does_not_exist)
                    return outcome;
            } catch (const std::exception &) {
                return {};
            }
            return {};
        }

        RCP<const Basic> rewrite_limit_expression(
            const RCP<const Basic> & expression,
            const RCP<const Basic> & target,
            int side,
            const LimitContext & context
        ) {
            auto rewritten = expression;
            bool direct_rewrite_failed = false;
            try {
                const double target_value = SymEngine::eval_double(*target);
                if (std::isfinite(target_value)) {
                    const double sample =
                        target_value + static_cast<double>(side) *
                                           kLimitSampleOffset *
                                           std::max(
                                               kMinimumSampleScale,
                                               std::abs(target_value)
                                           );
                    SymEngine::map_basic_basic replacements;
                    collect_abs_replacements(
                        expression,
                        context.variable,
                        sample,
                        replacements
                    );
                    if (!replacements.empty()) {
                        rewritten = expression->subs(replacements);
                        if (SymEngine::has_symbol(
                                *rewritten,
                                *context.variable
                            )) {
                            rewritten = SymEngine::simplify(rewritten);
                        }
                    }
                }
            } catch (const std::exception &) {
                direct_rewrite_failed = true;
            }
            (void)direct_rewrite_failed;
            return rewritten;
        }

        LimitSearch evaluate_limit_side(
            const RCP<const Basic> & expression,
            const RCP<const Basic> & target,
            int side,
            const LimitContext & context
        ) {
            if (std::chrono::steady_clock::now() >= context.deadline)
                return {};
            const auto rewritten =
                rewrite_limit_expression(expression, target, side, context);
            bool direct_substitution_ok = false;
            try {
                const auto direct = rewritten->subs({
                    {context.variable, target}
                });
                if (finite_backend_value(direct)) {
                    direct_substitution_ok = true;
                    return {direct, false};
                }
            } catch (const std::exception &) {
                direct_substitution_ok = false;
            }
            (void)direct_substitution_ok;
            try {
                const auto h = fresh_limit_symbol(rewritten);
                const auto offset = SymEngine::add(
                    target,
                    SymEngine::mul(SymEngine::integer(side), h)
                );
                const auto substituted = rewritten->subs({
                    {context.variable, offset}
                });
                auto outcome = one_sided_limit_series(
                    substituted,
                    h,
                    context.max_iterations
                );
                if (outcome.value || outcome.does_not_exist)
                    return outcome;
            } catch (const std::exception &) {
                return {};
            }
            return {};
        }

        std::vector<int> limit_sides(const std::string & direction) {
            std::vector<int> sides;
            if (direction == "+")
                sides.push_back(1);
            else if (direction == "-")
                sides.push_back(-1);
            else {
                sides.push_back(1);
                sides.push_back(-1);
            }
            return sides;
        }

        LimitSearch compare_limit_results(
            const std::vector<LimitSearch> & results
        ) {
            if (results.size() == 1)
                return results.front();
            const auto & positive = results[0];
            const auto & negative = results[1];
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
        }

        LimitSearch evaluate_finite_limit(
            const RCP<const Basic> & expression,
            const RCP<const Basic> & target,
            const std::string & direction,
            const LimitContext & context
        ) {
            std::vector<LimitSearch> results;
            for (const int side : limit_sides(direction)) {
                results.push_back(
                    evaluate_limit_side(expression, target, side, context)
                );
            }
            return compare_limit_results(results);
        }

        std::string limit_direction(
            const std::string & text,
            std::size_t marker
        ) {
            return marker == std::string::npos ? std::string{}
                                               : text.substr(marker + 1);
        }

        /**
         * Evaluate a finite or infinite symbolic limit without leaking backend
         * failures.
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
            const Node & root,
            const std::map<std::string, Node> & bindings,
            uint32_t max_iterations,
            std::chrono::steady_clock::time_point deadline
        ) {
            if (root.children.size() != 2)
                return {};
            try {
                const auto direction_marker = root.text.find(':');
                const auto variable_name =
                    root.text.substr(0, direction_marker);
                const auto direction =
                    limit_direction(root.text, direction_marker);
                const auto variable =
                    SymEngine::symbol(symbol_name(variable_name));
                const auto target =
                    SymEngine::parse(to_backend_syntax(root.children[0]));
                const Node & body = root.children[1];
                const LimitContext context{
                    bindings,
                    variable,
                    variable_name,
                    deadline,
                    max_iterations
                };
                if (SymEngine::is_a<SymEngine::Infty>(*target)) {
                    const auto & infinity =
                        SymEngine::down_cast<const SymEngine::Infty &>(*target);
                    const int infinity_sign =
                        infinity.is_negative_infinity() ? -1 : 1;
                    return limit_at_infinity(body, infinity_sign, context);
                }
                const auto expression = symengine_expression(body, bindings);
                return evaluate_finite_limit(
                    expression,
                    target,
                    direction,
                    context
                );
            } catch (const std::exception &) {
                return {};
            }
        }
    } // namespace

    Evaluation evaluate_limit(
        const Node & root,
        const EvaluationConfig & config
    ) {
        const auto limited = analytic_limit(
            root,
            config.bindings,
            config.max_iterations,
            config.deadline
        );
        if (!limited.value) {
            if (limited.does_not_exist) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR,
                    "limit does not exist",
                    "symengine"
                );
            }
            return failure(
                TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                "no analytic limit is available",
                "symengine"
            );
        }
        Evaluation result;
        assign_symengine_scalar(result, **limited.value, config.precision);
        result.backend = "symengine";
        return result;
    }

} // namespace texsolve::evaluator
