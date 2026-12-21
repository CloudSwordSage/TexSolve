#pragma once

#include "texsolve/evaluator/common.hpp"

namespace texsolve::evaluator {

    Evaluation evaluate_integral(
        const Node & root,
        const EvaluationConfig & config
    );

} // namespace texsolve::evaluator
