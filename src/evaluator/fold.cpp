#include "texsolve/evaluator/fold.hpp"
#include "texsolve/evaluator/common.hpp"
#include "texsolve/evaluator/scalar.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace texsolve::evaluator {

    /** Return whether a scalar AST contains a finite sum or product node.
     */
    bool contains_fold(const Node & node) {
        if (node.kind == NodeKind::Fold)
            return true;
        return std::any_of(
            node.children.begin(),
            node.children.end(),
            contains_fold
        );
    }

    bool contains_factorial(const Node & node) {
        if (node.kind == NodeKind::Call && node.text == "factorial")
            return true;
        return std::any_of(
            node.children.begin(),
            node.children.end(),
            contains_factorial
        );
    }

    namespace {
        bool try_exact_integer(
            const RCP<const Basic> & value,
            int64_t & output
        ) {
            if (!SymEngine::is_a<SymEngine::Integer>(*value))
                return false;
            const std::string rendered = SymEngine::str(*value);
            const auto [end, error] = std::from_chars(
                rendered.data(),
                rendered.data() + rendered.size(),
                output
            );
            return error == std::errc{} &&
                   end == rendered.data() + rendered.size();
        }

        struct FoldRange {
                std::string variable;
                int64_t lower = 0;
                int64_t upper = 0;
        };

        bool fold_count_allowed(
            const FoldRange & range,
            const ScalarContext & context
        ) {
            const long double count = static_cast<long double>(range.upper) -
                                      static_cast<long double>(range.lower) +
                                      1.0L;
            return context.iterations < context.max_iterations &&
                   count <= static_cast<long double>(
                                context.max_iterations - context.iterations
                            );
        }

        std::optional<RCP<const Basic>> evaluate_fold_loop(
            const Node & node,
            const FoldRange & range,
            const ScalarContext & context
        ) {
            const bool is_product = node.text.starts_with("product");
            auto accumulator = is_product
                                   ? RCP<const Basic>(SymEngine::integer(1))
                                   : RCP<const Basic>(SymEngine::integer(0));
            auto fold_locals = *context.locals;
            const ScalarContext fold_context{
                context.bindings,
                &fold_locals,
                context.max_iterations,
                context.iterations,
                context.deadline,
                context.error
            };
            for (int64_t value = range.lower;; ++value) {
                ++context.iterations;
                fold_locals[range.variable] =
                    SymEngine::parse(std::to_string(value));
                auto term = scalar_expression(node.children[2], fold_context);
                if (!term)
                    return std::nullopt;
                accumulator = is_product ? SymEngine::mul(accumulator, *term)
                                         : SymEngine::add(accumulator, *term);
                if (value == range.upper)
                    break;
            }
            return accumulator;
        }

        std::optional<RCP<const Basic>> evaluate_fold_range(
            const Node & node,
            const FoldRange & range,
            const ScalarContext & context
        ) {
            if (!fold_count_allowed(range, context)) {
                context.error = failure(
                    TEXSOLVE_STATUS_RESOURCE_LIMIT,
                    TEXSOLVE_DIAGNOSTIC_ITERATION_LIMIT,
                    "finite fold iteration limit exceeded",
                    "symengine"
                );
                return std::nullopt;
            }
            return evaluate_fold_loop(node, range, context);
        }

        bool require_fold_integer(
            const RCP<const Basic> & value,
            int64_t & output,
            const ScalarContext & context
        ) {
            if (try_exact_integer(value, output))
                return true;
            context.error = failure(
                TEXSOLVE_STATUS_SEMANTIC_ERROR,
                TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR,
                "finite fold bounds must evaluate to integers",
                "symengine"
            );
            return false;
        }

        std::optional<RCP<const Basic>> symbolic_fold_product(
            const Node & node,
            const RCP<const Basic> & upper_value,
            int64_t lower,
            const std::string & variable
        ) {
            const bool symbolic_product =
                node.text.starts_with("product") && lower == 1 &&
                SymEngine::is_a<SymEngine::Symbol>(*upper_value) &&
                node.children[2].kind == NodeKind::Symbol &&
                node.children[2].text == variable;
            if (!symbolic_product)
                return std::nullopt;
            return SymEngine::gamma(
                SymEngine::add(upper_value, SymEngine::one)
            );
        }

        struct FoldBounds {
                int64_t lower = 0;
                std::string variable;
        };

        std::optional<RCP<const Basic>> evaluate_fold_upper(
            const Node & node,
            const RCP<const Basic> & upper_value,
            const FoldBounds & bounds,
            const ScalarContext & context
        ) {
            int64_t upper = 0;
            if (!try_exact_integer(upper_value, upper)) {
                if (auto gamma = symbolic_fold_product(
                        node,
                        upper_value,
                        bounds.lower,
                        bounds.variable
                    ))
                    return gamma;
                context.error = failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR,
                    "finite fold bounds must evaluate to integers",
                    "symengine"
                );
                return std::nullopt;
            }
            if (upper < bounds.lower) {
                return node.text.starts_with("product")
                           ? RCP<const Basic>(SymEngine::integer(1))
                           : RCP<const Basic>(SymEngine::integer(0));
            }
            return evaluate_fold_range(
                node,
                FoldRange{bounds.variable, bounds.lower, upper},
                context
            );
        }

        std::optional<RCP<const Basic>> evaluate_fold_values(
            const Node & node,
            const RCP<const Basic> & lower_value,
            const RCP<const Basic> & upper_value,
            const ScalarContext & context
        ) {
            int64_t lower = 0;
            if (!require_fold_integer(lower_value, lower, context))
                return std::nullopt;
            const auto separator = node.text.find(':');
            const std::string variable = separator == std::string::npos
                                             ? std::string{}
                                             : node.text.substr(separator + 1);
            return evaluate_fold_upper(
                node,
                upper_value,
                FoldBounds{lower, variable},
                context
            );
        }
    } // namespace

    std::optional<RCP<const Basic>> scalar_fold_expression(
        const Node & node,
        const ScalarContext & context
    ) {
        if (node.children.size() != 3) {
            context.error = failure(
                TEXSOLVE_STATUS_SEMANTIC_ERROR,
                TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                "finite fold is incomplete",
                "symengine"
            );
            return std::nullopt;
        }
        auto lower_value = scalar_expression(node.children[0], context);
        auto upper_value = scalar_expression(node.children[1], context);
        if (!lower_value || !upper_value)
            return std::nullopt;
        return evaluate_fold_values(node, *lower_value, *upper_value, context);
    }

    RCP<const Basic> scalar_symbol_expression(
        const Node & node,
        const ScalarContext & context
    ) {
        if (const auto local = context.locals->find(node.text);
            local != context.locals->end()) {
            return local->second;
        }
        if (const auto binding = context.bindings.find(node.text);
            binding != context.bindings.end()) {
            return SymEngine::parse(to_backend_syntax(binding->second));
        }
        return SymEngine::parse(symbol_name(node.text));
    }

} // namespace texsolve::evaluator
