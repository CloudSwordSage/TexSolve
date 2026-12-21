#include "texsolve/evaluator/api.hpp"
#include "texsolve/evaluator/common.hpp"
#include "texsolve/evaluator/dispatch.hpp"
#include <chrono>
#include <exception>
#include <string>

namespace texsolve {

    Evaluation evaluate(const EvaluateRequest & request) {
        try {
            const auto deadline =
                std::chrono::steady_clock::now() +
                std::chrono::milliseconds(request.deadline_ms);
            const evaluator::EvaluationConfig config{
                request.operation,
                request.bindings,
                request.precision_digits,
                request.max_iterations,
                deadline,
                request.integration_backend
            };
            return evaluator::dispatch_symbolic_backend(
                evaluator::select_symbolic_backend(request),
                request,
                config
            );
        } catch (const std::exception & error) {
            return evaluator::failure(
                TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                error.what(),
                request.symbolic_backend == TEXSOLVE_SYMBOLIC_GINAC
                    ? "ginac"
                    : "symengine"
            );
        }
    }

} // namespace texsolve
