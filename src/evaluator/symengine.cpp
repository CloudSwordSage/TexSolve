#include "texsolve/evaluator/dispatch.hpp"
#include "texsolve/evaluator/common.hpp"
#include "texsolve/evaluator/fold.hpp"
#include "texsolve/evaluator/integrals.hpp"
#include "texsolve/evaluator/limit_series.hpp"
#include "texsolve/evaluator/scalar.hpp"
#include <string>

namespace texsolve::evaluator {

    Evaluation evaluate_symengine(
        const Node & root,
        const EvaluationConfig & config
    ) {
        if (contains_fold(root) || contains_factorial(root)) {
            return evaluate_fold(root, config, "symengine");
        }
        if (root.kind == NodeKind::Integral)
            return evaluate_integral(root, config);
        if (root.kind == NodeKind::Limit)
            return evaluate_limit(root, config);
        return evaluate_scalar_expression(root, config);
    }

} // namespace texsolve::evaluator
