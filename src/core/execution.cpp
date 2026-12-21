#include "texsolve/core/execution.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "texsolve/core/bindings.hpp"
#include "texsolve/core/expansion.hpp"
#include "texsolve/core/result.hpp"
#include "texsolve/core/validation.hpp"
#include "texsolve/evaluator/api.hpp"
#include "texsolve/parser/api.hpp"
#include "texsolve/solver/api.hpp"

namespace texsolve::core {

    namespace {
        texsolve_status execute_solver(
            RequestExecution & exec,
            int32_t operation,
            texsolve_result ** out
        ) {
            texsolve::SolveRequest solve_request{
                .root = exec.parsed.root,
                .operation = operation,
                .bindings = exec.bindings.bindings,
                .max_iterations = exec.effective.max_iterations,
                .deadline_ms = exec.deadline.remaining_ms(),
                .precision_digits = exec.effective.precision_digits,
                .linear_algebra_backend = exec.effective.linear_algebra_backend,
                .optimization_backend = exec.effective.optimization_backend,
                .optimization_kind = exec.optimization_kind,
                .residuals = exec.residuals,
                .lower_bounds = exec.bindings.lower_bounds,
                .upper_bounds = exec.bindings.upper_bounds
            };
            auto solved = texsolve::solve_problem(solve_request);
            if (exec.deadline.exceeded()) {
                return fail_result(
                    out,
                    TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                    TEXSOLVE_DIAGNOSTIC_DEADLINE,
                    "request deadline exceeded"
                );
            }
            if (solved.status != TEXSOLVE_STATUS_OK) {
                const std::size_t input_size = exec.latex.size();
                const std::size_t begin =
                    std::min(exec.parsed.root.begin, input_size);
                const std::size_t end =
                    std::min(std::max(exec.parsed.root.end, begin), input_size);
                *out = make_diagnostic_error(
                           solved.status,
                           solved.diagnostic_code,
                           solved.message,
                           begin,
                           end
                )
                           .release();
                return solved.status;
            }
            auto converted = from_solver(solved.root);
            link_tree(*converted);
            *out = converted.release();
            return TEXSOLVE_STATUS_OK;
        }

        void append_evaluation_metadata(
            texsolve_result & result,
            const texsolve::Evaluation & evaluated,
            uint32_t default_precision
        ) {
            attach_metadata(
                result,
                evaluated.precision_digits ? evaluated.precision_digits
                                           : default_precision
            );
            if (!evaluated.error_estimate.empty()) {
                append_real(
                    *result.metadata,
                    "error_estimate",
                    evaluated.error_estimate
                );
            }
            if (!evaluated.domain.empty()) {
                result.metadata->children.push_back(make_node(
                    TEXSOLVE_RESULT_SYMBOLIC,
                    "domain",
                    evaluated.domain
                ));
            }
            if (!evaluated.termination_reason.empty()) {
                result.metadata->children.push_back(make_node(
                    TEXSOLVE_RESULT_BOOLEAN,
                    "converged",
                    evaluated.converged ? "true" : "false"
                ));
                result.metadata->children.push_back(make_node(
                    TEXSOLVE_RESULT_SYMBOLIC,
                    "termination_reason",
                    evaluated.termination_reason
                ));
            }
        }

        void apply_evaluation_result(
            RequestExecution & exec,
            const texsolve::Evaluation & evaluated,
            std::unique_ptr<texsolve_result> & result
        ) {
            result->kind = evaluated.kind;
            result->name = evaluated.name;
            result->exact = evaluated.exact;
            result->approximation = evaluated.approximation;
            result->backend = evaluated.backend;
            if (result->kind == TEXSOLVE_RESULT_COMPLEX) {
                result->children.push_back(
                    make_node(evaluated.real_kind, "real", evaluated.real)
                );
                result->children.push_back(
                    make_node(evaluated.imag_kind, "imag", evaluated.imag)
                );
            }
            append_evaluation_metadata(
                *result,
                evaluated,
                exec.effective.precision_digits
            );
            link_tree(*result);
        }

