#include "texsolve/evaluator/dispatch.hpp"
#include "texsolve/evaluator/common.hpp"
#include "texsolve/evaluator/fold.hpp"
#include "texsolve/evaluator/scalar.hpp"
#include <ginac/factor.h>
#include <ginac/ginac.h>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

namespace texsolve::evaluator {

    namespace {
        GiNaC::ex parse_ginac_expression(
            GiNaC::parser & parser,
            const Node & node,
            const std::map<std::string, Node> & bindings
        ) {
            GiNaC::ex expression = parser(to_backend_syntax(node, &bindings));
            for (const auto & [name, value] : bindings) {
                expression = expression.subs(
                    parser(symbol_name(name)) ==
                    parser(to_backend_syntax(value))
                );
            }
            return expression;
        }

        struct GinacOperationContext {
                const Node & root;
                const EvaluationConfig & config;
                GiNaC::parser & parser;
        };

        void apply_ginac_operation(
            GiNaC::ex & expression,
            ScalarTarget target,
            const GinacOperationContext & context
        ) {
            if (context.root.kind == NodeKind::Derivative ||
                context.config.operation == TEXSOLVE_OPERATION_DIFFERENTIATE) {
                if (target.derivative_variables.empty())
                    target.derivative_variables.push_back("x");
                for (const auto & variable : target.derivative_variables) {
                    const auto symbol_expression = context.parser(variable);
                    if (!GiNaC::is_a<GiNaC::symbol>(symbol_expression)) {
                        throw std::runtime_error("invalid derivative variable");
                    }
                    expression = expression.diff(
                        GiNaC::ex_to<GiNaC::symbol>(symbol_expression)
                    );
                }
            } else if (context.config.operation == TEXSOLVE_OPERATION_EXPAND) {
                expression = expression.expand();
            } else if (context.config.operation == TEXSOLVE_OPERATION_FACTOR) {
                expression = GiNaC::factor(expression);
            } else if (
                context.config.operation == TEXSOLVE_OPERATION_SIMPLIFY
            ) {
                expression = expression.normal();
                try {
                    GiNaC::wildcard argument;
                    GiNaC::exmap sine_square;
                    sine_square[GiNaC::pow(GiNaC::sin(argument), 2)] =
                        GiNaC::numeric(1) - GiNaC::pow(GiNaC::cos(argument), 2);
                    expression = expression.subs(sine_square).expand();
                } catch (const std::exception &) {
                    // The heuristic identity rewrite is optional; keep the
                    // normalized expression when the substitution fails.
                    expression = expression.normal();
                }
            } else {
                expression = expression.normal();
            }
        }

        Evaluation build_ginac_result(
            const GiNaC::ex & expression,
            uint32_t precision
        ) {
            std::ostringstream latex;
            latex << GiNaC::latex << expression;
            Evaluation result;
            result.exact = latex.str();
            result.kind = TEXSOLVE_RESULT_SYMBOLIC;
            if (GiNaC::is_a<GiNaC::numeric>(expression)) {
                const auto & number = GiNaC::ex_to<GiNaC::numeric>(expression);
                result.kind = number.is_integer()    ? TEXSOLVE_RESULT_INTEGER
                              : number.is_rational() ? TEXSOLVE_RESULT_RATIONAL
                              : number.is_real()     ? TEXSOLVE_RESULT_REAL
                                                     : TEXSOLVE_RESULT_COMPLEX;
                if (result.kind == TEXSOLVE_RESULT_COMPLEX) {
                    std::ostringstream real;
                    std::ostringstream imag;
                    real << GiNaC::latex << number.real();
                    imag << GiNaC::latex << number.imag();
                    result.real_kind = number.real().is_integer()
                                           ? TEXSOLVE_RESULT_INTEGER
                                           : TEXSOLVE_RESULT_REAL;
                    result.imag_kind = number.imag().is_integer()
                                           ? TEXSOLVE_RESULT_INTEGER
                                           : TEXSOLVE_RESULT_REAL;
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
    } // namespace

    Evaluation evaluate_ginac(
        const Node & root,
        const EvaluationConfig & config
    ) {
        // GiNaC::Digits is process-global, so the lock covers precision
        // selection and evaluation.
        static std::mutex ginac_mutex;
        const std::lock_guard lock(ginac_mutex);
        if (root.kind == NodeKind::Limit) {
            return failure(
                TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                "GiNaC limit evaluation is unavailable",
                "ginac"
            );
        }
        if (contains_fold(root) || contains_factorial(root) ||
            root.kind == NodeKind::Integral) {
            return failure(
                TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                "GiNaC backend does not support folds, factorials, or "
                "integrals",
                "ginac"
            );
        }
        if (root.kind == NodeKind::Derivative && root.children.size() != 1) {
            return failure(
                TEXSOLVE_STATUS_SEMANTIC_ERROR,
                TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                "derivative requires an expression",
                "ginac"
            );
        }
        const ScalarTarget target = resolve_scalar_target(root);
        GiNaC::parser parser;
        GiNaC::ex expression =
            parse_ginac_expression(parser, *target.expression, config.bindings);
        const GinacOperationContext operation_context{root, config, parser};
        apply_ginac_operation(expression, target, operation_context);
        return build_ginac_result(expression, config.precision);
    }

} // namespace texsolve::evaluator
