#pragma once

#include <complex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "texsolve/solver/common.hpp"

namespace texsolve::solver {

    void collect_symbols(
        const Node & node,
        std::vector<std::string> & symbols,
        const std::vector<std::string> & bound = {}
    );
    bool is_zero(const Node & node);
    bool is_sine_of(const Node & node, std::string_view variable);
    SolverOutput empty_root_set(uint32_t precision);
    SolverOutput symbolic_solution(std::string exact, uint32_t precision);
    std::optional<std::vector<std::complex<double>>> numeric_polynomial_roots(
        const RCP<const Basic> & expression,
        const RCP<const SymEngine::Symbol> & variable
    );
    SolverOutput numeric_polynomial_root_set(
        const std::vector<std::complex<double>> & roots,
        uint32_t precision
    );

} // namespace texsolve::solver
