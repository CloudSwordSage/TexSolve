#pragma once

#include "texsolve/core/types.hpp"

namespace texsolve::core {

    texsolve_status execute_request(
        texsolve_context & context,
        const texsolve_request & request,
        texsolve_result ** out
    );

    texsolve_status debug_ast(
        texsolve_context & context,
        const texsolve_request & request,
        texsolve_result ** out
    );

} // namespace texsolve::core
