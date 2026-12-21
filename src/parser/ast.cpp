#include "texsolve/parser/ast.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace texsolve::parser {

    namespace {

        const char * kind_name(NodeKind kind) {
            switch (kind) {
                case NodeKind::Integer:
                    return "Integer";
                case NodeKind::Real:
                    return "Real";
                case NodeKind::Symbol:
                    return "Symbol";
                case NodeKind::Unary:
                    return "Unary";
                case NodeKind::Binary:
                    return "Binary";
                case NodeKind::Call:
                    return "Call";
                case NodeKind::Definition:
                    return "Definition";
                case NodeKind::Relation:
                    return "Relation";
                case NodeKind::Matrix:
                    return "Matrix";
                case NodeKind::Derivative:
                    return "Derivative";
                case NodeKind::Integral:
                    return "Integral";
                case NodeKind::Limit:
                    return "Limit";
                case NodeKind::Fold:
                    return "Fold";
                case NodeKind::Optimization:
                    return "Optimization";
                case NodeKind::Ode:
                    return "Ode";
            }
            return "Unknown";
        }

        std::string escape_payload(std::string_view value) {
            std::string result;
            for (const char ch : value) {
                if (ch == '\\' || ch == '"')
                    result.push_back('\\');
                result.push_back(ch);
            }
            return result;
        }

    } // namespace

    void render_node(const Node & node, int indent, std::string & out) {
        out.append(static_cast<std::size_t>(indent) * 2, ' ');
        out += kind_name(node.kind);
        out += " [" + std::to_string(node.begin) + ',' +
               std::to_string(node.end) + ")";
        if (!node.text.empty())
            out += " " + escape_payload(node.text);
        out.push_back('\n');
        for (const auto & child : node.children)
            render_node(child, indent + 1, out);
    }

} // namespace texsolve::parser
