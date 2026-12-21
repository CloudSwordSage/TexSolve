#include "texsolve/mcp/tools/context.hpp"

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "texsolve/mcp/tools/argument_reader.hpp"
#include "texsolve/mcp/tools/result_render.hpp"
#include "texsolve/mcp/tools/support.hpp"

namespace texsolve::mcp::tools {

    namespace {
        bool read_context_limits(
            ArgumentReader & reader,
            texsolve_context_options & options
        ) {
            return reader.read_uint(
                       "precision",
                       kPrecisionRange,
                       options.precision_digits
                   ) &&
                   reader.read_uint(
                       "max_iterations",
                       kIterationRange,
                       options.max_iterations
                   ) &&
                   reader.read_uint(
                       "deadline_ms",
                       kDeadlineRange,
                       options.deadline_ms
                   );
        }

        bool read_context_backends(
            ArgumentReader & reader,
            texsolve_context_options & options
        ) {
            return reader.read_enum(
                       "symbolic_backend",
                       kSymbolicBackendChoices,
                       options.symbolic_backend
                   ) &&
                   reader.read_enum(
                       "linear_algebra_backend",
                       kLinearAlgebraBackendChoices,
                       options.linear_algebra_backend
                   ) &&
                   reader.read_enum(
                       "integration_backend",
                       kIntegrationBackendChoices,
                       options.integration_backend
                   ) &&
                   reader.read_enum(
                       "optimization_backend",
                       kOptimizationBackendChoices,
                       options.optimization_backend
                   );
        }

        bool context_options_changed(const texsolve_context_options & options) {
            const bool has_limit_options = options.precision_digits != 0 ||
                                           options.max_iterations != 0 ||
                                           options.deadline_ms != 0;
            const bool has_backend_options =
                options.symbolic_backend != 0 ||
                options.linear_algebra_backend != 0 ||
                options.integration_backend != 0 ||
                options.optimization_backend != 0;
            return has_limit_options || has_backend_options;
        }

        bool configure_created_context(
            texsolve_context * context,
            const Json & arguments,
            std::string & error
        ) {
            ArgumentReader reader(arguments, error);
            texsolve_context_options options{};
            options.struct_size = sizeof(options);
            options.abi_version = TEXSOLVE_ABI_VERSION;
            if (!read_context_limits(reader, options) ||
                !read_context_backends(reader, options))
                return false;
            if (!context_options_changed(options))
                return true;
            if (texsolve_context_configure(context, &options) !=
                TEXSOLVE_STATUS_OK) {
                error = "the engine rejected the context configuration";
                return false;
            }
            return true;
        }

        struct ContextRequest {
                std::int32_t action = kActionUnset;
                std::string context_id;
        };

        bool read_context_action(
            const Json & arguments,
            std::int32_t & action,
            std::string & error
        ) {
            action = kActionUnset;
            ArgumentReader reader(arguments, error);
            if (!reader.read_enum("action", kContextActionChoices, action))
                return false;
            if (action < 0) {
                error = "missing required argument: action";
                return false;
            }
            return true;
        }

        bool check_create_only_arguments(
            const Json & arguments,
            std::int32_t action,
            std::string & error
        ) {
            if (action == kActionCreate)
                return true;
            for (const char * key :
                 {"precision",
                  "deadline_ms",
                  "max_iterations",
                  "symbolic_backend",
                  "linear_algebra_backend",
                  "integration_backend",
                  "optimization_backend"}) {
                if (arguments.find(key) != nullptr) {
                    error = "argument '" + std::string(key) +
                            "' is only valid with action 'create'";
                    return false;
                }
            }
            return true;
        }

        bool read_context_id(
            const Json & arguments,
            std::int32_t action,
            std::string & context_id,
            std::string & error
        ) {
            const bool is_required =
                action != kActionCreate && action != kActionList;
            if (!is_required && arguments.find("context_id") == nullptr)
                return true;
            ArgumentReader reader(arguments, error);
            if (!reader.read_string("context_id", is_required, context_id))
                return false;
            if (context_id.empty() || context_id.size() > 64) {
                error = "invalid context_id; expected 1-64 characters from "
                        "[A-Za-z0-9_-]";
                return false;
            }
            for (const char character : context_id) {
                const auto byte = static_cast<unsigned char>(character);
                if (std::isalnum(byte) == 0 && character != '-' &&
                    character != '_') {
                    error = "invalid context_id; expected 1-64 characters from "
                            "[A-Za-z0-9_-]";
                    return false;
                }
            }
            return true;
        }

        bool parse_context_request(
            const Json & arguments,
            const ToolDefinition * tool,
            ContextRequest & request,
            std::string & error
        ) {
            if (tool != nullptr &&
                !check_unknown_arguments(arguments, tool->input_schema, error))
                return false;
            if (!read_context_action(arguments, request.action, error))
                return false;
            if (!check_create_only_arguments(arguments, request.action, error))
                return false;
            return read_context_id(
                arguments,
                request.action,
                request.context_id,
                error
            );
        }

