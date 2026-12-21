#include "texsolve/mcp/tools/schemas.hpp"

#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

#include "texsolve/mcp/tools/support.hpp"

namespace texsolve::mcp::tools {

    namespace {
        Json string_schema(std::string description) {
            Json schema = Json::object();
            schema.set("type", "string");
            schema.set("description", std::move(description));
            return schema;
        }

        Json integer_schema(
            std::string description,
            std::int64_t minimum,
            std::int64_t maximum
        ) {
            Json schema = Json::object();
            schema.set("type", "integer");
            schema.set("description", std::move(description));
            schema.set("minimum", minimum);
            schema.set("maximum", maximum);
            return schema;
        }

        Json enum_schema(
            std::string description,
            std::initializer_list<const char *> values
        ) {
            Json schema = Json::object();
            schema.set("type", "string");
            schema.set("description", std::move(description));
            Json items = Json::array();
            for (const char * value : values)
                items.push(std::string(value));
            schema.set("enum", std::move(items));
            return schema;
        }
    } // namespace

    Json string_array(std::initializer_list<const char *> values) {
        Json result = Json::array();
        for (const char * value : values)
            result.push(std::string(value));
        return result;
    }

    namespace {
        Json root_object_schema(Json properties, Json required) {
            Json schema = Json::object();
            schema.set(
                "$schema",
                "https://json-schema.org/draft/2020-12/schema"
            );
            schema.set("type", "object");
            schema.set("properties", std::move(properties));
            schema.set("required", std::move(required));
            schema.set("additionalProperties", false);
            return schema;
        }

        Json referenced_schema(std::string_view reference) {
            Json schema = Json::object();
            schema.set("$ref", std::string(reference));
            return schema;
        }

        Json expression_schema(const char * description) {
            Json schema = string_schema(description);
            schema.set("minLength", 1);
            schema.set(
                "maxLength",
                static_cast<std::int64_t>(kMaxExpressionBytes)
            );
            return schema;
        }

        Json context_id_schema() {
            Json schema = string_schema(
                "Identifier of a persistent context. When creating a context, "
                "pass a "
                "custom id such as 'fx' (1-64 characters from [A-Za-z0-9_-]); "
                "omit it to "
                "let the server generate ctx-N. For other actions, use an "
                "existing id. "
                "Omit it on calculation tools to run statelessly."
            );
            schema.set(
                "pattern",
                std::string("^[A-Za-z0-9_-]{1,") +
                    std::to_string(kMaxIdentifierLength) + "}$"
            );
            return schema;
        }

        Json precision_schema() {
            return integer_schema(
                "Decimal precision in digits (1-1000). Defaults to the engine "
                "default of 15.",
                kMinPrecision,
                kMaxPrecision
            );
        }

        Json deadline_schema() {
            return integer_schema(
                "Soft computation deadline in milliseconds (1-600000). The "
                "engine checks the "
                "deadline at safe points; it does not forcibly terminate "
                "threads.",
                kMinDeadlineMs,
                kMaxDeadlineMs
            );
        }

        Json iterations_schema() {
            return integer_schema(
                "Maximum solver iterations (1-1000000).",
                kMinIterations,
                kMaxIterations
            );
        }

        Json symbolic_backend_schema() {
            return enum_schema(
                "Symbolic backend. 'auto' lets the engine choose.",
                {"auto", "symengine", "ginac"}
            );
        }
    } // namespace

    Json integration_backend_schema() {
        return enum_schema(
            "Numerical integration backend. 'auto' lets the engine choose.",
            {"auto", "gsl", "boost"}
        );
    }

    Json linear_backend_schema() {
        return enum_schema(
            "Linear algebra backend. 'auto' lets the engine choose.",
            {"auto", "eigen", "armadillo"}
        );
    }

    Json optimization_backend_schema() {
        return enum_schema(
            "Optimization backend. 'auto' lets the engine choose.",
            {"auto", "ceres", "nlopt"}
        );
    }

    Json optimization_kind_schema() {
        return enum_schema(
            "Optimization problem kind. 'auto' selects least squares when "
            "residuals are present, "
            "otherwise a general objective. 'general' requires expression "
            "to be a min/max problem. "
            "'least_squares' requires at least one residual.",
            {"auto", "general", "least_squares"}
        );
    }

