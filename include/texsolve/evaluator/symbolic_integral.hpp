#pragma once

#include <optional>
#include <string>

#include "texsolve/evaluator/common.hpp"

namespace texsolve::evaluator {

    std::optional<std::string> integrate_simple(
        const Node & node,
        const std::string & variable
    );

} // namespace texsolve::evaluator