        texsolve_status execute_evaluator(
            RequestExecution & exec,
            int32_t operation,
            std::unique_ptr<texsolve_result> & result,
            texsolve_result ** out
        ) {
            texsolve::EvaluateRequest evaluate_request{
                .root = exec.parsed.root,
                .operation = operation,
                .symbolic_backend = exec.effective.symbolic_backend,
                .bindings = exec.bindings.bindings,
                .precision_digits = exec.effective.precision_digits,
                .max_iterations = exec.effective.max_iterations,
                .deadline_ms = exec.deadline.remaining_ms(),
                .integration_backend = exec.effective.integration_backend
            };
            auto evaluated = texsolve::evaluate(evaluate_request);
            if (exec.deadline.exceeded()) {
                return fail_result(
                    out,
                    TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                    TEXSOLVE_DIAGNOSTIC_DEADLINE,
                    "request deadline exceeded"
                );
            }
            if (evaluated.status != TEXSOLVE_STATUS_OK) {
                const std::size_t input_size = exec.latex.size();
                const std::size_t begin =
                    std::min(exec.parsed.root.begin, input_size);
                const std::size_t end =
                    std::min(std::max(exec.parsed.root.end, begin), input_size);
                *out = make_diagnostic_error(
                           evaluated.status,
                           evaluated.diagnostic_code,
                           evaluated.message,
                           begin,
                           end,
                           evaluated.backend
                )
                           .release();
                return evaluated.status;
            }
            apply_evaluation_result(exec, evaluated, result);
            *out = result.release();
            return TEXSOLVE_STATUS_OK;
        }

        texsolve_status expand_request_functions(
            RequestExecution & exec,
            texsolve_result ** out
        ) {
            texsolve::ParseOutput expansion_error;
            std::vector<std::string> active_functions;
            uint64_t expansion_nodes = exec.parsed.node_count
                                           ? exec.parsed.node_count
                                           : count_nodes(
                                                 exec.parsed.root,
                                                 exec.effective.max_ast_nodes
                                             );
            FunctionExpansionContext expansion_context{
                exec.context.functions,
                active_functions,
                expansion_error,
                exec.effective.max_nesting_depth,
                exec.effective.max_ast_nodes,
                expansion_nodes,
                exec.deadline.at()
            };
            if (expand_functions(exec.parsed.root, expansion_context)) {
                return TEXSOLVE_STATUS_OK;
            }
            const auto status =
                status_from_expansion_error(expansion_error.diagnostic_code);
            *out = make_error(status, expansion_error).release();
            return status;
        }

        texsolve_status run_parsed_request(
            RequestExecution & exec,
            texsolve_result ** out
        ) {
            const bool definition =
                exec.parsed.root.kind == texsolve::NodeKind::Definition;
            exec.definition = definition;
            if (!operation_matches(exec.request.operation, exec.parsed.root)) {
                auto error = exec.parsed;
                error.message =
                    "explicit operation conflicts with request syntax";
                error.diagnostic_code = TEXSOLVE_DIAGNOSTIC_OPERATION_CONFLICT;
                error.error_begin = 0;
                error.error_end = exec.request.latex.size;
                *out = make_error(TEXSOLVE_STATUS_OPERATION_MISMATCH, error)
                           .release();
                return TEXSOLVE_STATUS_OPERATION_MISMATCH;
            }
            auto result = make_node(
                TEXSOLVE_RESULT_SYMBOLIC,
                {},
                std::string(exec.latex)
            );
            if (!definition) {
                if (const auto status = expand_request_functions(exec, out);
                    status != TEXSOLVE_STATUS_OK) {
                    return status;
                }
            }
            if (const auto status = parse_bindings(exec, out);
                status != TEXSOLVE_STATUS_OK) {
                return status;
            }
            if (const auto status = parse_residuals(exec, out);
                status != TEXSOLVE_STATUS_OK) {
                return status;
            }
            texsolve_status status = TEXSOLVE_STATUS_OK;
            exec.optimization_kind = resolve_optimization_kind(
                exec.request,
                exec.residuals,
                out,
                status
            );
            if (status != TEXSOLVE_STATUS_OK)
                return status;
            if (definition)
                return commit_definition(exec, result, out);
            if (exec.residual_only) {
                append_residual_only_variables(exec.parsed.root, exec.bindings);
            }
            const int32_t operation =
                resolve_operation(exec.request.operation, exec.parsed.root);
            if (operation == TEXSOLVE_OPERATION_LINEAR_ALGEBRA ||
                operation == TEXSOLVE_OPERATION_SOLVE ||
                operation == TEXSOLVE_OPERATION_OPTIMIZE ||
                operation == TEXSOLVE_OPERATION_ODE_IVP) {
                return execute_solver(exec, operation, out);
            }
            return execute_evaluator(exec, operation, result, out);
        }

