#pragma once

#include <string_view>

#include "common/texsolve.h"

namespace texsolve::cli {

    int execute(
        texsolve_context * context,
        std::string_view input,
        int operation,
        bool debug
    );

} // namespace texsolve::cli
