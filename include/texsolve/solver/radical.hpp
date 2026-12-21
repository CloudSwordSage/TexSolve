#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "texsolve/solver/equation.hpp"

namespace texsolve::solver {

    const Node * find_fold_node(const Node & root);
    std::optional<SolverOutput> prepare_non_fold_equation(
        const EquationContext & context,
        EquationState & state
    );
    const Node * finite_product_target(
        const Node & root,
        const Node * fold,
        const std::string & symbol
    );
    SolverOutput solve_finite_product_equation(
        const EquationContext & context,
        const Node & target,
        const std::string & symbol
    );
    bool is_sine_equation(const Node & root, const std::string & symbol);
    SolverOutput solve_sine_equation(
        const EquationContext & context,
        const std::string & symbol
    );
    std::optional<RCP<const SymEngine::Set>> compute_symbolic_solutions(
        const EquationContext & context,
        const EquationState & state
    );
    bool match_cube_equation(
        const Node & power_node,
        const Node & value_node,
        std::string_view variable,
        std::vector<RCP<const Basic>> & precomputed_root_values
    );
    std::optional<SolverOutput> search_radical_solutions(
        const EquationContext & context,
        EquationState & state
    );
    SolverOutput solve_image_set_solution(
        const EquationContext & context,
        const RCP<const SymEngine::Set> & solutions
    );

} // namespace texsolve::solver
