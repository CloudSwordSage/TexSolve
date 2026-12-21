#include "texsolve/mcp/tools/result_render.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace texsolve::mcp::tools {

    NodeJsonContext make_root_node_context(NodeBudget & budget) {
        return NodeJsonContext{budget, 0, true, nullptr};
    }

    namespace {
        void append_node_scalar_fields(
            Json & node,
            const texsolve_result * result
        ) {
            node.set(
                "kind",
                std::string(result_kind_name(texsolve_result_kind(result)))
            );
            const std::string name = string_of(texsolve_result_name(result));
            if (!name.empty())
                node.set("name", name);
            const std::string exact =
                string_of(texsolve_result_exact_latex(result));
            if (!exact.empty())
                node.set("exactLatex", exact);
            const std::string approximation =
                string_of(texsolve_result_approximation(result));
            if (!approximation.empty())
                node.set("approximation", approximation);
            const std::string backend =
                string_of(texsolve_result_backend(result));
            if (!backend.empty())
                node.set("backend", backend);
        }

        void append_node_children(
            Json & node,
            const texsolve_result * result,
            NodeJsonContext & context,
            const texsolve_result * child_inherited
        ) {
            const std::size_t child_count = texsolve_result_child_count(result);
            if (child_count == 0)
                return;
            Json children = Json::array();
            for (std::size_t index = 0; index < child_count; ++index) {
                if (context.budget.remaining == 0) {
                    node.set("truncated", true);
                    context.budget.truncated = true;
                    break;
                }
                children.push(node_to_json(
                    texsolve_result_child(result, index),
                    NodeJsonContext{
                        context.budget,
                        context.depth + 1,
                        context.include_metadata,
                        child_inherited
                    }
                ));
            }
            if (!children.items().empty())
                node.set("children", std::move(children));
        }

        void append_node_metadata(
            Json & node,
            const texsolve_result * metadata,
            NodeJsonContext & context
        ) {
            if (!context.include_metadata || metadata == nullptr ||
                metadata == context.inherited_metadata) {
                return;
            }
            if (context.budget.remaining == 0) {
                node.set("truncated", true);
                context.budget.truncated = true;
                return;
            }
            // A metadata accessor returns the metadata inherited from the
            // nearest ancestor. Only emit it where it first appears; the
            // metadata node itself never carries nested metadata.
            node.set(
                "metadata",
                node_to_json(
                    metadata,
                    NodeJsonContext{
                        context.budget,
                        context.depth + 1,
                        false,
                        nullptr
                    }
                )
            );
        }
    } // namespace

    Json node_to_json(const texsolve_result * result, NodeJsonContext context) {
        Json node = Json::object();
        if (result == nullptr) {
            node.set("kind", "none");
            return node;
        }
        append_node_scalar_fields(node, result);
        if (context.budget.remaining == 0 || context.depth >= kMaxResultDepth) {
            node.set("truncated", true);
            context.budget.truncated = true;
            return node;
        }
        --context.budget.remaining;
        const texsolve_result * metadata = texsolve_result_metadata(result);
        const texsolve_result * child_inherited =
            metadata != nullptr ? metadata : context.inherited_metadata;
        append_node_children(node, result, context, child_inherited);
        append_node_metadata(node, metadata, context);
        return node;
    }

    namespace {
        std::string indent_of(std::size_t indent) {
            return std::string(indent * kIndentSpaces, ' ');
        }

        void append_limited(
            std::string & out,
            std::string_view text,
            bool & truncated
        ) {
            append_bounded_text(out, text, truncated);
        }
    } // namespace

    bool append_bounded_text(
        std::string & out,
        std::string_view text,
        bool & truncated
    ) {
        if (truncated)
            return false;
        if (text.size() > kMaxTextBytes - out.size()) {
            static constexpr std::string_view notice = "\n[result truncated]\n";
            if (notice.size() <= kMaxTextBytes - out.size())
                out.append(notice);
            truncated = true;
            return false;
        }
        out.append(text);
        return true;
    }

    namespace {
        void append_result_header(
            std::string & out,
            const texsolve_result * result,
            std::size_t indent,
            bool & truncated
        ) {
            const std::string prefix = indent_of(indent);
            append_limited(out, prefix, truncated);
            const std::string name = string_of(texsolve_result_name(result));
            if (!name.empty())
                append_limited(out, name + ": ", truncated);
            const std::string exact =
                string_of(texsolve_result_exact_latex(result));
            const std::string approximation =
                string_of(texsolve_result_approximation(result));
            if (!exact.empty()) {
                append_limited(out, exact, truncated);
                if (!approximation.empty() && approximation != exact) {
                    append_limited(out, " ~= " + approximation, truncated);
                }
                append_limited(out, "\n", truncated);
            } else if (!approximation.empty()) {
                append_limited(out, approximation + "\n", truncated);
            } else {
                append_limited(
                    out,
                    std::string(
                        result_kind_name(texsolve_result_kind(result))
                    ) + "\n",
                    truncated
                );
            }
        }

        void append_result_children(
            std::string & out,
            const texsolve_result * result,
            std::size_t indent,
            bool & truncated
        ) {
            const std::size_t child_count = texsolve_result_child_count(result);
            for (std::size_t index = 0; index < child_count; ++index) {
                render_result(
                    texsolve_result_child(result, index),
                    indent + 1,
                    out,
                    truncated
                );
                if (truncated)
                    return;
            }
        }

        void append_result_metadata(
            std::string & out,
            const texsolve_result * result,
            bool & truncated
        ) {
            const texsolve_result * metadata = texsolve_result_metadata(result);
            if (metadata == nullptr ||
                texsolve_result_child_count(metadata) == 0)
                return;
            append_limited(out, "\nmetadata:\n", truncated);
            const std::size_t count = texsolve_result_child_count(metadata);
            for (std::size_t index = 0; index < count; ++index) {
                render_result(
                    texsolve_result_child(metadata, index),
                    1,
                    out,
                    truncated
                );
                if (truncated)
                    return;
            }
        }
    } // namespace

    void render_result(
        const texsolve_result * result,
        std::size_t indent,
        std::string & out,
        bool & truncated
    ) {
        if (result == nullptr || truncated)
            return;
        append_result_header(out, result, indent, truncated);
        if (truncated)
            return;
        append_result_children(out, result, indent, truncated);
        if (truncated)
            return;
        if (indent == 0)
            append_result_metadata(out, result, truncated);
    }

    namespace {
        template <typename Visitor>
        void for_each_diagnostic(
            const texsolve_result * result,
            Visitor && visitor
        ) {
            if (result == nullptr)
                return;
            const std::size_t count = texsolve_result_diagnostic_count(result);
            for (std::size_t index = 0; index < count; ++index) {
                texsolve_diagnostic diagnostic{};
                diagnostic.struct_size = sizeof(diagnostic);
                if (texsolve_result_diagnostic(result, index, &diagnostic) !=
                    TEXSOLVE_STATUS_OK)
                    continue;
                visitor(diagnostic);
            }
        }
    } // namespace

    Json diagnostics_to_json(const texsolve_result * result) {
        Json diagnostics = Json::array();
        for_each_diagnostic(
            result,
            [&diagnostics](const texsolve_diagnostic & diagnostic) {
                Json item = Json::object();
                item.set(
                    "severity",
                    std::string(severity_name(diagnostic.severity))
                );
                item.set(
                    "code",
                    std::string(diagnostic_code_name(diagnostic.code))
                );
                item.set(
                    "beginByte",
                    static_cast<std::uint64_t>(diagnostic.begin_byte)
                );
                item.set(
                    "endByte",
                    static_cast<std::uint64_t>(diagnostic.end_byte)
                );
                item.set("message", string_of(diagnostic.message));
                diagnostics.push(std::move(item));
            }
        );
        return diagnostics;
    }

    std::string diagnostics_text(const texsolve_result * result) {
        std::string text;
        bool truncated = false;
        for_each_diagnostic(
            result,
            [&text, &truncated](const texsolve_diagnostic & diagnostic) {
                append_bounded_text(text, "[", truncated);
                append_bounded_text(
                    text,
                    std::to_string(diagnostic.begin_byte),
                    truncated
                );
                append_bounded_text(text, ",", truncated);
                append_bounded_text(
                    text,
                    std::to_string(diagnostic.end_byte),
                    truncated
                );
                append_bounded_text(text, ") ", truncated);
                append_bounded_text(
                    text,
                    string_of(diagnostic.message),
                    truncated
                );
                append_bounded_text(text, " (", truncated);
                append_bounded_text(
                    text,
                    severity_name(diagnostic.severity),
                    truncated
                );
                append_bounded_text(text, ", ", truncated);
                append_bounded_text(
                    text,
                    diagnostic_code_name(diagnostic.code),
                    truncated
                );
                append_bounded_text(text, ")\n", truncated);
            }
        );
        return text;
    }

    ToolResult tool_error(std::string message, const texsolve_result * result) {
        ToolResult outcome;
        outcome.ok = false;
        std::string text;
        bool truncated = false;
        append_bounded_text(
            text,
            "TexSolve error: " + std::move(message),
            truncated
        );
        if (result != nullptr) {
            const std::string details = diagnostics_text(result);
            if (!details.empty()) {
                append_bounded_text(text, "\n", truncated);
                append_bounded_text(text, details, truncated);
            }
        }
        outcome.text = std::move(text);
        return outcome;
    }

} // namespace texsolve::mcp::tools
