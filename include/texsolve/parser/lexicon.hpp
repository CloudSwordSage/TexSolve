#pragma once

#include <string_view>

namespace texsolve::parser {

    inline constexpr std::string_view kGreek[] = {
        "alpha",  "beta",  "gamma", "delta", "epsilon", "theta",
        "lambda", "mu",    "rho",   "sigma", "tau",     "phi",
        "chi",    "psi",   "omega", "Gamma", "Delta",   "Theta",
        "Lambda", "Sigma", "Phi",   "Psi",   "Omega"
    };

    inline constexpr std::string_view kSimpleFunctions[] = {
        "sin",
        "cos",
        "tan",
        "arcsin",
        "arccos",
        "arctan",
        "sinh",
        "cosh",
        "tanh",
        "exp",
        "ln",
        "abs",
        "floor",
        "ceil"
    };

} // namespace texsolve::parser
