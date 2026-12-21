#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "texsolve/model/ast.hpp"

namespace texsolve {

    /**
     * Parse one TexSolve LaTeX request into an AST and diagnostic DTO without
     * rendering debug text.
     */
    ParseOutput parse(
        std::string_view input,
        uint32_t max_depth,
        uint32_t max_nodes
    );

    /**
     * Parse one TexSolve LaTeX request and render its deterministic debug tree.
     */
    ParseOutput parse_for_debug(
        std::string_view input,
        uint32_t max_depth,
        uint32_t max_nodes
    );

    /** Return whether a byte string is well-formed UTF-8. */
    bool is_valid_utf8(std::string_view input);

    namespace parser {
        void render_node(const Node & node, int indent, std::string & out);
    }

} // namespace texsolve
