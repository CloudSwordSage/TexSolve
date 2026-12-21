#pragma once

#include <map>
#include <optional>
#include <string>

#include "texsolve/evaluator/common.hpp"

namespace texsolve::evaluator {

    enum class GrowthClass {
        Bounded,
        Logarithmic,
        Polynomial,
        Exponential,
        Unknown
    };

    struct AsymptoticInfo {
            GrowthClass growth = GrowthClass::Unknown;
            int degree = 0;
            std::optional<RCP<const Basic>> limit;
            std::optional<RCP<const Basic>> leading;
            bool oscillatory = false;
    };

    struct AsymptoticContext {
            std::string variable;
            int infinity_sign = 1;
            const std::map<std::string, Node> & bindings;
    };

    RCP<const Basic> integer_basic(int value);
    int growth_rank(const AsymptoticInfo & value);
    int numeric_sign(const RCP<const Basic> & value);
    AsymptoticInfo asymptotic_info(
        const Node & node,
        const AsymptoticContext & context
    );

} // namespace texsolve::evaluator
