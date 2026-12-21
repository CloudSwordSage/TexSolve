#pragma once

#include "texsolve/mcp/context/store.hpp"
#include "texsolve/mcp/json/codec.hpp"
#include "texsolve/mcp/tools/api.hpp"

namespace texsolve::mcp::tools {

    ToolResult execute_context_tool(
        const Json & arguments,
        ContextStore & contexts
    );

} // namespace texsolve::mcp::tools
