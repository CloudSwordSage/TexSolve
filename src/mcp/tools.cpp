#include "texsolve/mcp/tools.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace texsolve::mcp {
    namespace {

        constexpr std::size_t kMaxExpressionBytes = 65536;
        constexpr std::size_t kMaxBindingValueBytes = 8192;
        constexpr std::size_t kMaxBindings = 32;
        constexpr std::size_t kMaxResiduals = 32;
        constexpr std::size_t kMaxTextBytes = 262144;
        constexpr std::size_t kMaxResultNodes = 20000;
        constexpr std::size_t kMaxResultDepth = 32;
        constexpr std::size_t kMaxIdentifierLength = 64;
        constexpr std::size_t kIndentSpaces = 2;
        constexpr std::uint32_t kMinPrecision = 1;
        constexpr std::uint32_t kMaxPrecision = 1000;
        constexpr std::uint32_t kMinIterations = 1;
        constexpr std::uint32_t kMaxIterations = 1000000;
        constexpr std::uint32_t kMinDeadlineMs = 1;
        constexpr std::uint32_t kMaxDeadlineMs = 600000;

        std::string_view text_of(texsolve_string_view view) {
            if (view.data == nullptr || view.size == 0)
                return {};
            return {view.data, view.size};
        }

        std::string string_of(texsolve_string_view view) {
            return std::string(text_of(view));
        }

        struct NameEntry {
                std::int32_t value;
                std::string_view name;
        };

        template <std::size_t N>
        std::string_view lookup_name(
            const std::array<NameEntry, N> & entries,
            std::int32_t value,
            std::string_view fallback
        ) {
            for (const auto & entry : entries) {
                if (entry.value == value)
                    return entry.name;
            }
            return fallback;
        }

        constexpr std::array<NameEntry, 16> kResultKindNames{
            {
             {TEXSOLVE_RESULT_NONE, "none"},
             {TEXSOLVE_RESULT_INTEGER, "integer"},
             {TEXSOLVE_RESULT_RATIONAL, "rational"},
             {TEXSOLVE_RESULT_REAL, "real"},
             {TEXSOLVE_RESULT_COMPLEX, "complex"},
             {TEXSOLVE_RESULT_SYMBOLIC, "symbolic"},
             {TEXSOLVE_RESULT_BOOLEAN, "boolean"},
             {TEXSOLVE_RESULT_LIST, "list"},
             {TEXSOLVE_RESULT_MAPPING, "mapping"},
             {TEXSOLVE_RESULT_MATRIX, "matrix"},
             {TEXSOLVE_RESULT_ROOT_SET, "root_set"},
             {TEXSOLVE_RESULT_ROOT, "root"},
             {TEXSOLVE_RESULT_OPTIMUM, "optimum"},
             {TEXSOLVE_RESULT_TRAJECTORY, "trajectory"},
             {TEXSOLVE_RESULT_SAMPLE, "sample"},
             {TEXSOLVE_RESULT_METADATA, "metadata"},
             }
        };

        std::string_view result_kind_name(std::int32_t kind) {
            return lookup_name(kResultKindNames, kind, "unknown");
        }

        constexpr std::array<NameEntry, 15> kStatusNames{
            {
             {TEXSOLVE_STATUS_OK, "OK"},
             {TEXSOLVE_STATUS_INVALID_ARGUMENT, "INVALID_ARGUMENT"},
             {TEXSOLVE_STATUS_ABI_MISMATCH, "ABI_MISMATCH"},
             {TEXSOLVE_STATUS_INVALID_UTF8, "INVALID_UTF8"},
             {TEXSOLVE_STATUS_PARSE_ERROR, "PARSE_ERROR"},
             {TEXSOLVE_STATUS_SEMANTIC_ERROR, "SEMANTIC_ERROR"},
             {TEXSOLVE_STATUS_OPERATION_MISMATCH, "OPERATION_MISMATCH"},
             {TEXSOLVE_STATUS_UNSUPPORTED, "UNSUPPORTED"},
             {TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION, "NO_ANALYTIC_SOLUTION"},
             {TEXSOLVE_STATUS_BACKEND_UNAVAILABLE, "BACKEND_UNAVAILABLE"},
             {TEXSOLVE_STATUS_BACKEND_UNSUPPORTED, "BACKEND_UNSUPPORTED"},
             {TEXSOLVE_STATUS_NOT_CONVERGED, "NOT_CONVERGED"},
             {TEXSOLVE_STATUS_RESOURCE_LIMIT, "RESOURCE_LIMIT"},
             {TEXSOLVE_STATUS_DEADLINE_EXCEEDED, "DEADLINE_EXCEEDED"},
             {TEXSOLVE_STATUS_INTERNAL_ERROR, "INTERNAL_ERROR"},
             }
        };

        std::string_view status_name(texsolve_status status) {
            return lookup_name(kStatusNames, status, "UNKNOWN_STATUS");
        }

        constexpr std::array<NameEntry, 3> kSeverityNames{
            {
             {TEXSOLVE_SEVERITY_INFO, "info"},
             {TEXSOLVE_SEVERITY_WARNING, "warning"},
             {TEXSOLVE_SEVERITY_ERROR, "error"},
             }
        };

        std::string_view severity_name(std::int32_t severity) {
            return lookup_name(kSeverityNames, severity, "info");
        }

        constexpr std::array<NameEntry, 25> kDiagnosticCodeNames{
            {
             {TEXSOLVE_DIAGNOSTIC_NONE, "none"},
             {TEXSOLVE_DIAGNOSTIC_INVALID_UTF8, "invalid_utf8"},
             {TEXSOLVE_DIAGNOSTIC_UNKNOWN_COMMAND, "unknown_command"},
             {TEXSOLVE_DIAGNOSTIC_UNEXPECTED_TOKEN, "unexpected_token"},
             {TEXSOLVE_DIAGNOSTIC_TRAILING_INPUT, "trailing_input"},
             {TEXSOLVE_DIAGNOSTIC_INVALID_SPAN, "invalid_span"},
             {TEXSOLVE_DIAGNOSTIC_UNKNOWN_NAME, "unknown_name"},
             {TEXSOLVE_DIAGNOSTIC_DUPLICATE_NAME, "duplicate_name"},
             {TEXSOLVE_DIAGNOSTIC_ARITY_MISMATCH, "arity_mismatch"},
             {TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR, "domain_error"},
             {TEXSOLVE_DIAGNOSTIC_DIMENSION_MISMATCH, "dimension_mismatch"},
             {TEXSOLVE_DIAGNOSTIC_SINGULAR_MATRIX, "singular_matrix"},
             {TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM, "incomplete_problem"},
             {TEXSOLVE_DIAGNOSTIC_OPERATION_CONFLICT, "operation_conflict"},
             {TEXSOLVE_DIAGNOSTIC_INPUT_LIMIT, "input_limit"},
             {TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT, "nesting_limit"},
             {TEXSOLVE_DIAGNOSTIC_AST_NODE_LIMIT, "ast_node_limit"},
             {TEXSOLVE_DIAGNOSTIC_ITERATION_LIMIT, "iteration_limit"},
             {TEXSOLVE_DIAGNOSTIC_PRECISION_LIMIT, "precision_limit"},
             {TEXSOLVE_DIAGNOSTIC_DEADLINE, "deadline"},
             {TEXSOLVE_DIAGNOSTIC_BACKEND_MISSING, "backend_missing"},
             {TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY, "backend_capability"},
             {TEXSOLVE_DIAGNOSTIC_NOT_CONVERGED, "not_converged"},
             {TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE, "numerical_failure"},
             {TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION, "internal_exception"},
             }
        };

        std::string_view diagnostic_code_name(std::int32_t code) {
            return lookup_name(kDiagnosticCodeNames, code, "unknown_code");
        }

        // ---------------------------------------------------------------------------
        // JSON Schema helpers
        // ---------------------------------------------------------------------------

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

        Json string_array(std::initializer_list<const char *> values) {
            Json result = Json::array();
            for (const char * value : values)
                result.push(std::string(value));
            return result;
        }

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
            schema.set(
                "maxProperties",
                static_cast<std::int64_t>(kMaxBindings)
            );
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

        void add_common_properties(Json & properties) {
            properties.set("precision", precision_schema());
            properties.set("deadline_ms", deadline_schema());
            properties.set("max_iterations", iterations_schema());
            properties.set("symbolic_backend", symbolic_backend_schema());
            properties.set("context_id", context_id_schema());
        }

        Json calculation_input_schema(
            const char * expression_description,
            const char * required_expression = "expression",
            bool require_context = false
        ) {
            Json properties = Json::object();
            properties.set(
                "expression",
                expression_schema(expression_description)
            );
            add_common_properties(properties);
            Json required = string_array({required_expression});
            if (require_context)
                required.push(std::string("context_id"));
            return root_object_schema(
                std::move(properties),
                std::move(required)
            );
        }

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
            properties.set(
                "optimization_backend",
                optimization_backend_schema()
            );
            return root_object_schema(
                std::move(properties),
                string_array({"action"})
            );
        }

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

        Json context_output_schema() {
            Json schema = root_object_schema(
                context_output_properties(),
                string_array({"action"})
            );
            schema.set("$defs", output_schema_definitions());
            return schema;
        }

        // ---------------------------------------------------------------------------
        // Tool catalog
        // ---------------------------------------------------------------------------

        struct ToolSpec {
                std::string name;
                std::string title;
                std::string description;
                std::int32_t operation;
                Json input_schema;
        };

        ToolDefinition make_calculation_tool(ToolSpec spec) {
            ToolDefinition tool;
            tool.name = std::move(spec.name);
            tool.title = std::move(spec.title);
            tool.description = std::move(spec.description);
            tool.input_schema = std::move(spec.input_schema);
            tool.output_schema = calculation_output_schema();
            tool.category = ToolCategory::Calculation;
            tool.operation = spec.operation;
            return tool;
        }

        void append_evaluation_tools(std::vector<ToolDefinition> & tools) {
            tools.push_back(make_calculation_tool(
                ToolSpec{
                    "texsolve_evaluate",
                    "Evaluate a LaTeX expression",
                    "Evaluate a LaTeX mathematical expression. Returns the "
                    "exact "
                    "LaTeX value and, when available, "
                    "a decimal approximation. Use this for arithmetic, "
                    "functions, "
                    "constants, and numeric values.",
                    TEXSOLVE_OPERATION_EVALUATE,
                    calculation_input_schema(
                        "LaTeX expression to evaluate, for example "
                        "'\\frac{1}{3}+\\frac{1}{6}' or "
                        "'\\sqrt{2}'. Do not include $ or \\( \\) delimiters."
                    )
                }
            ));

            tools.push_back(make_calculation_tool(
                ToolSpec{
                    "texsolve_simplify",
                    "Simplify a LaTeX expression",
                    "Simplify a LaTeX expression and preserve exact rational "
                    "arithmetic where possible. "
                    "The result includes the simplified LaTeX form and an "
                    "approximation when one exists.",
                    TEXSOLVE_OPERATION_SIMPLIFY,
                    calculation_input_schema(
                        "LaTeX expression to simplify, for example "
                        "'\\frac{x^2-1}{x-1}' or "
                        "'\\sin{x}^2+\\cos{x}^2'."
                    )
                }
            ));
        }

        void append_expansion_tools(std::vector<ToolDefinition> & tools) {
            tools.push_back(make_calculation_tool(
                ToolSpec{
                    "texsolve_expand",
                    "Expand a LaTeX expression",
                    "Expand products and powers of sums in a LaTeX expression, "
                    "for "
                    "example '(x+1)^3'.",
                    TEXSOLVE_OPERATION_EXPAND,
                    calculation_input_schema(
                        "LaTeX expression to expand, for example '(x+1)^3'."
                    )
                }
            ));

            tools.push_back(make_calculation_tool(
                ToolSpec{
                    "texsolve_factor",
                    "Factor a LaTeX expression",
                    "Factor a polynomial or integer expression in LaTeX, for "
                    "example 'x^2-1'.",
                    TEXSOLVE_OPERATION_FACTOR,
                    calculation_input_schema(
                        "LaTeX expression to factor, for example 'x^2-1'."
                    )
                }
            ));
        }

        void append_solve_tool(std::vector<ToolDefinition> & tools) {
            tools.push_back(make_calculation_tool(
                ToolSpec{
                    "texsolve_solve",
                    "Solve equations or inequalities",
                    "Solve an equation, inequality, or relation set. Returns a "
                    "root set or solution mapping with "
                    "multiplicities and search kinds. Provide initial guesses "
                    "through bindings when a numeric root "
                    "search is needed.",
                    TEXSOLVE_OPERATION_SOLVE,
                    calculation_input_schema(
                        "Equation, inequality, or relation set in LaTeX, for "
                        "example 'x^2-1=0' or "
                        "'\\begin{cases}x+y=2\\\\x-y=0\\end{cases}'."
                    )
                }
            ));
        }

        void append_calculus_tools(std::vector<ToolDefinition> & tools) {
            tools.push_back(make_calculation_tool(
                ToolSpec{
                    "texsolve_differentiate",
                    "Differentiate a LaTeX expression",
                    "Compute an ordinary or partial derivative. Use LaTeX "
                    "derivative notation, for example "
                    "'\\frac{d}{dx}{x^2}' or '\\frac{\\partial}{\\partial "
                    "x}{xy}'.",
                    TEXSOLVE_OPERATION_DIFFERENTIATE,
                    calculation_input_schema(
                        "Derivative expression in LaTeX, for example "
                        "'\\frac{d}{dx}{x^2}'."
                    )
                }
            ));

            tools.push_back(make_calculation_tool(
                ToolSpec{
                    "texsolve_integrate",
                    "Integrate a LaTeX expression",
                    "Compute an indefinite, definite, or double integral. "
                    "Include "
                    "the differential, for example "
                    "'\\int x^2\\,dx' or '\\int_{0}^{1}x^2\\,dx'. Definite "
                    "integrals may use a numerical backend.",
                    TEXSOLVE_OPERATION_INTEGRATE,
                    calculation_input_schema(
                        "Integral in LaTeX, including the differential, for "
                        "example "
                        "'\\int_{0}^{1}x^2\\,dx'."
                    )
                }
            ));
        }

        void append_limit_tool(std::vector<ToolDefinition> & tools) {
            tools.push_back(make_calculation_tool(
                ToolSpec{
                    "texsolve_limit",
                    "Compute a limit",
                    "Compute a limit in LaTeX, for example '\\lim_{x\\to "
                    "0}\\frac{\\sin{x}}{x}'. One-sided limits "
                    "use a plus or minus superscript after the arrow target.",
                    TEXSOLVE_OPERATION_LIMIT,
                    calculation_input_schema(
                        "Limit expression in LaTeX, for example "
                        "'\\lim_{x\\to 0}\\frac{\\sin{x}}{x}'."
                    )
                }
            ));
        }

        void append_series_tools(std::vector<ToolDefinition> & tools) {
            tools.push_back(make_calculation_tool(
                ToolSpec{
                    "texsolve_sum",
                    "Evaluate a finite sum",
                    "Evaluate a finite sum. Bounds must be finite and use the "
                    "form "
                    "'\\sum_{k=1}^{10}k'.",
                    TEXSOLVE_OPERATION_SUM,
                    calculation_input_schema(
                        "Finite sum in LaTeX with finite integer bounds, for "
                        "example "
                        "'\\sum_{k=1}^{10}k'."
                    )
                }
            ));

            tools.push_back(make_calculation_tool(
                ToolSpec{
                    "texsolve_product",
                    "Evaluate a finite product",
                    "Evaluate a finite product. Bounds must be finite and use "
                    "the "
                    "form '\\prod_{k=1}^{5}k'.",
                    TEXSOLVE_OPERATION_PRODUCT,
                    calculation_input_schema(
                        "Finite product in LaTeX with finite integer bounds, "
                        "for "
                        "example "
                        "'\\prod_{k=1}^{5}k'."
                    )
                }
            ));
        }

        void append_linear_algebra_tool(std::vector<ToolDefinition> & tools) {
            tools.push_back(make_calculation_tool(
                ToolSpec{
                    "texsolve_linear_algebra",
                    "Matrix and linear algebra operations",
                    "Evaluate matrices, determinants, rank, inverse, "
                    "eigenvalues, "
                    "and eigenvectors. Use LaTeX "
                    "matrix environments such as "
                    "'\\begin{pmatrix}1&2\\\\3&4\\end{pmatrix}' and matrix "
                    "builtins "
                    "such as '\\det', '\\operatorname{rank}', "
                    "'\\operatorname{inv}', "
                    "'\\operatorname{eigenvalues}', and "
                    "'\\operatorname{eigenvectors}'.",
                    TEXSOLVE_OPERATION_LINEAR_ALGEBRA,
                    calculation_input_schema(
                        "Matrix expression in LaTeX, for example "
                        "'\\det\\begin{pmatrix}1&2\\\\3&4\\end{pmatrix}'. "
                        "Linear "
                        "equation "
                        "systems are solved with texsolve_solve."
                    )
                }
            ));
        }

        void append_optimization_tool(std::vector<ToolDefinition> & tools) {
            tools.push_back(make_calculation_tool(
                ToolSpec{
                    "texsolve_optimize",
                    "Solve a continuous optimization problem",
                    "Minimize or maximize a continuous objective. Declare "
                    "variables in the min/max subscript, "
                    "provide an initial value for every variable through "
                    "bindings, "
                    "and append constraints to the "
                    "expression, for example '\\min_{x,y}{(x-1)^2+y^2}' or "
                    "'\\min_{x}{x^2},\\;x\\ge 1'. "
                    "For least-squares problems set optimization_kind to "
                    "'least_squares' and provide residuals.",
                    TEXSOLVE_OPERATION_OPTIMIZE,
                    calculation_input_schema(
                        "Optimization problem in LaTeX, for example "
                        "'\\min_{x,y}{(x-1)^2+y^2}'."
                    )
                }
            ));
        }

        void append_ode_tool(std::vector<ToolDefinition> & tools) {
            tools.push_back(make_calculation_tool(
                ToolSpec{
                    "texsolve_ode",
                    "Solve an ODE initial value problem",
                    "Solve an ordinary differential equation initial value "
                    "problem. Provide the equation, every "
                    "required initial condition, and the integration interval, "
                    "for "
                    "example "
                    "'\\frac{dy}{dt}=y,\\;y(0)=1,\\;t\\in[0,1]'.",
                    TEXSOLVE_OPERATION_ODE_IVP,
                    calculation_input_schema(
                        "ODE initial value problem in LaTeX, for example "
                        "'\\frac{dy}{dt}=y,\\;y(0)=1,\\;t\\in[0,1]'."
                    )
                }
            ));
        }

        void append_define_tool(std::vector<ToolDefinition> & tools) {
            tools.push_back(make_calculation_tool(
                ToolSpec{
                    "texsolve_define",
                    "Define a variable or function in a context",
                    "Store a variable or function definition in a persistent "
                    "context so later calls on the same "
                    "context can reference it. This tool requires context_id; "
                    "stateless calls cannot retain "
                    "definitions. Example: 'f(x):=x^2+1' or 'a:=10'.",
                    TEXSOLVE_OPERATION_DEFINE,
                    calculation_input_schema(
                        "Definition in LaTeX, for example 'f(x):=x^2+1' or "
                        "'a:=10'.",
                        "expression",
                        true
                    )
                }
            ));
        }

        ToolDefinition make_context_tool() {
            ToolDefinition tool;
            tool.name = "texsolve_context";
            tool.title = "Manage persistent TexSolve contexts";
            tool.description =
                "Create, describe, reset, or destroy persistent calculation "
                "contexts, or list live context ids. "
                "Each context has isolated variables, functions, precision "
                "defaults, and backend preferences. "
                "Context state is never shared implicitly with stateless tool "
                "calls.";
            tool.input_schema = context_input_schema();
            tool.output_schema = context_output_schema();
            tool.category = ToolCategory::Context;
            return tool;
        }

        // Additional per-tool parameters are declared after construction so
        // the shared schema builder stays small; each schema remains a
        // plain JSON Schema object.
        void decorate_tool_schemas(std::vector<ToolDefinition> & tools) {
            for (auto & tool : tools) {
                Json * properties = tool.input_schema.find("properties");
                if (properties == nullptr)
                    continue;
                if (tool.name == "texsolve_integrate") {
                    tool.exposes_integration_backend = true;
                    properties->set(
                        "integration_backend",
                        integration_backend_schema()
                    );
                } else if (tool.name == "texsolve_linear_algebra") {
                    tool.exposes_linear_algebra_backend = true;
                    properties->set(
                        "linear_algebra_backend",
                        linear_backend_schema()
                    );
                } else if (tool.name == "texsolve_solve") {
                    tool.exposes_bindings = true;
                    properties->set("bindings", bindings_schema());
                } else if (tool.name == "texsolve_optimize") {
                    tool.exposes_optimization = true;
                    properties->set(
                        "optimization_backend",
                        optimization_backend_schema()
                    );
                    properties->set(
                        "optimization_kind",
                        optimization_kind_schema()
                    );
                    properties->set("bindings", bindings_schema());
                    properties->set("residuals", residuals_schema());
                    tool.input_schema.set(
                        "required",
                        string_array({"expression", "bindings"})
                    );
                }
            }
        }

        std::vector<ToolDefinition> make_definitions() {
            std::vector<ToolDefinition> tools;
            append_evaluation_tools(tools);
            append_expansion_tools(tools);
            append_solve_tool(tools);
            append_calculus_tools(tools);
            append_limit_tool(tools);
            append_series_tools(tools);
            append_linear_algebra_tool(tools);
            append_optimization_tool(tools);
            append_ode_tool(tools);
            append_define_tool(tools);
            tools.push_back(make_context_tool());
            decorate_tool_schemas(tools);
            return tools;
        }

        // The catalog is immutable after first use and shared by tools/list and
        // tools/call.
        const std::vector<ToolDefinition> & catalog() {
            static const std::vector<ToolDefinition> tools = make_definitions();
            return tools;
        }

        // ---------------------------------------------------------------------------
        // Argument parsing
        // ---------------------------------------------------------------------------

        struct BindingStorage {
                std::string name;
                std::string value;
                std::string lower;
                std::string upper;
        };

        struct RequestStorage {
                std::int32_t operation = TEXSOLVE_OPERATION_AUTO;
                std::string latex;
                std::uint32_t precision = 0;
                std::uint32_t max_iterations = 0;
                std::uint32_t deadline_ms = 0;
                std::int32_t symbolic_backend = TEXSOLVE_SYMBOLIC_AUTO;
                std::int32_t linear_algebra_backend =
                    TEXSOLVE_LINEAR_ALGEBRA_AUTO;
                std::int32_t integration_backend = TEXSOLVE_INTEGRATION_AUTO;
                std::int32_t optimization_backend = TEXSOLVE_OPTIMIZATION_AUTO;
                std::int32_t optimization_kind =
                    TEXSOLVE_OPTIMIZATION_KIND_AUTO;
                std::vector<BindingStorage> bindings;
                std::vector<std::string> residuals;
        };

        struct EnumChoice {
                std::string_view name;
                std::int32_t value;
        };

        constexpr std::array<EnumChoice, 3> kSymbolicBackendChoices{
            {
             {"auto", TEXSOLVE_SYMBOLIC_AUTO},
             {"symengine", TEXSOLVE_SYMBOLIC_SYMENGINE},
             {"ginac", TEXSOLVE_SYMBOLIC_GINAC},
             }
        };

        constexpr std::array<EnumChoice, 3> kLinearAlgebraBackendChoices{
            {
             {"auto", TEXSOLVE_LINEAR_ALGEBRA_AUTO},
             {"eigen", TEXSOLVE_LINEAR_ALGEBRA_EIGEN},
             {"armadillo", TEXSOLVE_LINEAR_ALGEBRA_ARMADILLO},
             }
        };

        constexpr std::array<EnumChoice, 3> kIntegrationBackendChoices{
            {
             {"auto", TEXSOLVE_INTEGRATION_AUTO},
             {"gsl", TEXSOLVE_INTEGRATION_GSL},
             {"boost", TEXSOLVE_INTEGRATION_BOOST_MATH},
             }
        };

        constexpr std::array<EnumChoice, 3> kOptimizationBackendChoices{
            {
             {"auto", TEXSOLVE_OPTIMIZATION_AUTO},
             {"ceres", TEXSOLVE_OPTIMIZATION_CERES},
             {"nlopt", TEXSOLVE_OPTIMIZATION_NLOPT},
             }
        };

        constexpr std::array<EnumChoice, 3> kOptimizationKindChoices{
            {
             {"auto", TEXSOLVE_OPTIMIZATION_KIND_AUTO},
             {"general", TEXSOLVE_OPTIMIZATION_KIND_GENERAL},
             {"least_squares", TEXSOLVE_OPTIMIZATION_KIND_LEAST_SQUARES},
             }
        };

        constexpr std::int32_t kActionCreate = 0;
        constexpr std::int32_t kActionReset = 1;
        constexpr std::int32_t kActionDestroy = 2;
        constexpr std::int32_t kActionList = 3;
        constexpr std::int32_t kActionDescribe = 4;
        constexpr std::int32_t kActionUnset = -1;

        constexpr std::array<EnumChoice, 5> kContextActionChoices{
            {
             {"create", kActionCreate},
             {"reset", kActionReset},
             {"destroy", kActionDestroy},
             {"list", kActionList},
             {"describe", kActionDescribe},
             }
        };

        struct NumericRange {
                std::uint32_t minimum;
                std::uint32_t maximum;
        };

        constexpr NumericRange kPrecisionRange{kMinPrecision, kMaxPrecision};
        constexpr NumericRange kIterationRange{kMinIterations, kMaxIterations};
        constexpr NumericRange kDeadlineRange{kMinDeadlineMs, kMaxDeadlineMs};

        bool integer_value(const Json & value, std::int64_t & out) {
            if (!value.is_number())
                return false;
            const std::string & text = value.number_text();
            if (text.empty() || text.find_first_of(".eE") != std::string::npos)
                return false;
            const auto parsed =
                std::from_chars(text.data(), text.data() + text.size(), out);
            return parsed.ec == std::errc{} &&
                   parsed.ptr == text.data() + text.size();
        }

        bool valid_name(std::string_view name) {
            if (name.empty() || name.size() > kMaxIdentifierLength)
                return false;
            if (!(name.front() >= 'A' && name.front() <= 'Z') &&
                !(name.front() >= 'a' && name.front() <= 'z') &&
                name.front() != '_') {
                return false;
            }
            for (const char character : name) {
                const bool allowed = (character >= 'A' && character <= 'Z') ||
                                     (character >= 'a' && character <= 'z') ||
                                     (character >= '0' && character <= '9') ||
                                     character == '_';
                if (!allowed)
                    return false;
            }
            return true;
        }

        /**
         * Typed argument reader that records the first failure in an error
         * string.
         *
         * The referenced argument object and error string must outlive the
         * reader; methods never clear a previously recorded error.
         */
        class ArgumentReader {
            public:
                ArgumentReader(const Json & arguments, std::string & error)
                    : arguments_(arguments), error_(error) {
                }

                bool read_string(
                    std::string_view key,
                    bool required,
                    std::string & out
                );
                bool read_uint(
                    std::string_view key,
                    NumericRange range,
                    std::uint32_t & out
                );

                template <std::size_t N>
                bool read_enum(
                    std::string_view key,
                    const std::array<EnumChoice, N> & choices,
                    std::int32_t & out
                );

                bool read_bindings(std::vector<BindingStorage> & out);
                bool read_residuals(std::vector<std::string> & out);
                bool read_backend_options(
                    const ToolDefinition & tool,
                    RequestStorage & storage
                );

            private:
                bool read_binding_value(
                    const Json & value,
                    std::string_view key,
                    bool required,
                    std::string & out
                );
                bool read_binding_entry(
                    const Json & value,
                    const std::string & name,
                    BindingStorage & binding
                );
                bool read_binding_object(
                    const Json & value,
                    const std::string & name,
                    BindingStorage & binding
                );
                bool read_advanced_backend_options(
                    const ToolDefinition & tool,
                    RequestStorage & storage
                );
                bool read_optimization_options(RequestStorage & storage);

                const Json & arguments_;
                std::string & error_;
        };

        bool ArgumentReader::read_string(
            std::string_view key,
            bool required,
            std::string & out
        ) {
            const Json * value = arguments_.find(key);
            if (value == nullptr) {
                if (required)
                    error_ = "missing required argument: " + std::string(key);
                return !required;
            }
            if (!value->is_string()) {
                error_ = "argument '" + std::string(key) + "' must be a string";
                return false;
            }
            if (value->as_string().size() > kMaxExpressionBytes) {
                error_ = "argument '" + std::string(key) + "' exceeds " +
                         std::to_string(kMaxExpressionBytes) + " UTF-8 bytes";
                return false;
            }
            out = value->as_string();
            return true;
        }

        bool ArgumentReader::read_uint(
            std::string_view key,
            NumericRange range,
            std::uint32_t & out
        ) {
            const Json * value = arguments_.find(key);
            if (value == nullptr)
                return true;
            std::int64_t parsed = 0;
            if (!integer_value(*value, parsed)) {
                error_ =
                    "argument '" + std::string(key) + "' must be an integer";
                return false;
            }
            if (parsed < static_cast<std::int64_t>(range.minimum) ||
                parsed > static_cast<std::int64_t>(range.maximum)) {
                error_ = "argument '" + std::string(key) +
                         "' must be between " + std::to_string(range.minimum) +
                         " and " + std::to_string(range.maximum);
                return false;
            }
            out = static_cast<std::uint32_t>(parsed);
            return true;
        }

        template <std::size_t N>
        bool ArgumentReader::read_enum(
            std::string_view key,
            const std::array<EnumChoice, N> & choices,
            std::int32_t & out
        ) {
            const Json * value = arguments_.find(key);
            if (value == nullptr)
                return true;
            if (!value->is_string()) {
                error_ = "argument '" + std::string(key) + "' must be a string";
                return false;
            }
            for (const auto & choice : choices) {
                if (choice.name == value->as_string()) {
                    out = choice.value;
                    return true;
                }
            }
            error_ = "argument '" + std::string(key) +
                     "' has an unsupported value: " + value->as_string();
            return false;
        }

        bool ArgumentReader::read_binding_value(
            const Json & value,
            std::string_view key,
            bool required,
            std::string & out
        ) {
            if (!value.is_string()) {
                if (required)
                    error_ =
                        "binding '" + std::string(key) + "' must be a string";
                return !required;
            }
            if (value.as_string().empty()) {
                if (required)
                    error_ =
                        "binding '" + std::string(key) + "' must not be empty";
                return !required;
            }
            if (value.as_string().size() > kMaxBindingValueBytes) {
                error_ = "binding '" + std::string(key) + "' exceeds " +
                         std::to_string(kMaxBindingValueBytes) + " UTF-8 bytes";
                return false;
            }
            out = value.as_string();
            return true;
        }

        bool ArgumentReader::read_binding_entry(
            const Json & value,
            const std::string & name,
            BindingStorage & binding
        ) {
            if (value.is_string())
                return read_binding_value(value, name, true, binding.value);
            if (value.is_object())
                return read_binding_object(value, name, binding);
            error_ = "binding '" + name + "' must be a string or an object";
            return false;
        }

        bool ArgumentReader::read_binding_object(
            const Json & value,
            const std::string & name,
            BindingStorage & binding
        ) {
            const Json * item_value = value.find("value");
            if (item_value == nullptr) {
                error_ = "binding '" + name + "' must provide a value";
                return false;
            }
            if (!read_binding_value(*item_value, name, true, binding.value))
                return false;
            if (const Json * lower = value.find("lower"); lower != nullptr) {
                if (!read_binding_value(*lower, name, false, binding.lower))
                    return false;
            }
            if (const Json * upper = value.find("upper"); upper != nullptr) {
                if (!read_binding_value(*upper, name, false, binding.upper))
                    return false;
            }
            return true;
        }

        bool ArgumentReader::read_bindings(std::vector<BindingStorage> & out) {
            const Json * value = arguments_.find("bindings");
            if (value == nullptr)
                return true;
            if (!value->is_object()) {
                error_ = "argument 'bindings' must be an object";
                return false;
            }
            if (value->members().size() > kMaxBindings) {
                error_ = "at most " + std::to_string(kMaxBindings) +
                         " bindings are supported";
                return false;
            }
            for (const auto & member : value->members()) {
                if (!valid_name(member.first)) {
                    error_ = "invalid binding name: " + member.first;
                    return false;
                }
                BindingStorage binding;
                binding.name = member.first;
                if (!read_binding_entry(member.second, member.first, binding))
                    return false;
                out.push_back(std::move(binding));
            }
            return true;
        }

        bool ArgumentReader::read_residuals(std::vector<std::string> & out) {
            const Json * value = arguments_.find("residuals");
            if (value == nullptr)
                return true;
            if (!value->is_array()) {
                error_ = "argument 'residuals' must be an array of strings";
                return false;
            }
            if (value->items().empty() ||
                value->items().size() > kMaxResiduals) {
                error_ = "argument 'residuals' must contain between 1 and " +
                         std::to_string(kMaxResiduals) + " entries";
                return false;
            }
            for (const auto & item : value->items()) {
                if (!item.is_string() || item.as_string().empty() ||
                    item.as_string().size() > kMaxBindingValueBytes) {
                    error_ =
                        "each residual must be a non-empty string of at most " +
                        std::to_string(kMaxBindingValueBytes) + " UTF-8 bytes";
                    return false;
                }
                out.push_back(item.as_string());
            }
            return true;
        }

        bool check_unknown_arguments(
            const Json & arguments,
            const Json & schema,
            std::string & error
        ) {
            const Json * properties = schema.find("properties");
            if (properties == nullptr || !properties->is_object())
                return true;
            for (const auto & member : arguments.members()) {
                if (member.first == "_meta")
                    continue;
                if (properties->find(member.first) == nullptr) {
                    error = "unknown argument: " + member.first;
                    return false;
                }
            }
            return true;
        }

        // ---------------------------------------------------------------------------
        // Result conversion
        // ---------------------------------------------------------------------------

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

        NodeJsonContext make_root_node_context(NodeBudget & budget) {
            return NodeJsonContext{budget, 0, true, nullptr};
        }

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

        Json node_to_json(
            const texsolve_result * result,
            NodeJsonContext context
        );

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

        Json node_to_json(
            const texsolve_result * result,
            NodeJsonContext context
        ) {
            Json node = Json::object();
            if (result == nullptr) {
                node.set("kind", "none");
                return node;
            }
            append_node_scalar_fields(node, result);
            if (context.budget.remaining == 0 ||
                context.depth >= kMaxResultDepth) {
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

        void append_limited(
            std::string & out,
            std::string_view text,
            bool & truncated
        ) {
            if (truncated)
                return;
            if (out.size() + text.size() > kMaxTextBytes) {
                out.append("\n[result truncated]\n");
                truncated = true;
                return;
            }
            out.append(text);
        }

        std::string indent_of(std::size_t indent) {
            return std::string(indent * kIndentSpaces, ' ');
        }

        void render_result(
            const texsolve_result * result,
            std::size_t indent,
            std::string & out,
            bool & truncated
        );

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
            for_each_diagnostic(
                result,
                [&text](const texsolve_diagnostic & diagnostic) {
                    text += "[";
                    text += std::to_string(diagnostic.begin_byte);
                    text += ',';
                    text += std::to_string(diagnostic.end_byte);
                    text += ") ";
                    text += string_of(diagnostic.message);
                    text += " (";
                    text += severity_name(diagnostic.severity);
                    text += ", ";
                    text += diagnostic_code_name(diagnostic.code);
                    text += ")\n";
                }
            );
            return text;
        }

        ToolResult tool_error(
            std::string message,
            const texsolve_result * result = nullptr
        ) {
            ToolResult outcome;
            outcome.ok = false;
            outcome.text = "TexSolve error: " + std::move(message);
            if (result != nullptr) {
                const std::string details = diagnostics_text(result);
                if (!details.empty()) {
                    outcome.text += "\n";
                    outcome.text += details;
                }
            }
            return outcome;
        }

        // ---------------------------------------------------------------------------
        // Calculation tool
        // ---------------------------------------------------------------------------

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
            if (tool.exposes_integration_backend &&
                !read_enum(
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

        bool ArgumentReader::read_optimization_options(
            RequestStorage & storage
        ) {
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
            if (tool.exposes_bindings &&
                !reader.read_bindings(storage.bindings))
                return false;
            if (!tool.exposes_optimization)
                return true;
            if (!reader.read_bindings(storage.bindings))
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
            const std::string backend =
                string_of(texsolve_result_backend(result));
            if (text.empty())
                text = "(empty result)";
            text += "\nkind: ";
            text += result_kind_name(texsolve_result_kind(result));
            text += "\n";
            if (!backend.empty()) {
                text += "backend: ";
                text += backend;
                text += "\n";
            }
            const std::string warnings = diagnostics_text(result);
            if (!warnings.empty()) {
                text += "diagnostics:\n";
                text += warnings;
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

            texsolve_result * result = nullptr;
            const texsolve_status status =
                texsolve_execute(context, &request, &result);
            if (status != TEXSOLVE_STATUS_OK) {
                ToolResult outcome = tool_error(
                    std::string("computation failed with status ") +
                        std::string(status_name(status)),
                    result
                );
                texsolve_result_destroy(result);
                return outcome;
            }
            if (result == nullptr) {
                texsolve_result_destroy(result);
                return tool_error("the engine returned no result");
            }
            ToolResult outcome = build_calculation_outcome(result);
            texsolve_result_destroy(result);
            return outcome;
        }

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
            ScopedContext temporary;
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
                if (!temporary.error().empty())
                    return tool_error(temporary.error());
                context = temporary.get();
            }
            if (context == nullptr)
                return tool_error("failed to obtain a TexSolve context");

            return execute_prepared_request(context, storage);
        }

        // ---------------------------------------------------------------------------
        // Context tool
        // ---------------------------------------------------------------------------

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
            return reader.read_string("context_id", is_required, context_id);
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
            texsolve_result * snapshot = nullptr;
            const texsolve_status status =
                texsolve_context_snapshot(lookup.context, &snapshot);
            if (status != TEXSOLVE_STATUS_OK || snapshot == nullptr) {
                texsolve_result_destroy(snapshot);
                return tool_error(
                    std::string("failed to snapshot context with status ") +
                    std::string(status_name(status))
                );
            }
            NodeBudget budget;
            Json node = node_to_json(snapshot, make_root_node_context(budget));
            std::string text;
            bool truncated = false;
            render_result(snapshot, 0, text, truncated);
            const std::string details = diagnostics_text(snapshot);
            texsolve_result_destroy(snapshot);
            if (text.empty())
                text = "(empty snapshot)";
            if (!details.empty())
                text += details;
            ToolResult outcome = make_context_result(
                "describe",
                "Context " + context_id + " snapshot:\n" + text
            );
            outcome.structured.set("contextId", context_id);
            outcome.structured.set("result", std::move(node));
            return outcome;
        }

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

    } // namespace

    const std::vector<ToolDefinition> & tool_definitions() {
        return catalog();
    }

    const ToolDefinition * find_tool(std::string_view name) {
        for (const auto & tool : catalog()) {
            if (tool.name == name)
                return &tool;
        }
        return nullptr;
    }

    ToolResult call_tool(
        const ToolDefinition & tool,
        const Json & arguments,
        ContextStore & contexts
    ) {
        try {
            if (tool.category == ToolCategory::Context)
                return execute_context_tool(arguments, contexts);
            return execute_calculation(tool, arguments, contexts);
        } catch (const std::exception & exception) {
            return tool_error(
                std::string("internal error: ") + exception.what()
            );
        } catch (...) {
            return tool_error("internal error while running the tool");
        }
    }

} // namespace texsolve::mcp
