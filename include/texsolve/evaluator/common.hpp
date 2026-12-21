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
#include "texsolve/core/ast.hpp"

namespace texsolve::evaluator {

    using SymEngine::Basic;
    using SymEngine::RCP;

    inline constexpr std::string_view kSqrtPrefix = "sqrt:";

    struct EvaluationConfig {
            int32_t operation = 0;
            const std::map<std::string, Node> & bindings;
            uint32_t precision = 0;
            uint32_t max_iterations = 0;
            std::chrono::steady_clock::time_point deadline{};
            int32_t integration_backend = 0;
    };

    std::string exact_real_syntax(std::string_view value);
    bool is_odd_root_degree(std::string_view degree);
    const Node * negative_numeric_literal(const Node & node);
    std::string strip_latex_spaces(std::string text);
    bool is_product_operator(std::string_view op);
    const Node * real_symbol_square_base(const Node & node);
    std::string symbol_name(std::string value);
    std::vector<std::string> variables_from_derivative(std::string_view text);
    const Node * odd_root_power_base(
        const Node & radicand,
        std::string_view degree
    );
    bool real_symbol(
        const Node & symbol,
        const std::map<std::string, Node> * bindings
    );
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
    std::string node_latex(const Node & node);
    bool contains_variable_named(const Node & node, std::string_view variable);
    bool is_one_literal(const Node & node);
    bool is_x_squared_plus_one(const Node & node, const std::string & variable);
    bool is_exponential_of_variable(
        const Node & node,
        const std::string & variable
    );
    Evaluation failure(
        int32_t status,
        int32_t code,
        std::string message,
        std::string backend = {}
    );

} // namespace texsolve::evaluator
