#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "texsolve/evaluator/common.hpp"

namespace texsolve::evaluator {

    struct ScalarContext {
            const std::map<std::string, Node> & bindings;
            const std::map<std::string, RCP<const Basic>> * locals = nullptr;
            uint32_t max_iterations = 0;
            uint64_t & iterations;
            std::chrono::steady_clock::time_point deadline{};
            Evaluation & error;
    };

    struct ScalarTarget {
            const Node * expression = nullptr;
            std::vector<std::string> derivative_variables;
    };

    std::optional<RCP<const Basic>> scalar_expression(
        const Node & node,
        const ScalarContext & context
    );
    ScalarTarget resolve_scalar_target(const Node & root);
    Evaluation evaluate_scalar_expression(
        const Node & root,
        const EvaluationConfig & config
    );

} // namespace texsolve::evaluator
