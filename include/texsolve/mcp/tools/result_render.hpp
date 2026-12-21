#pragma once

#include <cstddef>
#include <string>

#include "texsolve/mcp/json/codec.hpp"
#include "texsolve/mcp/tools/support.hpp"
#include "texsolve/mcp/tools/api.hpp"

namespace texsolve::mcp::tools {

    struct NodeBudget {
            std::size_t remaining = kMaxResultNodes;
            bool truncated = false;
    };

    // Carries the shared node budget and inherited metadata state through
    // recursive JSON conversion; exhaustion marks emitted nodes truncated.
    struct NodeJsonContext {
            NodeBudget & budget;
            std::size_t depth;
            bool include_metadata;
            const texsolve_result * inherited_metadata;
    };

    NodeJsonContext make_root_node_context(NodeBudget & budget);

    /**
     * Convert a borrowed result tree to JSON, charging the shared node budget.
     *
     * When the node or depth budget is exhausted, marks the affected node
     * with "truncated" and sets context.budget.truncated.
     */
    Json node_to_json(const texsolve_result * result, NodeJsonContext context);

    /**
     * Append text within the shared kMaxTextBytes budget. When appending would
     * exceed the budget, appends one truncation notice and sets truncated.
     */
    bool append_bounded_text(
        std::string & out,
        std::string_view text,
        bool & truncated
    );

    /**
     * Append a human-readable rendering of a borrowed result tree to out.
     *
     * Stops at kMaxTextBytes, sets truncated when capped, and appends
     * metadata only for the root node.
     */
    void render_result(
        const texsolve_result * result,
        std::size_t indent,
        std::string & out,
        bool & truncated
    );

    Json diagnostics_to_json(const texsolve_result * result);
    std::string diagnostics_text(const texsolve_result * result);

    /** Build an error ToolResult, optionally appending diagnostic text. */
    ToolResult tool_error(
        std::string message,
        const texsolve_result * result = nullptr
    );

} // namespace texsolve::mcp::tools