    namespace {
        Json binding_value_object_schema() {
            Json value_object = Json::object();
            value_object.set("type", "object");
            Json value_properties = Json::object();
            value_properties.set(
                "value",
                string_schema("Initial value or substitution value as LaTeX.")
            );
            value_properties.set(
                "lower",
                string_schema("Lower bound as LaTeX (optimization only).")
            );
            value_properties.set(
                "upper",
                string_schema("Upper bound as LaTeX (optimization only).")
            );
            value_object.set("properties", std::move(value_properties));
            value_object.set("required", string_array({"value"}));
            value_object.set("additionalProperties", false);
            return value_object;
        }

        Json binding_property_schema() {
            Json alternatives = Json::array();
            Json string_alternative = Json::object();
            string_alternative.set("type", "string");
            alternatives.push(std::move(string_alternative));
            alternatives.push(binding_value_object_schema());
            Json additional = Json::object();
            additional.set("oneOf", std::move(alternatives));
            return additional;
        }

        Json binding_property_names_schema() {
            Json names = Json::object();
            names.set(
                "pattern",
                std::string("^[A-Za-z_][A-Za-z0-9_]{0,") +
                    std::to_string(kMaxIdentifierLength - 1) + "}$"
            );
            return names;
        }
    } // namespace

    Json bindings_schema() {
        Json schema = Json::object();
        schema.set("type", "object");
        schema.set(
            "description",
            "Named LaTeX values. A string sets the value; an object can "
            "also set lower/upper bounds. "
            "Optimization variables require an initial value. Names must "
            "be unique."
        );
        schema.set("maxProperties", static_cast<std::int64_t>(kMaxBindings));
        schema.set("propertyNames", binding_property_names_schema());
        schema.set("additionalProperties", binding_property_schema());
        return schema;
    }

    Json residuals_schema() {
        Json items = string_schema(
            "One residual expression as LaTeX; the objective is the sum of "
            "squares."
        );
        items.set("minLength", 1);
        items.set(
            "maxLength",
            static_cast<std::int64_t>(kMaxBindingValueBytes)
        );
        Json schema = Json::object();
        schema.set("type", "array");
        schema.set(
            "description",
            "Residual expressions for least-squares optimization. The "
            "engine minimizes their sum of squares."
        );
        schema.set("minItems", 1);
        schema.set("maxItems", static_cast<std::int64_t>(kMaxResiduals));
        schema.set("items", std::move(items));
        return schema;
    }

    namespace {
        void add_common_properties(Json & properties) {
            properties.set("precision", precision_schema());
            properties.set("deadline_ms", deadline_schema());
            properties.set("max_iterations", iterations_schema());
            properties.set("symbolic_backend", symbolic_backend_schema());
            properties.set("context_id", context_id_schema());
        }
    } // namespace

    Json calculation_input_schema(
        const char * expression_description,
        const char * required_expression,
        bool require_context
    ) {
        Json properties = Json::object();
        properties.set("expression", expression_schema(expression_description));
        add_common_properties(properties);
        Json required = string_array({required_expression});
        if (require_context)
            required.push(std::string("context_id"));
        return root_object_schema(std::move(properties), std::move(required));
    }

    namespace {
        Json node_kind_schema() {
            Json kinds = Json::array();
            for (const auto & entry : kResultKindNames)
                kinds.push(std::string(entry.name));
            Json schema = Json::object();
            schema.set("type", "string");
            schema.set("description", "Stable TexSolve result kind.");
            schema.set("enum", std::move(kinds));
            return schema;
        }

        void add_node_text_properties(Json & properties) {
            properties.set(
                "name",
                string_schema(
                    "Optional name assigned by the engine (for example a "
                    "variable, "
                    "root field, or metadata key)."
                )
            );
            properties.set(
                "exactLatex",
                string_schema(
                    "Exact LaTeX result when the engine produced one."
                )
            );
            properties.set(
                "approximation",
                string_schema(
                    "Decimal approximation when the engine produced one."
                )
            );
            properties.set(
                "backend",
                string_schema("Backend that produced this value, when known.")
            );
        }

        Json node_children_schema() {
            Json children = Json::object();
            children.set("type", "array");
            children.set(
                "description",
                "Direct mathematical children in engine order."
            );
            children.set("items", referenced_schema("#/$defs/node"));
            children.set(
                "maxItems",
                static_cast<std::int64_t>(kMaxResultNodes)
            );
            return children;
        }

        Json node_truncated_schema() {
            Json truncated = Json::object();
            truncated.set("type", "boolean");
            truncated.set(
                "description",
                "Present and true when the server capped this result subtree."
            );
            return truncated;
        }

        Json node_properties() {
            Json properties = Json::object();
            properties.set("kind", node_kind_schema());
            add_node_text_properties(properties);
            properties.set("children", node_children_schema());
            properties.set("metadata", referenced_schema("#/$defs/node"));
            properties.set("truncated", node_truncated_schema());
            return properties;
        }

