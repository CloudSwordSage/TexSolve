#pragma once

#include "texsolve/evaluator/common.hpp"

namespace texsolve::evaluator {

    Evaluation evaluate_symengine(
        const Node & root,
        const EvaluationConfig & config
    );
    Evaluation evaluate_ginac(
        const Node & root,
        const EvaluationConfig & config
    );
    int32_t select_symbolic_backend(const EvaluateRequest & request);
    Evaluation dispatch_symbolic_backend(
        int32_t selected,
        const EvaluateRequest & request,
        const EvaluationConfig & config
    );

} // namespace texsolve::evaluator
