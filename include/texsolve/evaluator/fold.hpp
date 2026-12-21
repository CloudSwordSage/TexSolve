#pragma once

#include <optional>
#include <string>

#include "texsolve/evaluator/scalar.hpp"

namespace texsolve::evaluator {

    bool contains_fold(const Node & node);
    bool contains_factorial(const Node & node);
    std::optional<RCP<const Basic>> scalar_fold_expression(
        const Node & node,
        const ScalarContext & context
    );
    RCP<const Basic> scalar_symbol_expression(
        const Node & node,
        const ScalarContext & context
    );
    Evaluation evaluate_fold(
        const Node & root,
        const EvaluationConfig & config,
        std::string backend
    );

} // namespace texsolve::evaluator
