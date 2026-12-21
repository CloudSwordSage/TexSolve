#pragma once

#include <cstdint>

#include "texsolve/core/types.hpp"

namespace texsolve::core {

    texsolve_status status_from_parse_error(int32_t code);
    texsolve_status validate_request(const texsolve_request & request);
    texsolve_status check_request_limits(
        const texsolve_request & request,
        texsolve_result ** out
    );
    Config effective_config(
        const texsolve_context & context,
        const texsolve_request & request
    );
    Config config_from_options(const texsolve_context_options & options);

} // namespace texsolve::core
