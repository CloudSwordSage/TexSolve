#pragma once

#include "texsolve/evaluator/common.hpp"

namespace texsolve::evaluator {

    Evaluation evaluate_limit(
        const Node & root,
        const EvaluationConfig & config
    );

} // namespace texsolve::evaluator
