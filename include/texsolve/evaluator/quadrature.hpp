#pragma once

#include <cstdint>
#include <map>
#include <string>

#include "texsolve/evaluator/common.hpp"

namespace texsolve::evaluator {

    Evaluation numeric_integral(
        const Node & root,
        const std::map<std::string, Node> & bindings,
        int32_t backend,
        uint32_t precision
    );

} // namespace texsolve::evaluator
