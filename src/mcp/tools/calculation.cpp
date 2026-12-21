#include "texsolve/mcp/tools/calculation.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "texsolve/mcp/tools/argument_reader.hpp"
#include "texsolve/mcp/tools/result_render.hpp"
#include "texsolve/mcp/tools/support.hpp"

namespace texsolve::mcp::tools {

    bool ArgumentReader::read_backend_options(
        const ToolDefinition & tool,
        RequestStorage & storage
    ) {
        if (!read_enum(
                "symbolic_backend",
                kSymbolicBackendChoices,
                storage.symbolic_backend
            ))
            return false;
        if (tool.exposes_integration_backend && !read_enum(
                                                    "integration_backend",
                                                    kIntegrationBackendChoices,
                                                    storage.integration_backend
                                                )) {
            return false;
        }
        return read_advanced_backend_options(tool, storage);
    }

    bool ArgumentReader::read_advanced_backend_options(
        const ToolDefinition & tool,
        RequestStorage & storage
    ) {
        if (tool.exposes_linear_algebra_backend &&
            !read_enum(
                "linear_algebra_backend",
                kLinearAlgebraBackendChoices,
                storage.linear_algebra_backend
            )) {
            return false;
        }
        if (!tool.exposes_optimization)
            return true;
        return read_optimization_options(storage);
    }

    bool ArgumentReader::read_optimization_options(RequestStorage & storage) {
        if (!read_enum(
                "optimization_backend",
                kOptimizationBackendChoices,
                storage.optimization_backend
            )) {
            return false;
        }
        return read_enum(
            "optimization_kind",
            kOptimizationKindChoices,
            storage.optimization_kind
        );
    }

    namespace {
        bool read_calculation_limits(
            ArgumentReader & reader,
            RequestStorage & storage
        ) {
            return reader.read_uint(
                       "precision",
                       kPrecisionRange,
                       storage.precision
                   ) &&
                   reader.read_uint(
                       "max_iterations",
                       kIterationRange,
                       storage.max_iterations
                   ) &&
                   reader.read_uint(
                       "deadline_ms",
                       kDeadlineRange,
                       storage.deadline_ms
                   );
        }

        bool validate_optimization_residuals(
            const RequestStorage & storage,
            std::string & error
        ) {
            if (storage.optimization_kind ==
                    TEXSOLVE_OPTIMIZATION_KIND_LEAST_SQUARES &&
                storage.residuals.empty()) {
                error = "optimization_kind 'least_squares' requires at least "
                        "one residual";
                return false;
            }
            if (storage.optimization_kind ==
                    TEXSOLVE_OPTIMIZATION_KIND_GENERAL &&
                !storage.residuals.empty()) {
                error = "optimization_kind 'general' does not accept residuals";
                return false;
            }
            return true;
        }

        // Bindings are read directly for solve and through the optimization
        // branch for optimize, matching the catalog exposure flags.
        bool read_calculation_bindings(
            const ToolDefinition & tool,
            ArgumentReader & reader,
            RequestStorage & storage,
            std::string & error
        ) {
            if (tool.exposes_bindings && !tool.exposes_optimization) {
                if (!reader.read_bindings(storage.bindings))
                    return false;
            }
            if (!tool.exposes_optimization)
                return true;
            if (!reader.read_bindings(storage.bindings, true))
                return false;
            if (!reader.read_residuals(storage.residuals))
                return false;
            return validate_optimization_residuals(storage, error);
        }

        bool read_calculation_request(
            const ToolDefinition & tool,
            const Json & arguments,
            RequestStorage & storage,
            std::string & error
        ) {
            if (!arguments.is_object()) {
                error = "arguments must be a JSON object";
                return false;
            }
            if (!check_unknown_arguments(arguments, tool.input_schema, error))
                return false;

            storage.operation = tool.operation;
            ArgumentReader reader(arguments, error);
            if (!reader.read_string("expression", true, storage.latex))
                return false;
            if (storage.latex.empty()) {
                error = "argument 'expression' must not be empty";
                return false;
            }
            if (tool.operation == TEXSOLVE_OPERATION_DEFINE &&
                arguments.find("context_id") == nullptr) {
                error = "missing required argument: context_id";
                return false;
            }
            if (!read_calculation_limits(reader, storage))
                return false;
            if (!reader.read_backend_options(tool, storage))
                return false;
            return read_calculation_bindings(tool, reader, storage, error);
        }

        texsolve_request make_engine_request(const RequestStorage & storage) {
            texsolve_request request{};
            request.struct_size = sizeof(request);
            request.abi_version = TEXSOLVE_ABI_VERSION;
            request.operation = storage.operation;
            request.precision_digits = storage.precision;
            request.max_iterations = storage.max_iterations;
            request.deadline_ms = storage.deadline_ms;
            request.symbolic_backend = storage.symbolic_backend;
            request.linear_algebra_backend = storage.linear_algebra_backend;
            request.integration_backend = storage.integration_backend;
            request.optimization_backend = storage.optimization_backend;
            request.optimization_kind = storage.optimization_kind;
            request.latex = {storage.latex.data(), storage.latex.size()};
            return request;
        }