        Json node_schema() {
            Json node = Json::object();
            node.set("type", "object");
            node.set("properties", node_properties());
            node.set("required", string_array({"kind"}));
            node.set("additionalProperties", false);
            return node;
        }

        Json diagnostic_properties() {
            Json properties = Json::object();
            properties.set(
                "severity",
                enum_schema(
                    "Diagnostic severity.",
                    {"info", "warning", "error"}
                )
            );
            properties.set(
                "code",
                string_schema("Stable diagnostic code name.")
            );
            properties.set(
                "beginByte",
                integer_schema(
                    "Inclusive UTF-8 byte offset in the input.",
                    0,
                    static_cast<std::int64_t>(kMaxExpressionBytes)
                )
            );
            properties.set(
                "endByte",
                integer_schema(
                    "Exclusive UTF-8 byte offset in the input.",
                    0,
                    static_cast<std::int64_t>(kMaxExpressionBytes)
                )
            );
            properties.set(
                "message",
                string_schema("Human-readable diagnostic message.")
            );
            return properties;
        }

        Json diagnostic_schema() {
            Json schema = Json::object();
            schema.set("type", "object");
            schema.set("properties", diagnostic_properties());
            schema.set(
                "required",
                string_array(
                    {"severity", "code", "beginByte", "endByte", "message"}
                )
            );
            schema.set("additionalProperties", false);
            return schema;
        }

        Json calculation_output_properties() {
            Json properties = node_properties();
            Json status = Json::object();
            status.set("type", "string");
            status.set(
                "description",
                "Tool execution status. Successful results use 'ok'."
            );
            status.set("enum", string_array({"ok"}));
            properties.set("status", std::move(status));
            Json diagnostics = Json::object();
            diagnostics.set("type", "array");
            diagnostics.set(
                "description",
                "Non-fatal diagnostics emitted while computing the result."
            );
            diagnostics.set("items", referenced_schema("#/$defs/diagnostic"));
            properties.set("diagnostics", std::move(diagnostics));
            return properties;
        }

        Json output_schema_definitions() {
            Json definitions = Json::object();
            definitions.set("node", node_schema());
            definitions.set("diagnostic", diagnostic_schema());
            return definitions;
        }
    } // namespace

    Json calculation_output_schema() {
        Json schema = root_object_schema(
            calculation_output_properties(),
            string_array({"status", "kind"})
        );
        schema.set("$defs", output_schema_definitions());
        return schema;
    }

    Json context_input_schema() {
        Json properties = Json::object();
        properties.set(
            "action",
            enum_schema(
                "Context operation: create, reset, destroy, list, or "
                "describe.",
                {"create", "reset", "destroy", "list", "describe"}
            )
        );
        properties.set("context_id", context_id_schema());
        properties.set("precision", precision_schema());
        properties.set("deadline_ms", deadline_schema());
        properties.set("max_iterations", iterations_schema());
        properties.set("symbolic_backend", symbolic_backend_schema());
        properties.set("linear_algebra_backend", linear_backend_schema());
        properties.set("integration_backend", integration_backend_schema());
        properties.set("optimization_backend", optimization_backend_schema());
        return root_object_schema(
            std::move(properties),
            string_array({"action"})
        );
    }

    namespace {
        Json context_output_properties() {
            Json properties = Json::object();
            properties.set(
                "action",
                enum_schema(
                    "Context operation that was performed.",
                    {"create", "reset", "destroy", "list", "describe"}
                )
            );
            properties.set(
                "contextId",
                string_schema(
                    "Context id created or addressed by the operation."
                )
            );
            Json contexts = Json::object();
            contexts.set("type", "array");
            contexts.set("description", "Live context ids in creation order.");
            Json context_item = Json::object();
            context_item.set("type", "string");
            contexts.set("items", std::move(context_item));
            properties.set("contexts", std::move(contexts));
            properties.set("result", referenced_schema("#/$defs/node"));
            Json diagnostics = Json::object();
            diagnostics.set("type", "array");
            diagnostics.set("items", referenced_schema("#/$defs/diagnostic"));
            properties.set("diagnostics", std::move(diagnostics));
            return properties;
        }
    } // namespace

    Json context_output_schema() {
        Json schema = root_object_schema(
            context_output_properties(),
            string_array({"action"})
        );
        schema.set("$defs", output_schema_definitions());
        return schema;
    }

} // namespace texsolve::mcp::tools
