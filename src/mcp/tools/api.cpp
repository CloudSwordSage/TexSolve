#include "texsolve/mcp/tools/api.hpp"

#include <exception>
#include <string>
#include <string_view>
#include <vector>

#include "texsolve/mcp/tools/calculation.hpp"
#include "texsolve/mcp/tools/catalog.hpp"
#include "texsolve/mcp/tools/context.hpp"
#include "texsolve/mcp/tools/result_render.hpp"

namespace texsolve::mcp {

    const std::vector<ToolDefinition> & tool_definitions() {
        return tools::catalog();
    }

    const ToolDefinition * find_tool(std::string_view name) {
        for (const auto & tool : tools::catalog()) {
            if (tool.name == name)
                return &tool;
        }
        return nullptr;
    }

    ToolResult call_tool(
        const ToolDefinition & tool,
        const Json & arguments,
        ContextStore & contexts
    ) {
        try {
            if (tool.category == ToolCategory::Context)
                return tools::execute_context_tool(arguments, contexts);
            return tools::execute_calculation(tool, arguments, contexts);
        } catch (const std::exception & exception) {
            return tools::tool_error(
                std::string("internal error: ") + exception.what()
            );
        } catch (...) {
            return tools::tool_error("internal error while running the tool");
        }
    }

} // namespace texsolve::mcp
