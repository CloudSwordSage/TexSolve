#pragma once

#include <initializer_list>

#include "texsolve/mcp/json/codec.hpp"

namespace texsolve::mcp::tools {

    Json string_array(std::initializer_list<const char *> values);
    Json calculation_input_schema(
        const char * expression_description,
        const char * required_expression = "expression",
        bool require_context = false
    );
    Json integration_backend_schema();
    Json linear_backend_schema();
    Json optimization_backend_schema();
    Json optimization_kind_schema();
    Json bindings_schema();
    Json residuals_schema();
    Json calculation_output_schema();
    Json context_input_schema();
    Json context_output_schema();

} // namespace texsolve::mcp::tools