        void attach_request_bindings(
            const RequestStorage & storage,
            texsolve_request & request,
            std::vector<texsolve_binding> & bindings
        ) {
            bindings.reserve(storage.bindings.size());
            for (const auto & binding : storage.bindings) {
                texsolve_binding item{};
                item.struct_size = sizeof(item);
                item.name = {binding.name.data(), binding.name.size()};
                item.value_latex = {binding.value.data(), binding.value.size()};
                item.lower_latex = {binding.lower.data(), binding.lower.size()};
                item.upper_latex = {binding.upper.data(), binding.upper.size()};
                bindings.push_back(item);
            }
            if (!bindings.empty()) {
                request.bindings = bindings.data();
                request.binding_count = bindings.size();
                request.binding_stride = sizeof(texsolve_binding);
            }
        }

        void attach_request_residuals(
            const RequestStorage & storage,
            texsolve_request & request,
            std::vector<texsolve_string_view> & residuals
        ) {
            residuals.reserve(storage.residuals.size());
            for (const auto & residual : storage.residuals) {
                residuals.push_back({residual.data(), residual.size()});
            }
            if (!residuals.empty()) {
                request.residuals = residuals.data();
                request.residual_count = residuals.size();
            }
        }

        Json structured_calculation_result(const texsolve_result * result) {
            Json structured = Json::object();
            NodeBudget budget;
            Json node = node_to_json(result, make_root_node_context(budget));
            for (const auto & member : node.members()) {
                structured.set(member.first, member.second);
            }
            structured.set("status", "ok");
            Json diagnostics = diagnostics_to_json(result);
            if (!diagnostics.items().empty())
                structured.set("diagnostics", std::move(diagnostics));
            return structured;
        }

        std::string format_result_text(const texsolve_result * result) {
            std::string text;
            bool truncated = false;
            render_result(result, 0, text, truncated);
            if (text.empty())
                append_bounded_text(text, "(empty result)", truncated);
            append_bounded_text(text, "\nkind: ", truncated);
            append_bounded_text(
                text,
                result_kind_name(texsolve_result_kind(result)),
                truncated
            );
            append_bounded_text(text, "\n", truncated);
            const std::string backend =
                string_of(texsolve_result_backend(result));
            if (!backend.empty()) {
                append_bounded_text(text, "backend: ", truncated);
                append_bounded_text(text, backend, truncated);
                append_bounded_text(text, "\n", truncated);
            }
            const std::string warnings = diagnostics_text(result);
            if (!warnings.empty()) {
                append_bounded_text(text, "diagnostics:\n", truncated);
                append_bounded_text(text, warnings, truncated);
            }
            return text;
        }

        ToolResult build_calculation_outcome(const texsolve_result * result) {
            Json structured = structured_calculation_result(result);
            std::string text = format_result_text(result);
            ToolResult outcome;
            outcome.ok = true;
            outcome.text = std::move(text);
            outcome.has_structured = true;
            outcome.structured = std::move(structured);
            return outcome;
        }

        ToolResult execute_prepared_request(
            texsolve_context * context,
            const RequestStorage & storage
        ) {
            texsolve_request request = make_engine_request(storage);
            std::vector<texsolve_binding> bindings;
            std::vector<texsolve_string_view> residuals;
            attach_request_bindings(storage, request, bindings);
            attach_request_residuals(storage, request, residuals);

            texsolve_result * raw_result = nullptr;
            const texsolve_status status =
                texsolve_execute(context, &request, &raw_result);
            ResultHandle result(raw_result);
            if (status != TEXSOLVE_STATUS_OK) {
                return tool_error(
                    std::string("computation failed with status ") +
                        std::string(status_name(status)),
                    result.get()
                );
            }
            if (!result)
                return tool_error("the engine returned no result");
            return build_calculation_outcome(result.get());
        }
    } // namespace

    ToolResult execute_calculation(
        const ToolDefinition & tool,
        const Json & arguments,
        ContextStore & contexts
    ) {
        std::string error;
        RequestStorage storage;
        if (!read_calculation_request(tool, arguments, storage, error))
            return tool_error(error);

        texsolve_context * context = nullptr;
        std::optional<ScopedContext> temporary;
        if (arguments.find("context_id") != nullptr) {
            std::string context_id;
            ArgumentReader reader(arguments, error);
            if (!reader.read_string("context_id", false, context_id))
                return tool_error(error);
            auto lookup = contexts.find(context_id);
            if (lookup.context == nullptr)
                return tool_error(lookup.error);
            context = lookup.context;
        } else {
            temporary.emplace();
            if (!temporary->error().empty())
                return tool_error(temporary->error());
            context = temporary->get();
        }
        if (context == nullptr)
            return tool_error("failed to obtain a TexSolve context");

        return execute_prepared_request(context, storage);
    }

} // namespace texsolve::mcp::tools
