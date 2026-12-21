#pragma once

#include "common/texsolve.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace texsolve {

    enum class NodeKind {
        Integer,
        Real,
        Symbol,
        Unary,
        Binary,
        Call,
        Definition,
        Relation,
        Matrix,
        Derivative,
        Integral,
        Limit,
        Fold,
        Optimization,
        Ode
    };

    struct Node {
            NodeKind kind = NodeKind::Symbol;
            std::string text;
            std::size_t begin = 0;
            std::size_t end = 0;
            std::vector<Node> children;
    };

    struct ParseOutput {
            bool ok = false;
            Node root;
            std::string ast;
            std::string message;
            std::size_t error_begin = 0;
            std::size_t error_end = 0;
            int32_t diagnostic_code = TEXSOLVE_DIAGNOSTIC_UNEXPECTED_TOKEN;
            uint32_t node_count = 0;
    };

} // namespace texsolve
