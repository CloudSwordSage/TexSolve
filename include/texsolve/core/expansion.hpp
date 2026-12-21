#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "texsolve/core/types.hpp"
#include "texsolve/model/ast.hpp"

namespace texsolve::core {

    /**
     * Mutable state for one request's recursive user-function expansion.
     *
     * Referenced definitions, active-function stack, error output, node
     * counter, and deadline must outlive the expansion call. Failure writes
     * the first diagnostic into error; the partially expanded AST must be
     * discarded and no definition committed.
     */
    struct FunctionExpansionContext {
            const std::map<std::string, Definition> & definitions;
            std::vector<std::string> & active;
            texsolve::ParseOutput & error;
            uint32_t max_depth = 0;
            uint32_t max_nodes = 0;
            uint64_t & node_count;
            std::chrono::steady_clock::time_point deadline;
    };

    /** Count AST nodes, returning limit + 1 once the count exceeds limit. */
    uint64_t count_nodes(const texsolve::Node & node, uint64_t limit);

    /**
     * Expand user-function calls in node in place.
     *
     * Returns false and records the first failure in context.error when the
     * deadline, arity, recursion, nesting, or node budget is violated; node
     * may have been partially rewritten on failure.
     */
    bool expand_functions(
        texsolve::Node & node,
        FunctionExpansionContext & context
    );

    /** Return whether an explicit operation is compatible with root syntax. */
    bool operation_matches(int32_t operation, const texsolve::Node & root);

    /**
     * Resolve AUTO to a concrete operation from root syntax; explicit
     * operations are returned unchanged.
     */
    int32_t resolve_operation(int32_t requested, const texsolve::Node & root);

    /** Map an expansion diagnostic code to its public status code. */
    texsolve_status status_from_expansion_error(int32_t code);

} // namespace texsolve::core
