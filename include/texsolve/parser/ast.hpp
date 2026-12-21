#pragma once

#include <string>

#include "texsolve/core/ast.hpp"

namespace texsolve::parser {

    void render_node(const Node & node, int indent, std::string & out);

} // namespace texsolve::parser
