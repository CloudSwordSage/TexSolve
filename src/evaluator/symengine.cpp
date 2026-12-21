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
        if (root.kind == NodeKind::Limit)
            return evaluate_limit(root, config);
        if (root.kind == NodeKind::Integral)
            return evaluate_integral(root, config);
        if (root.kind == NodeKind::Derivative && root.children.size() != 1) {
            return failure(
                TEXSOLVE_STATUS_SEMANTIC_ERROR,
                TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                "derivative requires an expression",
                "symengine"
            );
        }
        return evaluate_scalar_expression(root, config);
    }

} // namespace texsolve::evaluator
