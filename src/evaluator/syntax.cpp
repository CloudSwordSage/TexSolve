#include "texsolve/evaluator/dispatch.hpp"
#include "texsolve/evaluator/common.hpp"
#include <cstdint>

namespace texsolve::evaluator {

    int32_t select_symbolic_backend(const EvaluateRequest & request) {
        if (request.symbolic_backend != TEXSOLVE_SYMBOLIC_AUTO)
            return request.symbolic_backend;
        return request.operation == TEXSOLVE_OPERATION_FACTOR
                   ? TEXSOLVE_SYMBOLIC_GINAC
                   : TEXSOLVE_SYMBOLIC_SYMENGINE;
    }

    Evaluation dispatch_symbolic_backend(
        int32_t selected,
        const EvaluateRequest & request,
        const EvaluationConfig & config
    ) {
        if (selected == TEXSOLVE_SYMBOLIC_SYMENGINE) {
            if (request.operation == TEXSOLVE_OPERATION_FACTOR) {
                return failure(
                    TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "SymEngine does not provide polynomial factorization",
                    "symengine"
                );
            }
            return evaluate_symengine(request.root, config);
        }
        if (selected == TEXSOLVE_SYMBOLIC_GINAC) {
            return evaluate_ginac(request.root, config);
        }
        return failure(
            TEXSOLVE_STATUS_INVALID_ARGUMENT,
            TEXSOLVE_DIAGNOSTIC_BACKEND_MISSING,
            "unknown symbolic backend"
        );
    }

} // namespace texsolve::evaluator
