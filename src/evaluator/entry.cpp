#include "texsolve/evaluator/api.hpp"
#include "texsolve/evaluator/common.hpp"
#include "texsolve/evaluator/dispatch.hpp"
#include <chrono>
#include <exception>
#include <new>
#include <stdexcept>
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
        } catch (const std::invalid_argument & error) {
            return evaluator::failure(
                TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                error.what(),
                request.symbolic_backend == TEXSOLVE_SYMBOLIC_GINAC
                    ? "ginac"
                    : "symengine"
            );
        } catch (const std::bad_alloc &) {
            return evaluator::failure(
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_ITERATION_LIMIT,
                "evaluator ran out of memory"
            );
        } catch (const std::exception & error) {
            return evaluator::failure(
                TEXSOLVE_STATUS_INTERNAL_ERROR,
                TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                std::string("evaluator failed: ") + error.what()
            );
        } catch (...) {
            return evaluator::failure(
                TEXSOLVE_STATUS_INTERNAL_ERROR,
                TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                "evaluator failed with an unknown exception"
            );
        }
    }

} // namespace texsolve
