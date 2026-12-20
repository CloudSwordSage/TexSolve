#include "mcp/tools.hpp"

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

std::string_view result_kind_name(std::int32_t kind) {
    switch (kind) {
    case TEXSOLVE_RESULT_NONE:
        return "none";
    case TEXSOLVE_RESULT_INTEGER:
        return "integer";
    case TEXSOLVE_RESULT_RATIONAL:
        return "rational";
    case TEXSOLVE_RESULT_REAL:
        return "real";
    case TEXSOLVE_RESULT_COMPLEX:
        return "complex";
    case TEXSOLVE_RESULT_SYMBOLIC:
        return "symbolic";
    case TEXSOLVE_RESULT_BOOLEAN:
        return "boolean";
    case TEXSOLVE_RESULT_LIST:
        return "list";
    case TEXSOLVE_RESULT_MAPPING:
        return "mapping";
    case TEXSOLVE_RESULT_MATRIX:
        return "matrix";
    case TEXSOLVE_RESULT_ROOT_SET:
        return "root_set";
    case TEXSOLVE_RESULT_ROOT:
        return "root";
    case TEXSOLVE_RESULT_OPTIMUM:
        return "optimum";
    case TEXSOLVE_RESULT_TRAJECTORY:
        return "trajectory";
    case TEXSOLVE_RESULT_SAMPLE:
        return "sample";
    case TEXSOLVE_RESULT_METADATA:
        return "metadata";
    default:
        return "unknown";
    }
}

std::string_view status_name(texsolve_status status) {
    switch (status) {
    case TEXSOLVE_STATUS_OK:
        return "OK";
    case TEXSOLVE_STATUS_INVALID_ARGUMENT:
        return "INVALID_ARGUMENT";
    case TEXSOLVE_STATUS_ABI_MISMATCH:
        return "ABI_MISMATCH";
    case TEXSOLVE_STATUS_INVALID_UTF8:
        return "INVALID_UTF8";
    case TEXSOLVE_STATUS_PARSE_ERROR:
        return "PARSE_ERROR";
    case TEXSOLVE_STATUS_SEMANTIC_ERROR:
        return "SEMANTIC_ERROR";
    case TEXSOLVE_STATUS_OPERATION_MISMATCH:
        return "OPERATION_MISMATCH";
    case TEXSOLVE_STATUS_UNSUPPORTED:
        return "UNSUPPORTED";
    case TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION:
        return "NO_ANALYTIC_SOLUTION";
    case TEXSOLVE_STATUS_BACKEND_UNAVAILABLE:
        return "BACKEND_UNAVAILABLE";
    case TEXSOLVE_STATUS_BACKEND_UNSUPPORTED:
        return "BACKEND_UNSUPPORTED";
    case TEXSOLVE_STATUS_NOT_CONVERGED:
        return "NOT_CONVERGED";
    case TEXSOLVE_STATUS_RESOURCE_LIMIT:
        return "RESOURCE_LIMIT";
    case TEXSOLVE_STATUS_DEADLINE_EXCEEDED:
        return "DEADLINE_EXCEEDED";
    case TEXSOLVE_STATUS_INTERNAL_ERROR:
        return "INTERNAL_ERROR";
    default:
        return "UNKNOWN_STATUS";
    }
}

std::string_view severity_name(std::int32_t severity) {
    switch (severity) {
    case TEXSOLVE_SEVERITY_INFO:
        return "info";
    case TEXSOLVE_SEVERITY_WARNING:
        return "warning";
    case TEXSOLVE_SEVERITY_ERROR:
        return "error";
    default:
        return "info";
    }
}

