#include "texsolve/mcp/tools/catalog.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "texsolve/mcp/tools/schemas.hpp"
#include "texsolve/mcp/tools/support.hpp"

namespace texsolve::mcp::tools {

    namespace {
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
    } // namespace

    // The catalog is immutable after first use and shared by tools/list and
    // tools/call.
    const std::vector<ToolDefinition> & catalog() {
        static const std::vector<ToolDefinition> tools = make_definitions();
        return tools;
    }

} // namespace texsolve::mcp::tools
