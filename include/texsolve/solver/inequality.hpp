#pragma once

#include <string_view>

#include "texsolve/solver/common.hpp"

namespace texsolve::solver {

    bool is_inequality_relation(std::string_view relation);
    SolverOutput solve_inequality(const Node & root, uint32_t precision);

} // namespace texsolve::solver