        texsolve_status parse_request_input(
            RequestExecution & exec,
            texsolve_result ** out
        ) {
            const bool residual_only =
                exec.latex.empty() && exec.request.residual_count != 0;
            if (residual_only) {
                exec.parsed.ok = true;
                exec.parsed.root.kind = texsolve::NodeKind::Optimization;
                exec.parsed.root.text = "min";
            } else {
                exec.parsed = texsolve::parse(
                    exec.latex,
                    exec.effective.max_nesting_depth,
                    exec.effective.max_ast_nodes
                );
            }
            if (!exec.parsed.ok) {
                const auto status =
                    status_from_parse_error(exec.parsed.diagnostic_code);
                *out = make_error(status, exec.parsed).release();
                return status;
            }
            if (exec.deadline.exceeded()) {
                return fail_result(
                    out,
                    TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                    TEXSOLVE_DIAGNOSTIC_DEADLINE,
                    "request deadline exceeded"
                );
            }
            exec.residual_only = residual_only;
            exec.input_bytes = exec.request.latex.size;
            return run_parsed_request(exec, out);
        }
    } // namespace

    texsolve_status execute_request(
        texsolve_context & context,
        const texsolve_request & request,
        texsolve_result ** out
    ) {
        if (const auto status = validate_request(request);
            status != TEXSOLVE_STATUS_OK) {
            return status;
        }
        if (const auto status = check_request_limits(request, out);
            status != TEXSOLVE_STATUS_OK) {
            return status;
        }
        const Config effective = effective_config(context, request);
        const DeadlineBudget deadline{
            std::chrono::steady_clock::now(),
            effective.deadline_ms
        };
        const std::string_view latex(request.latex.data, request.latex.size);
        if (request.latex.size > effective.max_input_bytes) {
            texsolve::ParseOutput error;
            error.message = "input byte limit exceeded";
            error.diagnostic_code = TEXSOLVE_DIAGNOSTIC_INPUT_LIMIT;
            *out = make_error(TEXSOLVE_STATUS_RESOURCE_LIMIT, error).release();
            return TEXSOLVE_STATUS_RESOURCE_LIMIT;
        }
        try {
            RequestExecution exec(
                RequestExecutionParams{
                    context,
                    request,
                    effective,
                    deadline,
                    latex
                }
            );
            return parse_request_input(exec, out);
        } catch (const std::bad_alloc &) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_ITERATION_LIMIT,
                "request ran out of memory"
            );
        } catch (const std::exception & error) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_INTERNAL_ERROR,
                TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                std::string("internal exception: ") + error.what()
            );
        } catch (...) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_INTERNAL_ERROR,
                TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                "internal exception"
            );
        }
    }

    texsolve_status debug_ast(
        texsolve_context & context,
        const texsolve_request & request,
        texsolve_result ** out
    ) {
        if (const auto status = validate_request(request);
            status != TEXSOLVE_STATUS_OK) {
            return status;
        }
        if (const auto status = check_request_limits(request, out);
            status != TEXSOLVE_STATUS_OK) {
            return status;
        }
        const Config effective = effective_config(context, request);
        if (request.latex.size > effective.max_input_bytes) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_INPUT_LIMIT,
                "input byte limit exceeded"
            );
        }
        try {
            const std::string_view latex(
                request.latex.data == nullptr ? "" : request.latex.data,
                request.latex.size
            );
            auto parsed = texsolve::parse_for_debug(
                latex,
                effective.max_nesting_depth,
                effective.max_ast_nodes
            );
            if (!parsed.ok) {
                const auto status =
                    status_from_parse_error(parsed.diagnostic_code);
                *out = make_error(status, parsed).release();
                return status;
            }
            auto result =
                make_node(TEXSOLVE_RESULT_SYMBOLIC, {}, std::move(parsed.ast));
            *out = result.release();
            return TEXSOLVE_STATUS_OK;
        } catch (const std::bad_alloc &) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_ITERATION_LIMIT,
                "debug AST request ran out of memory"
            );
        } catch (const std::exception & error) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_INTERNAL_ERROR,
                TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                std::string("debug AST request failed: ") + error.what()
            );
        } catch (...) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_INTERNAL_ERROR,
                TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                "debug AST request failed"
            );
        }
    }

} // namespace texsolve::core
