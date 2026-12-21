#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "texsolve/core/types.hpp"
#include "texsolve/model/ast.hpp"

namespace texsolve::core {

    struct BindingCollection {
            std::map<std::string, texsolve::Node> bindings;
            std::map<std::string, texsolve::Node> lower_bounds;
            std::map<std::string, texsolve::Node> upper_bounds;
    };

    /** Borrowed request/context references that must outlive the execution. */
    struct RequestExecutionParams {
            texsolve_context & context;
            const texsolve_request & request;
            const Config & effective;
            const DeadlineBudget & deadline;
            std::string_view latex;
    };

    /**
     * Per-request working state for binding parsing and definition commits.
     *
     * All reference members borrow storage owned by the caller for the whole
     * request. Context definitions are not modified until commit_definition
     * succeeds.
     */
    struct RequestExecution {
            explicit RequestExecution(const RequestExecutionParams & params)
                : context(params.context), request(params.request),
                  effective(params.effective), deadline(params.deadline),
                  latex(params.latex) {
            }

            texsolve_context & context;
            const texsolve_request & request;
            const Config & effective;
            const DeadlineBudget & deadline;
            std::string_view latex;
            texsolve::ParseOutput parsed;
            BindingCollection bindings;
            std::vector<texsolve::Node> residuals;
            std::size_t input_bytes = 0;
            int32_t optimization_kind = 0;
            bool residual_only = false;
            bool definition = false;
    };

    /**
     * Parse context and request bindings into exec.
     *
     * On semantic/resource/deadline failure stores an owned error result in
     * *out; invalid-argument validation may return without setting *out.
     */
    texsolve_status parse_bindings(
        RequestExecution & exec,
        texsolve_result ** out
    );

    /**
     * Parse residual expressions into exec, charging aggregate input bytes.
     * Stores an owned error result in *out on failure.
     */
    texsolve_status parse_residuals(
        RequestExecution & exec,
        texsolve_result ** out
    );

    /**
     * Resolve optimization kind from the request and residuals; on conflict
     * writes status and an owned error result in *out and returns 0.
     */
    int32_t resolve_optimization_kind(
        const texsolve_request & request,
        const std::vector<texsolve::Node> & residuals,
        texsolve_result ** out,
        texsolve_status & status
    );

    void append_residual_only_variables(
        texsolve::Node & root,
        const BindingCollection & collection
    );

    /**
     * Atomically commit a parsed variable or function definition.
     *
     * The context is only modified after recursive-function and deadline
     * checks pass; on success releases result into *out. On failure stores an
     * owned error result in *out and leaves context unchanged.
     */
    texsolve_status commit_definition(
        RequestExecution & exec,
        std::unique_ptr<texsolve_result> & result,
        texsolve_result ** out
    );

} // namespace texsolve::core
