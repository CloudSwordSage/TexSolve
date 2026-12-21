#pragma once

#include "texsolve/evaluator/common.hpp"

#include <chrono>
#include <cstdint>
#include <map>
#include <string>

namespace texsolve::evaluator {

    Evaluation numeric_integral(
        const Node & root,
        const std::map<std::string, Node> & bindings,
        int32_t backend,
        uint32_t precision,
        std::chrono::steady_clock::time_point deadline
    );

} // namespace texsolve::evaluator