std::string_view diagnostic_code_name(std::int32_t code) {
    switch (code) {
    case TEXSOLVE_DIAGNOSTIC_NONE:
        return "none";
    case TEXSOLVE_DIAGNOSTIC_INVALID_UTF8:
        return "invalid_utf8";
    case TEXSOLVE_DIAGNOSTIC_UNKNOWN_COMMAND:
        return "unknown_command";
    case TEXSOLVE_DIAGNOSTIC_UNEXPECTED_TOKEN:
        return "unexpected_token";
    case TEXSOLVE_DIAGNOSTIC_TRAILING_INPUT:
        return "trailing_input";
    case TEXSOLVE_DIAGNOSTIC_INVALID_SPAN:
        return "invalid_span";
    case TEXSOLVE_DIAGNOSTIC_UNKNOWN_NAME:
        return "unknown_name";
    case TEXSOLVE_DIAGNOSTIC_DUPLICATE_NAME:
        return "duplicate_name";
    case TEXSOLVE_DIAGNOSTIC_ARITY_MISMATCH:
        return "arity_mismatch";
    case TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR:
        return "domain_error";
    case TEXSOLVE_DIAGNOSTIC_DIMENSION_MISMATCH:
        return "dimension_mismatch";
    case TEXSOLVE_DIAGNOSTIC_SINGULAR_MATRIX:
        return "singular_matrix";
    case TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM:
        return "incomplete_problem";
    case TEXSOLVE_DIAGNOSTIC_OPERATION_CONFLICT:
        return "operation_conflict";
    case TEXSOLVE_DIAGNOSTIC_INPUT_LIMIT:
        return "input_limit";
    case TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT:
        return "nesting_limit";
    case TEXSOLVE_DIAGNOSTIC_AST_NODE_LIMIT:
        return "ast_node_limit";
    case TEXSOLVE_DIAGNOSTIC_ITERATION_LIMIT:
        return "iteration_limit";
    case TEXSOLVE_DIAGNOSTIC_PRECISION_LIMIT:
        return "precision_limit";
    case TEXSOLVE_DIAGNOSTIC_DEADLINE:
        return "deadline";
    case TEXSOLVE_DIAGNOSTIC_BACKEND_MISSING:
        return "backend_missing";
    case TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY:
        return "backend_capability";
    case TEXSOLVE_DIAGNOSTIC_NOT_CONVERGED:
        return "not_converged";
    case TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE:
        return "numerical_failure";
    case TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION:
        return "internal_exception";
    default:
        return "unknown_code";
    }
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

Json integer_schema(std::string description, std::int64_t minimum, std::int64_t maximum) {
    Json schema = Json::object();
    schema.set("type", "integer");
    schema.set("description", std::move(description));
    schema.set("minimum", minimum);
    schema.set("maximum", maximum);
    return schema;
}

Json enum_schema(std::string description, std::initializer_list<const char*> values) {
    Json schema = Json::object();
    schema.set("type", "string");
    schema.set("description", std::move(description));
    Json items = Json::array();
    for (const char* value : values)
        items.push(std::string(value));
    schema.set("enum", std::move(items));
    return schema;
}

Json string_array(std::initializer_list<const char*> values) {
    Json result = Json::array();
    for (const char* value : values)
        result.push(std::string(value));
    return result;
}

Json expression_schema(const char* description) {
    Json schema = string_schema(description);
    schema.set("minLength", 1);
    schema.set("maxLength", static_cast<std::int64_t>(kMaxExpressionBytes));
    return schema;
}

Json context_id_schema() {
    Json schema = string_schema(
        "Identifier of a persistent context. When creating a context, pass a "
        "custom id such as 'fx' (1-64 characters from [A-Za-z0-9_-]); omit it to "
        "let the server generate ctx-N. For other actions, use an existing id. "
        "Omit it on calculation tools to run statelessly."
    );
    schema.set("pattern", "^[A-Za-z0-9_-]{1,64}$");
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
    return integer_schema("Maximum solver iterations (1-1000000).", kMinIterations, kMaxIterations);
}

Json symbolic_backend_schema() {
    return enum_schema(
        "Symbolic backend. 'auto' lets the engine choose.", {"auto", "symengine", "ginac"}
    );
}

Json integration_backend_schema() {
    return enum_schema(
        "Numerical integration backend. 'auto' lets the engine choose.", {"auto", "gsl", "boost"}
    );
}

Json linear_backend_schema() {
    return enum_schema(
        "Linear algebra backend. 'auto' lets the engine choose.", {"auto", "eigen", "armadillo"}
    );
}

Json optimization_backend_schema() {
    return enum_schema(
        "Optimization backend. 'auto' lets the engine choose.", {"auto", "ceres", "nlopt"}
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

Json bindings_schema() {
    Json value_object = Json::object();
    value_object.set("type", "object");
    Json value_properties = Json::object();
    value_properties.set("value", string_schema("Initial value or substitution value as LaTeX."));
    value_properties.set("lower", string_schema("Lower bound as LaTeX (optimization only)."));
    value_properties.set("upper", string_schema("Upper bound as LaTeX (optimization only)."));
    value_object.set("properties", std::move(value_properties));
    value_object.set("required", string_array({"value"}));
    value_object.set("additionalProperties", false);

    Json alternatives = Json::array();
    Json string_alternative = Json::object();
    string_alternative.set("type", "string");
    alternatives.push(std::move(string_alternative));
    alternatives.push(std::move(value_object));

    Json additional = Json::object();
    additional.set("oneOf", std::move(alternatives));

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
    schema.set("propertyNames", [] {
        Json names = Json::object();
        names.set("pattern", "^[A-Za-z_][A-Za-z0-9_]{0,63}$");
        return names;
    }());
    schema.set("additionalProperties", std::move(additional));
    return schema;
}

Json residuals_schema() {
    Json items = string_schema(
        "One residual expression as LaTeX; the objective is the sum of "
        "squares."
    );
    items.set("minLength", 1);
    items.set("maxLength", static_cast<std::int64_t>(kMaxBindingValueBytes));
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

void add_common_properties(Json& properties) {
    properties.set("precision", precision_schema());
    properties.set("deadline_ms", deadline_schema());
    properties.set("max_iterations", iterations_schema());
    properties.set("symbolic_backend", symbolic_backend_schema());
    properties.set("context_id", context_id_schema());
}

Json calculation_input_schema(
    const char* expression_description,
    const char* required_expression = "expression",
    bool require_context = false
) {
    Json properties = Json::object();
    properties.set("expression", expression_schema(expression_description));
    add_common_properties(properties);
    Json required = string_array({required_expression});
    if (require_context)
        required.push(std::string("context_id"));
    Json schema = Json::object();
    schema.set("$schema", "https://json-schema.org/draft/2020-12/schema");
    schema.set("type", "object");
    schema.set("properties", std::move(properties));
    schema.set("required", std::move(required));
    schema.set("additionalProperties", false);
    return schema;
}

Json node_properties() {
    Json properties = Json::object();
    Json kinds = Json::array();
    for (const auto kind :
         {"none",
          "integer",
          "rational",
          "real",
          "complex",
          "symbolic",
          "boolean",
          "list",
          "mapping",
          "matrix",
          "root_set",
          "root",
          "optimum",
          "trajectory",
          "sample",
          "metadata"}) {
        kinds.push(std::string(kind));
    }
    Json kind_schema = Json::object();
    kind_schema.set("type", "string");
    kind_schema.set("description", "Stable TexSolve result kind.");
    kind_schema.set("enum", std::move(kinds));
    properties.set("kind", std::move(kind_schema));
    properties.set(
        "name",
        string_schema(
            "Optional name assigned by the engine (for example a "
            "variable, "
            "root field, or metadata key)."
        )
    );
    properties.set("exactLatex", string_schema("Exact LaTeX result when the engine produced one."));
    properties.set(
        "approximation", string_schema("Decimal approximation when the engine produced one.")
    );
    properties.set("backend", string_schema("Backend that produced this value, when known."));

    Json child = Json::object();
    child.set("$ref", "#/$defs/node");
    Json children = Json::object();
    children.set("type", "array");
    children.set("description", "Direct mathematical children in engine order.");
    children.set("items", std::move(child));
    children.set("maxItems", static_cast<std::int64_t>(kMaxResultNodes));
    properties.set("children", std::move(children));

    Json metadata = Json::object();
    metadata.set("$ref", "#/$defs/node");
    properties.set("metadata", std::move(metadata));

    Json truncated = Json::object();
    truncated.set("type", "boolean");
    truncated.set("description", "Present and true when the server capped this result subtree.");
    properties.set("truncated", std::move(truncated));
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

Json diagnostic_schema() {
    Json properties = Json::object();
    properties.set("severity", enum_schema("Diagnostic severity.", {"info", "warning", "error"}));
    properties.set("code", string_schema("Stable diagnostic code name."));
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
    properties.set("message", string_schema("Human-readable diagnostic message."));
    Json schema = Json::object();
    schema.set("type", "object");
    schema.set("properties", std::move(properties));
    schema.set("required", string_array({"severity", "code", "beginByte", "endByte", "message"}));
    schema.set("additionalProperties", false);
    return schema;
}

Json calculation_output_schema() {
    Json properties = node_properties();
    Json status = Json::object();
    status.set("type", "string");
    status.set("description", "Tool execution status. Successful results use 'ok'.");
    status.set("enum", string_array({"ok"}));
    properties.set("status", std::move(status));
    Json diagnostics = Json::object();
    diagnostics.set("type", "array");
    diagnostics.set("description", "Non-fatal diagnostics emitted while computing the result.");
    Json item = Json::object();
    item.set("$ref", "#/$defs/diagnostic");
    diagnostics.set("items", std::move(item));
    properties.set("diagnostics", std::move(diagnostics));

    Json definitions = Json::object();
    definitions.set("node", node_schema());
    definitions.set("diagnostic", diagnostic_schema());

    Json schema = Json::object();
    schema.set("$schema", "https://json-schema.org/draft/2020-12/schema");
    schema.set("type", "object");
    schema.set("properties", std::move(properties));
    schema.set("required", string_array({"status", "kind"}));
    schema.set("additionalProperties", false);
    schema.set("$defs", std::move(definitions));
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
    Json schema = Json::object();
    schema.set("$schema", "https://json-schema.org/draft/2020-12/schema");
    schema.set("type", "object");
    schema.set("properties", std::move(properties));
    schema.set("required", string_array({"action"}));
    schema.set("additionalProperties", false);
    return schema;
}

Json context_output_schema() {
    Json properties = Json::object();
    properties.set(
        "action",
        enum_schema(
            "Context operation that was performed.",
            {"create", "reset", "destroy", "list", "describe"}
        )
    );
    properties.set("contextId", string_schema("Context id created or addressed by the operation."));
    Json contexts = Json::object();
    contexts.set("type", "array");
    contexts.set("description", "Live context ids in creation order.");
    Json context_item = Json::object();
    context_item.set("type", "string");
    contexts.set("items", std::move(context_item));
    properties.set("contexts", std::move(contexts));
    Json result = Json::object();
    result.set("$ref", "#/$defs/node");
    properties.set("result", std::move(result));
    Json diagnostics = Json::object();
    diagnostics.set("type", "array");
    Json diagnostic_item = Json::object();
    diagnostic_item.set("$ref", "#/$defs/diagnostic");
    diagnostics.set("items", std::move(diagnostic_item));
    properties.set("diagnostics", std::move(diagnostics));

    Json definitions = Json::object();
    definitions.set("node", node_schema());
    definitions.set("diagnostic", diagnostic_schema());

    Json schema = Json::object();
    schema.set("$schema", "https://json-schema.org/draft/2020-12/schema");
    schema.set("type", "object");
    schema.set("properties", std::move(properties));
    schema.set("required", string_array({"action"}));
    schema.set("additionalProperties", false);
    schema.set("$defs", std::move(definitions));
    return schema;
}

// ---------------------------------------------------------------------------
// Tool catalog
// ---------------------------------------------------------------------------

ToolDefinition make_tool(
    std::string name,
    std::string title,
    std::string description,
    std::int32_t operation,
    Json input_schema,
    Json output_schema = calculation_output_schema()
) {
    ToolDefinition tool;
    tool.name = std::move(name);
    tool.title = std::move(title);
    tool.description = std::move(description);
    tool.input_schema = std::move(input_schema);
    tool.output_schema = std::move(output_schema);
    tool.category = ToolCategory::Calculation;
    tool.operation = operation;
    return tool;
}

std::vector<ToolDefinition> make_definitions() {
    std::vector<ToolDefinition> tools;

    tools.push_back(make_tool(
        "texsolve_evaluate",
        "Evaluate a LaTeX expression",
        "Evaluate a LaTeX mathematical expression. Returns the exact "
        "LaTeX value and, when available, "
        "a decimal approximation. Use this for arithmetic, functions, "
        "constants, and numeric values.",
        TEXSOLVE_OPERATION_EVALUATE,
        calculation_input_schema(
            "LaTeX expression to evaluate, for example "
            "'\\frac{1}{3}+\\frac{1}{6}' or "
            "'\\sqrt{2}'. Do not include $ or \\( \\) delimiters."
        )
    ));

    tools.push_back(make_tool(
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
    ));

    tools.push_back(make_tool(
        "texsolve_expand",
        "Expand a LaTeX expression",
        "Expand products and powers of sums in a LaTeX expression, for "
        "example '(x+1)^3'.",
        TEXSOLVE_OPERATION_EXPAND,
        calculation_input_schema("LaTeX expression to expand, for example '(x+1)^3'.")
    ));

    tools.push_back(make_tool(
        "texsolve_factor",
        "Factor a LaTeX expression",
        "Factor a polynomial or integer expression in LaTeX, for "
        "example 'x^2-1'.",
        TEXSOLVE_OPERATION_FACTOR,
        calculation_input_schema("LaTeX expression to factor, for example 'x^2-1'.")
    ));

    tools.push_back(make_tool(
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
    ));

    tools.push_back(make_tool(
        "texsolve_differentiate",
        "Differentiate a LaTeX expression",
        "Compute an ordinary or partial derivative. Use LaTeX "
        "derivative notation, for example "
        "'\\frac{d}{dx}{x^2}' or '\\frac{\\partial}{\\partial x}{xy}'.",
        TEXSOLVE_OPERATION_DIFFERENTIATE,
        calculation_input_schema(
            "Derivative expression in LaTeX, for example "
            "'\\frac{d}{dx}{x^2}'."
        )
    ));

    tools.push_back(make_tool(
        "texsolve_integrate",
        "Integrate a LaTeX expression",
        "Compute an indefinite, definite, or double integral. Include "
        "the differential, for example "
        "'\\int x^2\\,dx' or '\\int_{0}^{1}x^2\\,dx'. Definite "
        "integrals may use a numerical backend.",
        TEXSOLVE_OPERATION_INTEGRATE,
        calculation_input_schema(
            "Integral in LaTeX, including the differential, for "
            "example "
            "'\\int_{0}^{1}x^2\\,dx'."
        )
    ));

    tools.push_back(make_tool(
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
    ));

    tools.push_back(make_tool(
        "texsolve_sum",
        "Evaluate a finite sum",
        "Evaluate a finite sum. Bounds must be finite and use the form "
        "'\\sum_{k=1}^{10}k'.",
        TEXSOLVE_OPERATION_SUM,
        calculation_input_schema(
            "Finite sum in LaTeX with finite integer bounds, for "
            "example "
            "'\\sum_{k=1}^{10}k'."
        )
    ));

    tools.push_back(make_tool(
        "texsolve_product",
        "Evaluate a finite product",
        "Evaluate a finite product. Bounds must be finite and use the "
        "form '\\prod_{k=1}^{5}k'.",
        TEXSOLVE_OPERATION_PRODUCT,
        calculation_input_schema(
            "Finite product in LaTeX with finite integer bounds, for "
            "example "
            "'\\prod_{k=1}^{5}k'."
        )
    ));

    tools.push_back(make_tool(
        "texsolve_linear_algebra",
        "Matrix and linear algebra operations",
        "Evaluate matrices, determinants, rank, inverse, eigenvalues, "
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
            "'\\det\\begin{pmatrix}1&2\\\\3&4\\end{pmatrix}'. Linear "
            "equation "
            "systems are solved with texsolve_solve."
        )
    ));

    tools.push_back(make_tool(
        "texsolve_optimize",
        "Solve a continuous optimization problem",
        "Minimize or maximize a continuous objective. Declare "
        "variables in the min/max subscript, "
        "provide an initial value for every variable through bindings, "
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
    ));

    tools.push_back(make_tool(
        "texsolve_ode",
        "Solve an ODE initial value problem",
        "Solve an ordinary differential equation initial value "
        "problem. Provide the equation, every "
        "required initial condition, and the integration interval, for "
        "example "
        "'\\frac{dy}{dt}=y,\\;y(0)=1,\\;t\\in[0,1]'.",
        TEXSOLVE_OPERATION_ODE_IVP,
        calculation_input_schema(
            "ODE initial value problem in LaTeX, for example "
            "'\\frac{dy}{dt}=y,\\;y(0)=1,\\;t\\in[0,1]'."
        )
    ));

    tools.push_back(make_tool(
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
    ));

    ToolDefinition context_tool;
    context_tool.name = "texsolve_context";
    context_tool.title = "Manage persistent TexSolve contexts";
    context_tool.description = "Create, describe, reset, or destroy persistent calculation "
                               "contexts, or list live context ids. "
                               "Each context has isolated variables, functions, precision "
                               "defaults, and backend preferences. "
                               "Context state is never shared implicitly with stateless tool "
                               "calls.";
    context_tool.input_schema = context_input_schema();
    context_tool.output_schema = context_output_schema();
    context_tool.category = ToolCategory::Context;
    tools.push_back(std::move(context_tool));

    // Additional per-tool parameters are declared after construction so
    // the shared schema builder stays small; each schema remains a
    // plain JSON Schema object.
    for (auto& tool : tools) {
        Json* properties = tool.input_schema.find("properties");
        if (properties == nullptr)
            continue;
        if (tool.name == "texsolve_integrate") {
            tool.exposes_integration_backend = true;
            properties->set("integration_backend", integration_backend_schema());
        } else if (tool.name == "texsolve_linear_algebra") {
            tool.exposes_linear_algebra_backend = true;
            properties->set("linear_algebra_backend", linear_backend_schema());
        } else if (tool.name == "texsolve_solve") {
            tool.exposes_bindings = true;
            properties->set("bindings", bindings_schema());
        } else if (tool.name == "texsolve_optimize") {
            tool.exposes_optimization = true;
            properties->set("optimization_backend", optimization_backend_schema());
            properties->set("optimization_kind", optimization_kind_schema());
            properties->set("bindings", bindings_schema());
            properties->set("residuals", residuals_schema());
            tool.input_schema.set("required", string_array({"expression", "bindings"}));
        }
    }

    return tools;
}

// The catalog is immutable after first use and shared by tools/list and
// tools/call.
const std::vector<ToolDefinition>& catalog() {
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
    std::int32_t linear_algebra_backend = TEXSOLVE_LINEAR_ALGEBRA_AUTO;
    std::int32_t integration_backend = TEXSOLVE_INTEGRATION_AUTO;
    std::int32_t optimization_backend = TEXSOLVE_OPTIMIZATION_AUTO;
    std::int32_t optimization_kind = TEXSOLVE_OPTIMIZATION_KIND_AUTO;
    std::vector<BindingStorage> bindings;
    std::vector<std::string> residuals;
};

bool integer_value(const Json& value, std::int64_t& out) {
    if (!value.is_number())
        return false;
    const std::string& text = value.number_text();
    if (text.empty() || text.find_first_of(".eE") != std::string::npos)
        return false;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), out);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}

bool read_string(
    const Json& arguments, std::string_view key, bool required, std::string& out, std::string& error
) {
    const Json* value = arguments.find(key);
    if (value == nullptr) {
        if (required)
            error = "missing required argument: " + std::string(key);
        return !required;
    }
    if (!value->is_string()) {
        error = "argument '" + std::string(key) + "' must be a string";
        return false;
    }
    if (value->as_string().size() > kMaxExpressionBytes) {
        error = "argument '" + std::string(key) + "' exceeds " +
                std::to_string(kMaxExpressionBytes) + " UTF-8 bytes";
        return false;
    }
    out = value->as_string();
    return true;
}

bool read_uint(
    const Json& arguments,
    std::string_view key,
    std::uint32_t minimum,
    std::uint32_t maximum,
    std::uint32_t& out,
    std::string& error
) {
    const Json* value = arguments.find(key);
    if (value == nullptr)
        return true;
    std::int64_t parsed = 0;
    if (!integer_value(*value, parsed)) {
        error = "argument '" + std::string(key) + "' must be an integer";
        return false;
    }
    if (parsed < static_cast<std::int64_t>(minimum) ||
        parsed > static_cast<std::int64_t>(maximum)) {
        error = "argument '" + std::string(key) + "' must be between " + std::to_string(minimum) +
                " and " + std::to_string(maximum);
        return false;
    }
    out = static_cast<std::uint32_t>(parsed);
    return true;
}

struct EnumChoice {
    std::string_view name;
    std::int32_t value;
};

bool read_enum(
    const Json& arguments,
    std::string_view key,
    std::initializer_list<EnumChoice> choices,
    std::int32_t& out,
    std::string& error
) {
    const Json* value = arguments.find(key);
    if (value == nullptr)
        return true;
    if (!value->is_string()) {
        error = "argument '" + std::string(key) + "' must be a string";
        return false;
    }
    for (const auto& choice : choices) {
        if (choice.name == value->as_string()) {
            out = choice.value;
            return true;
        }
    }
    error = "argument '" + std::string(key) + "' has an unsupported value: " + value->as_string();
    return false;
}

bool valid_name(std::string_view name) {
    if (name.empty() || name.size() > 64)
        return false;
    if (!(name.front() >= 'A' && name.front() <= 'Z') &&
        !(name.front() >= 'a' && name.front() <= 'z') && name.front() != '_') {
        return false;
    }
    for (const char character : name) {
        const bool allowed = (character >= 'A' && character <= 'Z') ||
                             (character >= 'a' && character <= 'z') ||
                             (character >= '0' && character <= '9') || character == '_';
        if (!allowed)
            return false;
    }
    return true;
}

bool read_binding_value(
    const Json& value, std::string_view key, bool required, std::string& out, std::string& error
) {
    if (!value.is_string()) {
        if (required)
            error = "binding '" + std::string(key) + "' must be a string";
        return !required;
    }
    if (value.as_string().empty()) {
        if (required)
            error = "binding '" + std::string(key) + "' must not be empty";
        return !required;
    }
    if (value.as_string().size() > kMaxBindingValueBytes) {
        error = "binding '" + std::string(key) + "' exceeds " +
                std::to_string(kMaxBindingValueBytes) + " UTF-8 bytes";
        return false;
    }
    out = value.as_string();
    return true;
}

bool read_bindings(const Json& arguments, std::vector<BindingStorage>& out, std::string& error) {
    const Json* value = arguments.find("bindings");
    if (value == nullptr)
        return true;
    if (!value->is_object()) {
        error = "argument 'bindings' must be an object";
        return false;
    }
    if (value->members().size() > kMaxBindings) {
        error = "at most " + std::to_string(kMaxBindings) + " bindings are supported";
        return false;
    }
    for (const auto& member : value->members()) {
        if (!valid_name(member.first)) {
            error = "invalid binding name: " + member.first;
            return false;
        }
        BindingStorage binding;
        binding.name = member.first;
        if (member.second.is_string()) {
            if (!read_binding_value(member.second, member.first, true, binding.value, error))
                return false;
        } else if (member.second.is_object()) {
            const Json* item_value = member.second.find("value");
            if (item_value == nullptr) {
                error = "binding '" + member.first + "' must provide a value";
                return false;
            }
            if (!read_binding_value(*item_value, member.first, true, binding.value, error))
                return false;
            if (const Json* lower = member.second.find("lower"); lower != nullptr) {
                if (!read_binding_value(*lower, member.first, false, binding.lower, error))
                    return false;
            }
            if (const Json* upper = member.second.find("upper"); upper != nullptr) {
                if (!read_binding_value(*upper, member.first, false, binding.upper, error))
                    return false;
            }
        } else {
            error = "binding '" + member.first + "' must be a string or an object";
            return false;
        }
        out.push_back(std::move(binding));
    }
    return true;
}

bool read_residuals(const Json& arguments, std::vector<std::string>& out, std::string& error) {
    const Json* value = arguments.find("residuals");
    if (value == nullptr)
        return true;
    if (!value->is_array()) {
        error = "argument 'residuals' must be an array of strings";
        return false;
    }
    if (value->items().empty() || value->items().size() > kMaxResiduals) {
        error = "argument 'residuals' must contain between 1 and " + std::to_string(kMaxResiduals) +
                " entries";
        return false;
    }
    for (const auto& item : value->items()) {
        if (!item.is_string() || item.as_string().empty() ||
            item.as_string().size() > kMaxBindingValueBytes) {
            error = "each residual must be a non-empty string of at most " +
                    std::to_string(kMaxBindingValueBytes) + " UTF-8 bytes";
            return false;
        }
        out.push_back(item.as_string());
    }
    return true;
}

bool check_unknown_arguments(const Json& arguments, const Json& schema, std::string& error) {
    const Json* properties = schema.find("properties");
    if (properties == nullptr || !properties->is_object())
        return true;
    for (const auto& member : arguments.members()) {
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

Json node_to_json(
    const texsolve_result* result,
    NodeBudget& budget,
    std::size_t depth,
    bool include_metadata,
    const texsolve_result* inherited_metadata
) {
    Json node = Json::object();
    if (result == nullptr) {
        node.set("kind", "none");
        return node;
    }
    node.set("kind", std::string(result_kind_name(texsolve_result_kind(result))));
    const std::string name = string_of(texsolve_result_name(result));
    if (!name.empty())
        node.set("name", name);
    const std::string exact = string_of(texsolve_result_exact_latex(result));
    if (!exact.empty())
        node.set("exactLatex", exact);
    const std::string approximation = string_of(texsolve_result_approximation(result));
    if (!approximation.empty())
        node.set("approximation", approximation);
    const std::string backend = string_of(texsolve_result_backend(result));
    if (!backend.empty())
        node.set("backend", backend);
    if (budget.remaining == 0 || depth >= kMaxResultDepth) {
        node.set("truncated", true);
        budget.truncated = true;
        return node;
    }
    --budget.remaining;
    const texsolve_result* metadata = texsolve_result_metadata(result);
    const texsolve_result* child_inherited = metadata != nullptr ? metadata : inherited_metadata;
    const std::size_t child_count = texsolve_result_child_count(result);
    if (child_count != 0) {
        Json children = Json::array();
        for (std::size_t index = 0; index < child_count; ++index) {
            if (budget.remaining == 0) {
                node.set("truncated", true);
                budget.truncated = true;
                break;
            }
            children.push(node_to_json(
                texsolve_result_child(result, index),
                budget,
                depth + 1,
                include_metadata,
                child_inherited
            ));
        }
        if (!children.items().empty())
            node.set("children", std::move(children));
    }
    if (include_metadata && metadata != nullptr && metadata != inherited_metadata) {
        if (budget.remaining == 0) {
            node.set("truncated", true);
            budget.truncated = true;
        } else {
            // A metadata accessor returns the metadata inherited from the
            // nearest ancestor. Only emit it where it first appears; the
            // metadata node itself never carries nested metadata.
            node.set("metadata", node_to_json(metadata, budget, depth + 1, false, nullptr));
        }
    }
    return node;
}

void append_limited(std::string& out, std::string_view text, bool& truncated) {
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
    return std::string(indent * 2, ' ');
}

void render_result(
    const texsolve_result* result, std::size_t indent, std::string& out, bool& truncated
) {
    if (result == nullptr || truncated)
        return;
    const std::string prefix = indent_of(indent);
    append_limited(out, prefix, truncated);
    const std::string name = string_of(texsolve_result_name(result));
    if (!name.empty())
        append_limited(out, name + ": ", truncated);
    const std::string exact = string_of(texsolve_result_exact_latex(result));
    const std::string approximation = string_of(texsolve_result_approximation(result));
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
            out, std::string(result_kind_name(texsolve_result_kind(result))) + "\n", truncated
        );
    }
    if (truncated)
        return;
    const std::size_t child_count = texsolve_result_child_count(result);
    for (std::size_t index = 0; index < child_count; ++index) {
        render_result(texsolve_result_child(result, index), indent + 1, out, truncated);
        if (truncated)
            return;
    }
    if (indent == 0) {
        if (const texsolve_result* metadata = texsolve_result_metadata(result);
            metadata != nullptr && texsolve_result_child_count(metadata) != 0) {
            append_limited(out, "\nmetadata:\n", truncated);
            const std::size_t count = texsolve_result_child_count(metadata);
            for (std::size_t index = 0; index < count; ++index) {
                render_result(texsolve_result_child(metadata, index), 1, out, truncated);
                if (truncated)
                    return;
            }
        }
    }
}

Json diagnostics_to_json(const texsolve_result* result) {
    Json diagnostics = Json::array();
    if (result == nullptr)
        return diagnostics;
    const std::size_t count = texsolve_result_diagnostic_count(result);
    for (std::size_t index = 0; index < count; ++index) {
        texsolve_diagnostic diagnostic{};
        diagnostic.struct_size = sizeof(diagnostic);
        if (texsolve_result_diagnostic(result, index, &diagnostic) != TEXSOLVE_STATUS_OK)
            continue;
        Json item = Json::object();
        item.set("severity", std::string(severity_name(diagnostic.severity)));
        item.set("code", std::string(diagnostic_code_name(diagnostic.code)));
        item.set("beginByte", static_cast<std::uint64_t>(diagnostic.begin_byte));
        item.set("endByte", static_cast<std::uint64_t>(diagnostic.end_byte));
        item.set("message", string_of(diagnostic.message));
        diagnostics.push(std::move(item));
    }
    return diagnostics;
}

std::string diagnostics_text(const texsolve_result* result) {
    std::string text;
    if (result == nullptr)
        return text;
    const std::size_t count = texsolve_result_diagnostic_count(result);
    for (std::size_t index = 0; index < count; ++index) {
        texsolve_diagnostic diagnostic{};
        diagnostic.struct_size = sizeof(diagnostic);
        if (texsolve_result_diagnostic(result, index, &diagnostic) != TEXSOLVE_STATUS_OK)
            continue;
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
    return text;
}

ToolResult tool_error(std::string message, const texsolve_result* result = nullptr) {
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

bool read_backend_options(
    const ToolDefinition& tool, const Json& arguments, RequestStorage& storage, std::string& error
) {
    if (!read_enum(
            arguments,
            "symbolic_backend",
            {{"auto", TEXSOLVE_SYMBOLIC_AUTO},
             {"symengine", TEXSOLVE_SYMBOLIC_SYMENGINE},
             {"ginac", TEXSOLVE_SYMBOLIC_GINAC}},
            storage.symbolic_backend,
            error
        )) {
        return false;
    }
    if (tool.exposes_integration_backend && !read_enum(
                                                arguments,
                                                "integration_backend",
                                                {{"auto", TEXSOLVE_INTEGRATION_AUTO},
                                                 {"gsl", TEXSOLVE_INTEGRATION_GSL},
                                                 {"boost", TEXSOLVE_INTEGRATION_BOOST_MATH}},
                                                storage.integration_backend,
                                                error
                                            )) {
        return false;
    }
    if (tool.exposes_linear_algebra_backend &&
        !read_enum(
            arguments,
            "linear_algebra_backend",
            {{"auto", TEXSOLVE_LINEAR_ALGEBRA_AUTO},
             {"eigen", TEXSOLVE_LINEAR_ALGEBRA_EIGEN},
             {"armadillo", TEXSOLVE_LINEAR_ALGEBRA_ARMADILLO}},
            storage.linear_algebra_backend,
            error
        )) {
        return false;
    }
    if (tool.exposes_optimization) {
        if (!read_enum(
                arguments,
                "optimization_backend",
                {{"auto", TEXSOLVE_OPTIMIZATION_AUTO},
                 {"ceres", TEXSOLVE_OPTIMIZATION_CERES},
                 {"nlopt", TEXSOLVE_OPTIMIZATION_NLOPT}},
                storage.optimization_backend,
                error
            )) {
            return false;
        }
        if (!read_enum(
                arguments,
                "optimization_kind",
                {{"auto", TEXSOLVE_OPTIMIZATION_KIND_AUTO},
                 {"general", TEXSOLVE_OPTIMIZATION_KIND_GENERAL},
                 {"least_squares", TEXSOLVE_OPTIMIZATION_KIND_LEAST_SQUARES}},
                storage.optimization_kind,
                error
            )) {
            return false;
        }
    }
    return true;
}

ToolResult
execute_calculation(const ToolDefinition& tool, const Json& arguments, ContextStore& contexts) {
    if (!arguments.is_object())
        return tool_error("arguments must be a JSON object");

    std::string error;
    if (!check_unknown_arguments(arguments, tool.input_schema, error))
        return tool_error(error);

    RequestStorage storage;
    storage.operation = tool.operation;
    if (!read_string(arguments, "expression", true, storage.latex, error))
        return tool_error(error);
    if (storage.latex.empty())
        return tool_error("argument 'expression' must not be empty");
    if (tool.operation == TEXSOLVE_OPERATION_DEFINE &&
        arguments.find("context_id") == nullptr) {
        return tool_error("missing required argument: context_id");
    }
    if (!read_uint(
            arguments, "precision", kMinPrecision, kMaxPrecision, storage.precision, error
        ) ||
        !read_uint(
            arguments,
            "max_iterations",
            kMinIterations,
            kMaxIterations,
            storage.max_iterations,
            error
        ) ||
        !read_uint(
            arguments, "deadline_ms", kMinDeadlineMs, kMaxDeadlineMs, storage.deadline_ms, error
        )) {
        return tool_error(error);
    }
    if (!read_backend_options(tool, arguments, storage, error))
        return tool_error(error);
    if (tool.exposes_bindings && !read_bindings(arguments, storage.bindings, error)) {
        return tool_error(error);
    }
    if (tool.exposes_optimization) {
        if (!read_bindings(arguments, storage.bindings, error))
            return tool_error(error);
        if (!read_residuals(arguments, storage.residuals, error))
            return tool_error(error);
        if (storage.optimization_kind == TEXSOLVE_OPTIMIZATION_KIND_LEAST_SQUARES &&
            storage.residuals.empty()) {
            return tool_error(
                "optimization_kind 'least_squares' requires at least "
                "one residual"
            );
        }
        if (storage.optimization_kind == TEXSOLVE_OPTIMIZATION_KIND_GENERAL &&
            !storage.residuals.empty()) {
            return tool_error("optimization_kind 'general' does not accept residuals");
        }
    }

    texsolve_context* context = nullptr;
    ScopedContext temporary;
    std::string context_id;
    if (arguments.find("context_id") != nullptr) {
        if (!read_string(arguments, "context_id", false, context_id, error))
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

    std::vector<texsolve_binding> bindings;
    bindings.reserve(storage.bindings.size());
    for (const auto& binding : storage.bindings) {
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

    std::vector<texsolve_string_view> residuals;
    residuals.reserve(storage.residuals.size());
    for (const auto& residual : storage.residuals) {
        residuals.push_back({residual.data(), residual.size()});
    }
    if (!residuals.empty()) {
        request.residuals = residuals.data();
        request.residual_count = residuals.size();
    }

    texsolve_result* result = nullptr;
    const texsolve_status status = texsolve_execute(context, &request, &result);
    if (status != TEXSOLVE_STATUS_OK) {
        ToolResult outcome = tool_error(
            std::string("computation failed with status ") + std::string(status_name(status)),
            result
        );
        texsolve_result_destroy(result);
        return outcome;
    }
    if (result == nullptr) {
        texsolve_result_destroy(result);
        return tool_error("the engine returned no result");
    }

    Json structured = Json::object();
    NodeBudget budget;
    Json node = node_to_json(result, budget, 0, true, nullptr);
    for (const auto& member : node.members()) {
        structured.set(member.first, member.second);
    }
    structured.set("status", "ok");
    Json diagnostics = diagnostics_to_json(result);
    if (!diagnostics.items().empty())
        structured.set("diagnostics", std::move(diagnostics));

    std::string text;
    bool truncated = false;
    render_result(result, 0, text, truncated);
    const std::string backend = string_of(texsolve_result_backend(result));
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

    ToolResult outcome;
    outcome.ok = true;
    outcome.text = std::move(text);
    outcome.has_structured = true;
    outcome.structured = std::move(structured);
    texsolve_result_destroy(result);
    return outcome;
}

// ---------------------------------------------------------------------------
// Context tool
// ---------------------------------------------------------------------------

bool configure_created_context(
    texsolve_context* context, const Json& arguments, std::string& error
) {
    texsolve_context_options options{};
    options.struct_size = sizeof(options);
    options.abi_version = TEXSOLVE_ABI_VERSION;
    if (!read_uint(
            arguments, "precision", kMinPrecision, kMaxPrecision, options.precision_digits, error
        ) ||
        !read_uint(
            arguments,
            "max_iterations",
            kMinIterations,
            kMaxIterations,
            options.max_iterations,
            error
        ) ||
        !read_uint(
            arguments, "deadline_ms", kMinDeadlineMs, kMaxDeadlineMs, options.deadline_ms, error
        )) {
        return false;
    }
    if (!read_enum(
            arguments,
            "symbolic_backend",
            {{"auto", TEXSOLVE_SYMBOLIC_AUTO},
             {"symengine", TEXSOLVE_SYMBOLIC_SYMENGINE},
             {"ginac", TEXSOLVE_SYMBOLIC_GINAC}},
            options.symbolic_backend,
            error
        ) ||
        !read_enum(
            arguments,
            "linear_algebra_backend",
            {{"auto", TEXSOLVE_LINEAR_ALGEBRA_AUTO},
             {"eigen", TEXSOLVE_LINEAR_ALGEBRA_EIGEN},
             {"armadillo", TEXSOLVE_LINEAR_ALGEBRA_ARMADILLO}},
            options.linear_algebra_backend,
            error
        ) ||
        !read_enum(
            arguments,
            "integration_backend",
            {{"auto", TEXSOLVE_INTEGRATION_AUTO},
             {"gsl", TEXSOLVE_INTEGRATION_GSL},
             {"boost", TEXSOLVE_INTEGRATION_BOOST_MATH}},
            options.integration_backend,
            error
        ) ||
        !read_enum(
            arguments,
            "optimization_backend",
            {{"auto", TEXSOLVE_OPTIMIZATION_AUTO},
             {"ceres", TEXSOLVE_OPTIMIZATION_CERES},
             {"nlopt", TEXSOLVE_OPTIMIZATION_NLOPT}},
            options.optimization_backend,
            error
        )) {
        return false;
    }
    const bool changed =
        options.precision_digits != 0 || options.max_iterations != 0 || options.deadline_ms != 0;
    const bool backend_changed =
        options.symbolic_backend != 0 || options.linear_algebra_backend != 0 ||
        options.integration_backend != 0 || options.optimization_backend != 0;
    if (!changed && !backend_changed)
        return true;
    if (texsolve_context_configure(context, &options) != TEXSOLVE_STATUS_OK) {
        error = "the engine rejected the context configuration";
        return false;
    }
    return true;
}

ToolResult execute_context_tool(const Json& arguments, ContextStore& contexts) {
    if (!arguments.is_object())
        return tool_error("arguments must be a JSON object");
    std::string error;
    const ToolDefinition* tool = find_tool("texsolve_context");
    if (tool != nullptr && !check_unknown_arguments(arguments, tool->input_schema, error)) {
        return tool_error(error);
    }
    std::int32_t action = -1;
    enum { kCreate, kReset, kDestroy, kList, kDescribe };
    if (!read_enum(
            arguments,
            "action",
            {{"create", kCreate},
             {"reset", kReset},
             {"destroy", kDestroy},
             {"list", kList},
             {"describe", kDescribe}},
            action,
            error
        )) {
        return tool_error(error);
    }
    if (action < 0)
        return tool_error("missing required argument: action");

    if (action != kCreate) {
        for (const char* key :
             {"precision",
              "deadline_ms",
              "max_iterations",
              "symbolic_backend",
              "linear_algebra_backend",
              "integration_backend",
              "optimization_backend"}) {
            if (arguments.find(key) != nullptr)
                return tool_error(
                    "argument '" + std::string(key) + "' is only valid with action 'create'"
                );
        }
    }

    std::string context_id;
    if (action != kCreate && action != kList) {
        if (!read_string(arguments, "context_id", true, context_id, error))
            return tool_error(error);
    } else if (arguments.find("context_id") != nullptr) {
        if (!read_string(arguments, "context_id", false, context_id, error))
            return tool_error(error);
    }

    if (action == kCreate) {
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
        ToolResult outcome;
        outcome.ok = true;
        outcome.text = "Created persistent context " + created.id + ". " +
                       std::to_string(contexts.size()) + " of " + std::to_string(contexts.limit()) +
                       " context slots are in use. Pass context_id to "
                       "other tools to reuse it.";
        outcome.has_structured = true;
        outcome.structured = Json::object();
        outcome.structured.set("action", "create");
        outcome.structured.set("contextId", created.id);
        return outcome;
    }

    if (action == kList) {
        const auto ids = contexts.ids();
        ToolResult outcome;
        outcome.ok = true;
        outcome.text = "Live contexts: " + std::to_string(ids.size()) + " of " +
                       std::to_string(contexts.limit()) + ".";
        Json list = Json::array();
        for (const auto& id : ids) {
            outcome.text += "\n  " + id;
            list.push(id);
        }
        if (ids.empty())
            outcome.text += "\n  (none)";
        outcome.has_structured = true;
        outcome.structured = Json::object();
        outcome.structured.set("action", "list");
        outcome.structured.set("contexts", std::move(list));
        return outcome;
    }

    auto lookup = contexts.find(context_id);
    if (lookup.context == nullptr)
        return tool_error(lookup.error);

    if (action == kReset) {
        if (!contexts.reset(context_id, error))
            return tool_error(error);
        ToolResult outcome;
        outcome.ok = true;
        outcome.text =
            "Cleared definitions in context " + context_id + "; its configuration is preserved.";
        outcome.has_structured = true;
        outcome.structured = Json::object();
        outcome.structured.set("action", "reset");
        outcome.structured.set("contextId", context_id);
        return outcome;
    }

    if (action == kDestroy) {
        if (!contexts.destroy(context_id, error))
            return tool_error(error);
        ToolResult outcome;
        outcome.ok = true;
        outcome.text = "Destroyed context " + context_id + ". " + std::to_string(contexts.size()) +
                       " context slots remain in use.";
        outcome.has_structured = true;
        outcome.structured = Json::object();
        outcome.structured.set("action", "destroy");
        outcome.structured.set("contextId", context_id);
        return outcome;
    }

    texsolve_result* snapshot = nullptr;
    const texsolve_status status = texsolve_context_snapshot(lookup.context, &snapshot);
    if (status != TEXSOLVE_STATUS_OK || snapshot == nullptr) {
        texsolve_result_destroy(snapshot);
        return tool_error(
            std::string("failed to snapshot context with status ") +
            std::string(status_name(status))
        );
    }
    NodeBudget budget;
    Json node = node_to_json(snapshot, budget, 0, true, nullptr);
    std::string text;
    bool truncated = false;
    render_result(snapshot, 0, text, truncated);
    const std::string details = diagnostics_text(snapshot);
    texsolve_result_destroy(snapshot);
    if (text.empty())
        text = "(empty snapshot)";
    if (!details.empty())
        text += details;

    ToolResult outcome;
    outcome.ok = true;
    outcome.text = "Context " + context_id + " snapshot:\n" + text;
    outcome.has_structured = true;
    outcome.structured = Json::object();
    outcome.structured.set("action", "describe");
    outcome.structured.set("contextId", context_id);
    outcome.structured.set("result", std::move(node));
    return outcome;
}

} // namespace

const std::vector<ToolDefinition>& tool_definitions() {
    return catalog();
}

const ToolDefinition* find_tool(std::string_view name) {
    for (const auto& tool : catalog()) {
        if (tool.name == name)
            return &tool;
    }
    return nullptr;
}

ToolResult call_tool(const ToolDefinition& tool, const Json& arguments, ContextStore& contexts) {
    try {
        if (tool.category == ToolCategory::Context)
            return execute_context_tool(arguments, contexts);
        return execute_calculation(tool, arguments, contexts);
    } catch (const std::exception& exception) {
        return tool_error(std::string("internal error: ") + exception.what());
    } catch (...) {
        return tool_error("internal error while running the tool");
    }
}

} // namespace texsolve::mcp
