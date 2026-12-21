#include "texsolve/evaluator/integrals.hpp"
#include "texsolve/evaluator/common.hpp"
#include "texsolve/evaluator/quadrature.hpp"
#include "texsolve/evaluator/rational.hpp"
#include "texsolve/evaluator/symbolic_integral.hpp"
#include "texsolve/i18n/translation.hpp"
#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace texsolve::evaluator {

    namespace {
        /** Replace bound parameter symbols outside the integration targets. */
        Node substitute_integral_bindings(
            const Node & node,
            const std::map<std::string, Node> & bindings,
            const std::vector<std::string> & variables
        ) {
            if (node.kind == NodeKind::Symbol &&
                std::find(variables.begin(), variables.end(), node.text) ==
                    variables.end()) {
                if (const auto found = bindings.find(node.text);
                    found != bindings.end()) {
                    return found->second;
                }
            }
            Node result = node;
            for (auto & child : result.children) {
                child =
                    substitute_integral_bindings(child, bindings, variables);
            }
            return result;
        }

        std::vector<std::string> split_variables(std::string_view variables) {
            std::vector<std::string> result;
            for (std::size_t begin = 0; begin <= variables.size();) {
                const auto end = variables.find(',', begin);
                result.emplace_back(variables.substr(
                    begin,
                    end == std::string_view::npos ? variables.size() - begin
                                                  : end - begin
                ));
                if (end == std::string_view::npos)
                    break;
                begin = end + 1;
            }
            return result;
        }

        RCP<const Basic> bounded_primitive(
            const RCP<const Basic> & primitive,
            const RCP<const SymEngine::Symbol> & variable,
            const RCP<const Basic> & lower,
            const RCP<const Basic> & upper
        ) {
            return SymEngine::sub(
                primitive->subs({
                    {variable, upper}
            }),
                primitive->subs({{variable, lower}})
            );
        }

        struct IntegralRequest {
                const Node & root;
                const std::string & variables;
                const std::string & variable;
                const std::string & antiderivative;
                const EvaluationConfig & config;
        };

        std::optional<RCP<const Basic>> parse_multiple_integral_expression(
            const std::string & latex,
            const std::string & failure_message,
            std::optional<Evaluation> & error
        ) {
            auto ast = parse_with_default_limits(latex);
            if (!ast.ok) {
                error = failure(
                    TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    failure_message,
                    "symengine"
                );
                return std::nullopt;
            }
            return SymEngine::parse(to_backend_syntax(ast.root));
        }

        Evaluation build_multiple_integral_result(
            const std::string & second,
            const RCP<const Basic> & second_primitive,
            const IntegralRequest & integral
        ) {
            const auto second_variable = SymEngine::symbol(second);
            const auto second_lower =
                SymEngine::parse(to_backend_syntax(integral.root.children[0]));
            const auto second_upper =
                SymEngine::parse(to_backend_syntax(integral.root.children[1]));
            const auto value = bounded_primitive(
                second_primitive,
                second_variable,
                second_lower,
                second_upper
            );
            Evaluation result;
            assign_symengine_scalar(result, *value, integral.config.precision);
            result.backend = "symengine";
            return result;
        }

        std::optional<Node> bounded_multiple_integral(
            const IntegralRequest & integral,
            std::optional<Evaluation> & error
        ) {
            const auto lower =
                SymEngine::parse(to_backend_syntax(integral.root.children[0]));
            const auto upper =
                SymEngine::parse(to_backend_syntax(integral.root.children[1]));
            const auto first_variable = SymEngine::symbol(integral.variable);
            const auto primitive = parse_multiple_integral_expression(
                integral.antiderivative,
                "multiple integral normalization failed",
                error
            );
            if (!primitive)
                return std::nullopt;
            const auto bounded =
                bounded_primitive(*primitive, first_variable, lower, upper);
            const auto bounded_latex =
                strip_latex_spaces(SymEngine::latex(*bounded));
            auto bounded_ast = parse_with_default_limits(bounded_latex);
            if (!bounded_ast.ok) {
                error = failure(
                    TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    texsolve::i18n::translate(
                        "multiple integral normalization failed: "
                    ) + bounded_latex,
                    "symengine"
                );
                return std::nullopt;
            }
            return std::move(bounded_ast.root);
        }

        Evaluation evaluate_multiple_integral(
            const IntegralRequest & integral
        ) {
            const auto second =
                integral.variables.substr(integral.variables.find(',') + 1);
            std::optional<Evaluation> error;
            const auto bounded_ast = bounded_multiple_integral(integral, error);
            if (!bounded_ast)
                return *error;
            const auto second_integral = integrate_simple(*bounded_ast, second);
            if (!second_integral) {
                return failure(
                    TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "no analytic multiple integral is available",
                    "symengine"
                );
            }
            const auto second_primitive = parse_multiple_integral_expression(
                *second_integral,
                "multiple integral normalization failed",
                error
            );
            if (!second_primitive)
                return *error;
            return build_multiple_integral_result(
                second,
                *second_primitive,
                integral
            );
        }

        Evaluation evaluate_definite_integral(
            const IntegralRequest & integral,
            Evaluation result
        ) {
            const auto symbol = SymEngine::symbol(integral.variable);
            const auto upper =
                SymEngine::parse(to_backend_syntax(integral.root.children[1]));
            const auto lower =
                SymEngine::parse(to_backend_syntax(integral.root.children[0]));
            const auto integrated_ast =
                parse_with_default_limits(integral.antiderivative);
            if (!integrated_ast.ok) {
                return failure(
                    TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "definite integral antiderivative could not be normalized",
                    "symengine"
                );
            }
            const auto integrated =
                SymEngine::parse(to_backend_syntax(integrated_ast.root));
            const auto primitive = SymEngine::sub(
                integrated->subs({
                    {symbol, upper}
            }),
                integrated->subs({{symbol, lower}})
            );
            const bool non_finite =
                SymEngine::is_a<SymEngine::Infty>(*primitive) ||
                SymEngine::is_a<SymEngine::NaN>(*primitive);
            if (non_finite) {
                return failure(
                    TEXSOLVE_STATUS_NOT_CONVERGED,
                    TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE,
                    "definite integral diverged or is undefined",
                    "symengine"
                );
            }
            assign_symengine_scalar(
                result,
                *primitive,
                integral.config.precision
            );
            return result;
        }

        Evaluation evaluate_single_integral(const IntegralRequest & integral) {
            Evaluation result;
            result.kind = TEXSOLVE_RESULT_SYMBOLIC;
            const auto normalized =
                normalize_latex_expression(integral.antiderivative);
            result.exact = normalized ? *normalized : integral.antiderivative;
            result.backend = "symengine";
            if (integral.root.children.size() == 3 &&
                integral.variables.find(',') == std::string::npos) {
                return evaluate_definite_integral(integral, std::move(result));
            }
            return result;
        }
    } // namespace

    Evaluation evaluate_integral(
        const Node & root,
        const EvaluationConfig & config
    ) {
        const auto separator = root.text.find(':');
        const std::string variables = separator == std::string::npos
                                          ? "x"
                                          : root.text.substr(separator + 1);
        const std::string variable = variables.substr(0, variables.find(','));
        const Node working_root = substitute_integral_bindings(
            root,
            config.bindings,
            split_variables(variables)
        );
        const Node & body = working_root.children.back();
        auto antiderivative = integrate_simple(body, variable);
        if (!antiderivative && working_root.children.size() == 3) {
            return numeric_integral(
                working_root,
                config.bindings,
                config.integration_backend == TEXSOLVE_INTEGRATION_AUTO
                    ? TEXSOLVE_INTEGRATION_GSL
                    : config.integration_backend,
                config.precision,
                config.deadline
            );
        }
        if (!antiderivative) {
            return failure(
                TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                "no analytic antiderivative is available",
                "symengine"
            );
        }
        const IntegralRequest integral{
            working_root,
            variables,
            variable,
            *antiderivative,
            config
        };
        if (variables.find(',') != std::string::npos) {
            return evaluate_multiple_integral(integral);
        }
        return evaluate_single_integral(integral);
    }

} // namespace texsolve::evaluator
