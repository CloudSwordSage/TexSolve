#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "texsolve/mcp/context/store.hpp"
#include "texsolve/mcp/json/codec.hpp"

namespace texsolve::mcp {

    enum class ToolCategory { Calculation, Context };

    /** One tool exposed by tools/list, including its JSON Schemas. */
    struct ToolDefinition {
            std::string name;
            std::string title;
            std::string description;
            Json input_schema;
            Json output_schema;
            ToolCategory category = ToolCategory::Calculation;
            std::int32_t operation = 0;
            bool exposes_integration_backend = false;
            bool exposes_linear_algebra_backend = false;
            bool exposes_optimization = false;
            bool exposes_bindings = false;
    };

    struct ToolResult {
            bool ok = true;
            std::string text;
            bool has_structured = false;
            Json structured;
    };

    const std::vector<ToolDefinition> & tool_definitions();
    const ToolDefinition * find_tool(std::string_view name);

    /**
     * Validate arguments and run one tool.
     *
     * Calculation failures are returned as ok=false with a diagnostic text so
     * the caller can answer with an MCP tool error; unknown tools are a
     * protocol error and are rejected before this call.
     */
    ToolResult call_tool(
        const ToolDefinition & tool,
        const Json & arguments,
        ContextStore & contexts
    );

} // namespace texsolve::mcp
