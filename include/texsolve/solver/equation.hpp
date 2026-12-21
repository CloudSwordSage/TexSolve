#pragma once

#include <chrono>
#include <map>
#include <string>
#include <vector>

#include "texsolve/solver/common.hpp"

namespace texsolve::solver {

    struct EquationContext {
            const Node & root;
            const std::map<std::string, Node> & bindings;
            uint32_t max_iterations;
            uint32_t precision;
            std::chrono::steady_clock::time_point deadline;
    };

    struct EquationState {
            std::vector<std::string> symbols;
            const Node * fold = nullptr;
            RCP<const Basic> expression;
            std::vector<RCP<const Basic>> precomputed_root_values;
            std::vector<RCP<const Basic>> values;
            RCP<const SymEngine::Symbol> variable;
            RCP<const SymEngine::Set> solutions;
            bool radical_solution_set_is_finite = false;
    };

    SolverOutput solve_equation(const SolveRequest & request);

} // namespace texsolve::solver