        ToolResult make_context_result(
            std::string_view action,
            std::string text
        ) {
            ToolResult outcome;
            outcome.ok = true;
            outcome.text = std::move(text);
            outcome.has_structured = true;
            outcome.structured = Json::object();
            outcome.structured.set("action", std::string(action));
            return outcome;
        }

        ToolResult create_context(
            const Json & arguments,
            ContextStore & contexts,
            const std::string & context_id,
            std::string & error
        ) {
            const auto created = contexts.create(context_id);
            if (!created.error.empty())
                return tool_error(created.error);
            auto lookup = contexts.find(created.id);
            if (lookup.context == nullptr) {
                std::string ignored;
                contexts.destroy(created.id, ignored);
                return tool_error(lookup.error);
            }
            if (!configure_created_context(lookup.context, arguments, error)) {
                std::string ignored;
                contexts.destroy(created.id, ignored);
                return tool_error(error);
            }
            std::string text = "Created persistent context " + created.id +
                               ". " + std::to_string(contexts.size()) + " of " +
                               std::to_string(contexts.limit()) +
                               " context slots are in use. Pass context_id to "
                               "other tools to reuse it.";
            ToolResult outcome = make_context_result("create", std::move(text));
            outcome.structured.set("contextId", created.id);
            return outcome;
        }

        ToolResult list_contexts(const ContextStore & contexts) {
            const auto ids = contexts.ids();
            std::string text = "Live contexts: " + std::to_string(ids.size()) +
                               " of " + std::to_string(contexts.limit()) + ".";
            Json list = Json::array();
            for (const auto & id : ids) {
                text += "\n  " + id;
                list.push(id);
            }
            if (ids.empty())
                text += "\n  (none)";
            ToolResult outcome = make_context_result("list", std::move(text));
            outcome.structured.set("contexts", std::move(list));
            return outcome;
        }

        ToolResult reset_context(
            ContextStore & contexts,
            const std::string & context_id,
            std::string & error
        ) {
            if (!contexts.reset(context_id, error))
                return tool_error(error);
            std::string text = "Cleared definitions in context " + context_id +
                               "; its configuration is preserved.";
            ToolResult outcome = make_context_result("reset", std::move(text));
            outcome.structured.set("contextId", context_id);
            return outcome;
        }

        ToolResult destroy_context(
            ContextStore & contexts,
            const std::string & context_id,
            std::string & error
        ) {
            if (!contexts.destroy(context_id, error))
                return tool_error(error);
            std::string text = "Destroyed context " + context_id + ". " +
                               std::to_string(contexts.size()) +
                               " context slots remain in use.";
            ToolResult outcome =
                make_context_result("destroy", std::move(text));
            outcome.structured.set("contextId", context_id);
            return outcome;
        }

        ToolResult describe_context(
            const ContextStore::Lookup & lookup,
            const std::string & context_id
        ) {
            texsolve_result * raw_snapshot = nullptr;
            const texsolve_status status =
                texsolve_context_snapshot(lookup.context, &raw_snapshot);
            ResultHandle snapshot(raw_snapshot);
            if (status != TEXSOLVE_STATUS_OK || !snapshot) {
                return tool_error(
                    std::string("failed to snapshot context with status ") +
                        std::string(status_name(status)),
                    snapshot.get()
                );
            }
            NodeBudget budget;
            Json node =
                node_to_json(snapshot.get(), make_root_node_context(budget));
            bool truncated = false;
            std::string text;
            append_bounded_text(
                text,
                "Context " + context_id + " snapshot:\n",
                truncated
            );
            const std::size_t prefix_size = text.size();
            render_result(snapshot.get(), 0, text, truncated);
            if (text.size() == prefix_size && !truncated)
                append_bounded_text(text, "(empty snapshot)\n", truncated);
            const std::string details = diagnostics_text(snapshot.get());
            if (!details.empty()) {
                append_bounded_text(text, "\n", truncated);
                append_bounded_text(text, details, truncated);
            }
            ToolResult outcome =
                make_context_result("describe", std::move(text));
            outcome.structured.set("contextId", context_id);
            outcome.structured.set("result", std::move(node));
            return outcome;
        }
    } // namespace

    ToolResult execute_context_tool(
        const Json & arguments,
        ContextStore & contexts
    ) {
        if (!arguments.is_object())
            return tool_error("arguments must be a JSON object");
        std::string error;
        const ToolDefinition * tool = find_tool("texsolve_context");
        ContextRequest request;
        if (!parse_context_request(arguments, tool, request, error))
            return tool_error(error);
        if (request.action == kActionCreate)
            return create_context(
                arguments,
                contexts,
                request.context_id,
                error
            );
        if (request.action == kActionList)
            return list_contexts(contexts);
        auto lookup = contexts.find(request.context_id);
        if (lookup.context == nullptr)
            return tool_error(lookup.error);
        if (request.action == kActionReset)
            return reset_context(contexts, request.context_id, error);
        if (request.action == kActionDestroy)
            return destroy_context(contexts, request.context_id, error);
        return describe_context(lookup, request.context_id);
    }

} // namespace texsolve::mcp::tools
