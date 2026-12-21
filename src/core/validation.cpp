#include "texsolve/core/validation.hpp"

#include <cstdint>
#include <limits>

#include "texsolve/core/result.hpp"
#include "texsolve/model/limits.hpp"

namespace texsolve::core {

    texsolve_status status_from_parse_error(int32_t code) {
        if (code == TEXSOLVE_DIAGNOSTIC_INVALID_UTF8) {
            return TEXSOLVE_STATUS_INVALID_UTF8;
        }
        if (code == TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT ||
            code == TEXSOLVE_DIAGNOSTIC_AST_NODE_LIMIT) {
            return TEXSOLVE_STATUS_RESOURCE_LIMIT;
        }
        if (code == TEXSOLVE_DIAGNOSTIC_DUPLICATE_NAME ||
            code == TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM) {
            return TEXSOLVE_STATUS_SEMANTIC_ERROR;
        }
        return TEXSOLVE_STATUS_PARSE_ERROR;
    }

    texsolve_status validate_request(const texsolve_request & request) {
        if (!valid_view(request.latex))
            return TEXSOLVE_STATUS_INVALID_ARGUMENT;
        if (request.operation < TEXSOLVE_OPERATION_AUTO ||
            request.operation > TEXSOLVE_OPERATION_DEFINE) {
            return TEXSOLVE_STATUS_INVALID_ARGUMENT;
        }
        if (!in_enum_range(request.symbolic_backend, TEXSOLVE_SYMBOLIC_GINAC) ||
            !in_enum_range(
                request.linear_algebra_backend,
                TEXSOLVE_LINEAR_ALGEBRA_ARMADILLO
            ) ||
            !in_enum_range(
                request.integration_backend,
                TEXSOLVE_INTEGRATION_BOOST_MATH
            ) ||
            !in_enum_range(
                request.optimization_backend,
                TEXSOLVE_OPTIMIZATION_NLOPT
            ) ||
            !in_enum_range(
                request.optimization_kind,
                TEXSOLVE_OPTIMIZATION_KIND_LEAST_SQUARES
            )) {
            return TEXSOLVE_STATUS_INVALID_ARGUMENT;
        }
        if ((request.binding_count != 0 && request.bindings == nullptr) ||
            (request.binding_count != 0 &&
             request.binding_stride < TEXSOLVE_BINDING_V1_SIZE) ||
            (request.binding_count != 0 &&
             request.binding_stride > std::numeric_limits<std::size_t>::max() /
                                          request.binding_count)) {
            return TEXSOLVE_STATUS_INVALID_ARGUMENT;
        }
        if ((request.residual_count != 0 && request.residuals == nullptr) ||
            request.residual_count > std::numeric_limits<std::size_t>::max() /
                                         sizeof(texsolve_string_view)) {
            return TEXSOLVE_STATUS_INVALID_ARGUMENT;
        }
        return TEXSOLVE_STATUS_OK;
    }

    texsolve_status check_request_limits(
        const texsolve_request & request,
        texsolve_result ** out
    ) {
        if (request.precision_digits > texsolve::kPrecisionHardLimit) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_PRECISION_LIMIT,
                "precision limit exceeded"
            );
        }
        if (request.max_iterations > texsolve::kIterationHardLimit) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_ITERATION_LIMIT,
                "iteration limit exceeded"
            );
        }
        if (request.deadline_ms > texsolve::kDeadlineHardLimit) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_DEADLINE,
                "deadline limit exceeded"
            );
        }
        if (request.max_input_bytes > texsolve::kInputBytesHardLimit) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_INPUT_LIMIT,
                "input byte limit exceeded"
            );
        }
        if (request.max_nesting_depth > texsolve::kNestingDepthHardLimit) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT,
                "nesting limit exceeded"
            );
        }
        if (request.max_ast_nodes > texsolve::kAstNodeHardLimit) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_AST_NODE_LIMIT,
                "AST node limit exceeded"
            );
        }
        return TEXSOLVE_STATUS_OK;
    }

    Config effective_config(
        const texsolve_context & context,
        const texsolve_request & request
    ) {
        return Config{
            request.precision_digits ? request.precision_digits
                                     : context.config.precision_digits,
            request.max_iterations ? request.max_iterations
                                   : context.config.max_iterations,
            request.deadline_ms ? request.deadline_ms
                                : context.config.deadline_ms,
            request.max_input_bytes ? request.max_input_bytes
                                    : context.config.max_input_bytes,
            request.max_nesting_depth ? request.max_nesting_depth
                                      : context.config.max_nesting_depth,
            request.max_ast_nodes ? request.max_ast_nodes
                                  : context.config.max_ast_nodes,
            request.symbolic_backend ? request.symbolic_backend
                                     : context.config.symbolic_backend,
            request.linear_algebra_backend
                ? request.linear_algebra_backend
                : context.config.linear_algebra_backend,
            request.integration_backend ? request.integration_backend
                                        : context.config.integration_backend,
            request.optimization_backend ? request.optimization_backend
                                         : context.config.optimization_backend
        };
    }

    Config config_from_options(const texsolve_context_options & options) {
        const Config defaults;
        return Config{
            options.precision_digits ? options.precision_digits
                                     : defaults.precision_digits,
            options.max_iterations ? options.max_iterations
                                   : defaults.max_iterations,
            options.deadline_ms ? options.deadline_ms : defaults.deadline_ms,
            options.max_input_bytes ? options.max_input_bytes
                                    : defaults.max_input_bytes,
            options.max_nesting_depth ? options.max_nesting_depth
                                      : defaults.max_nesting_depth,
            options.max_ast_nodes ? options.max_ast_nodes
                                  : defaults.max_ast_nodes,
            options.symbolic_backend,
            options.linear_algebra_backend,
            options.integration_backend,
            options.optimization_backend
        };
    }

} // namespace texsolve::core
