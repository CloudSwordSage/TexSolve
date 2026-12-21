#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/texsolve.h"
#include "texsolve/evaluator/api.hpp"
#include "texsolve/evaluator/symengine_support.hpp"
#include "texsolve/model/ast.hpp"
#include "texsolve/symbolic/syntax.hpp"

namespace texsolve::evaluator {

    using SymEngine::Basic;
    using SymEngine::RCP;

    using symbolic::classify_symengine_scalar;
    using symbolic::exact_real_syntax;
    using symbolic::is_odd_root_degree;
    using symbolic::is_product_operator;
    using symbolic::kSqrtPrefix;
    using symbolic::negative_numeric_literal;
    using symbolic::odd_root_power_base;
    using symbolic::real_symbol;
    using symbolic::real_symbol_square_base;
    using symbolic::strip_latex_spaces;
    using symbolic::symbol_name;
    using symbolic::symengine_latex;
    using symbolic::to_backend_syntax;

    struct EvaluationConfig {
            int32_t operation = 0;
            const std::map<std::string, Node> & bindings;
            uint32_t precision = 0;
            uint32_t max_iterations = 0;
            std::chrono::steady_clock::time_point deadline{};
            int32_t integration_backend = 0;
    };

    std::vector<std::string> variables_from_derivative(std::string_view text);
    void assign_symengine_scalar(
        Evaluation & result,
        const Basic & expression,
        uint32_t precision
    );
    RCP<const Basic> complex_inverse_trig_identity(
        const RCP<const Basic> & expression
    );
    RCP<const Basic> symengine_expression(
        const Node & node,
        const std::map<std::string, Node> & bindings
    );
    Evaluation failure(
        int32_t status,
        int32_t code,
        std::string message,
        std::string backend = {}
    );

} // namespace texsolve::evaluator
