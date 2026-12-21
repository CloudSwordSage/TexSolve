#include "texsolve/mcp/protocol/server.hpp"

#include <array>
#include <cstdint>
#include <exception>
#include <string>
#include <utility>

#include "common/texsolve.h"

#include "texsolve/mcp/tools/api.hpp"

namespace texsolve::mcp {
    namespace {

        struct ProtocolSupport {
                std::string_view version;
        };

        // Ordered newest first. Only versions with a complete implementation
        // are listed. 2026-07-28 is reserved for the stateless revision: adding
        // it requires implementing its stateless transport rules, so it must
        // not be advertised early.
        constexpr std::array<ProtocolSupport, 1> kSupportedProtocols{
            {
             {"2025-11-25"},
             }
        };
        constexpr std::size_t kMaxPromptArgumentBytes = 65536;

        std::string negotiate_protocol_version(const std::string & requested) {
            const auto supported = McpServer::supported_protocol_versions();
            if (supported.empty())
                return requested;
            for (const auto & version : supported) {
                if (version == requested)
                    return version;
            }
            return supported.front();
        }

        Json server_capabilities() {
            Json capabilities = Json::object();
            // Only features implemented by this build are advertised. The
            // server never emits list_changed or resource update notifications,
            // so listChanged and subscribe are intentionally absent.
            capabilities.set("tools", Json::object());
            capabilities.set("resources", Json::object());
            capabilities.set("prompts", Json::object());
            return capabilities;
        }

        Json server_info_json() {
            Json server_info = Json::object();
            server_info.set("name", "texsolve-mcp");
            server_info.set("title", "TexSolve MCP Server");
            server_info.set(
                "version",
                std::to_string(TEXSOLVE_VERSION_MAJOR) + "." +
                    std::to_string(TEXSOLVE_VERSION_MINOR) + "." +
                    std::to_string(TEXSOLVE_VERSION_PATCH)
            );
            server_info.set(
                "description",
                "LaTeX computer algebra engine with exact and approximate "
                "results."
            );
            return server_info;
        }

        std::string server_instructions() {
            return "TexSolve computes over LaTeX. Call tools with plain UTF-8 "
                   "LaTeX "
                   "strings, without "
                   "$ or \\( \\) delimiters. Use texsolve_context to create a "
                   "persistent context "
                   "when you need variables or definitions to survive across "
                   "calls; "
                   "otherwise each "
                   "call is stateless. Read texsolve://docs/latex-syntax for "
                   "accepted "
                   "notation.";
        }

        Json make_response(const Json & id, Json result) {
            Json response = Json::object();
            response.set("jsonrpc", "2.0");
            response.set("id", id);
            response.set("result", std::move(result));
            return response;
        }

        Json make_error_response(
            const Json & id,
            int code,
            std::string message,
            const Json * data = nullptr
        ) {
            Json response = Json::object();
            response.set("jsonrpc", "2.0");
            response.set("id", id);
            Json error = Json::object();
            error.set("code", code);
            error.set("message", std::move(message));
            if (data != nullptr)
                error.set("data", *data);
            response.set("error", std::move(error));
            return response;
        }

        bool require_params_object(
            const Json * params,
            const Json *& object,
            std::string & error
        ) {
            if (params == nullptr) {
                error = "params object is required";
                return false;
            }
            if (!params->is_object()) {
                error = "params must be a JSON object";
                return false;
            }
            object = params;
            return true;
        }

        Json make_text_content(const std::string & text) {
            Json content = Json::object();
            content.set("type", "text");
            content.set("text", text);
            return content;
        }

        // ---------------------------------------------------------------------------
        // Resources
        // ---------------------------------------------------------------------------

        struct ResourceEntry {
                std::string_view uri;
                std::string_view name;
                std::string_view title;
                std::string_view description;
                std::string_view mime_type;
                std::string_view content;
        };

        constexpr std::array<ResourceEntry, 6> kResources{
            {
             {"texsolve://docs/overview",
                 "overview",
                 "TexSolve MCP server overview",
                 "Capabilities, transport, protocol version, and the tool "
                 "catalog.",
                 "text/markdown",
                 R"MD(# TexSolve MCP server

TexSolve is a LaTeX computer algebra engine. This server exposes the engine to
MCP clients over stdio using newline-delimited JSON-RPC 2.0.

- Protocol version: 2025-11-25.
- Transport: stdin/stdout, one UTF-8 JSON message per line. Logs go to stderr.
- Tools: evaluation, simplification, expansion, factorization, equation solving,
  differentiation, integration, limits, finite sums and products, linear
  algebra, optimization, ODE initial value problems, definitions, and context
  management.
- Resources: static documentation under texsolve://docs/.
- Prompts: guided templates under prompts/list.

Calculation tools accept optional `precision`, `deadline_ms`,
`max_iterations`, and `symbolic_backend`. Every tool also accepts an optional
`context_id`; without one the call runs in a fresh temporary context and cannot
affect another call.

The server has no file, shell, or network access. It only computes on the LaTeX
that it receives.
)MD"},
             {"texsolve://docs/latex-syntax",
                 "latex-syntax",
                 "TexSolve LaTeX input subset",
                 "Accepted LaTeX commands, operators, functions, and "
                 "notation.",
                 "text/markdown",
                 R"MD(# LaTeX input subset

Pass mathematical LaTeX without `$`, `\(`, `\)`, `\[` or `\]` document
delimiters. Input must be UTF-8.

## Operators and atoms

- Arithmetic: `+ - * \cdot \times / ^ !`, implicit multiplication such as `2x`
  and `x(y+1)`.
- Fractions and roots: `\frac{a}{b}`, `\sqrt{x}`, `\sqrt[3]{x}`.
- Grouping: `{...}`, `(...)`, `\left(...\right)`, `\left|...\right|`.
- Constants: `\pi`, `e`, `i`, `\infty`.
- Symbols: single Latin letters, supported Greek commands, and
  `\operatorname{name}` for longer identifiers.
- Functions: `\sin \cos \tan \arcsin \arccos \arctan \sinh \cosh \tanh \exp
  \ln \log \abs \floor \ceil \min \max`.
- Relations: `=`, `<`, `>`, `\le`, `\ge`; separate relation sets with commas or
  a `cases` environment.

## Calculus notation

- Derivative: `\frac{d}{dx}{x^2}`, `\frac{d^2}{dx^2}{x^3}`.
- Partial derivative: `\frac{\partial}{\partial x}{xy}`.
- Integral: `\int x^2\,dx`, `\int_{0}^{1}x^2\,dx`, `\iint_{0}^{1}xy\,dx\,dy`.
- Limit: `\lim_{x\to 0}\frac{\sin{x}}{x}`, `\lim_{x\to\infty}\frac{1}{x}`.
- Finite sum/product: `\sum_{k=1}^{10}k`, `\prod_{k=1}^{5}k`. Bounds must be
  finite integers.

## Matrices, equations, optimization, ODE

- Matrix: `\begin{pmatrix}1&2\\3&4\end{pmatrix}`.
- Matrix operations: `\det`, `\operatorname{rank}`, `\operatorname{inv}`,
  `\operatorname{eigenvalues}`, `\operatorname{eigenvectors}`.
- Equations: `x^2-1=0`; systems: `\begin{cases}x+y=2\\x-y=0\end{cases}`.
- Optimization: `\min_{x,y}{(x-1)^2+y^2}`, constraints after a comma:
  `\min_{x}{x^2},\;x\ge 1`.
- ODE: `\frac{dy}{dt}=y,\;y(0)=1,\;t\in[0,1]`.

Unknown commands, `\newcommand`, `\input`, and `\usepackage` are rejected.
)MD"},
             {"texsolve://docs/operations",
                 "operations",
                 "TexSolve operation semantics",
                 "Mapping between MCP tools and engine operations, with "
                 "examples.",
                 "text/markdown",
                 R"MD(# Operations and MCP tools

| Operation | MCP tool | Example input |
|---|---|---|
| EVALUATE | texsolve_evaluate | `\frac{1}{3}+\frac{1}{6}` |
| SIMPLIFY | texsolve_simplify | `\frac{x^2-1}{x-1}` |
| EXPAND | texsolve_expand | `(x+1)^3` |
| FACTOR | texsolve_factor | `x^2-1` |
| SOLVE | texsolve_solve | `x^2-1=0` |
| DIFFERENTIATE | texsolve_differentiate | `\frac{d}{dx}{x^2}` |
| INTEGRATE | texsolve_integrate | `\int_{0}^{1}x^2\,dx` |
| LIMIT | texsolve_limit | `\lim_{x\to 0}\frac{\sin{x}}{x}` |
| SUM | texsolve_sum | `\sum_{k=1}^{10}k` |
| PRODUCT | texsolve_product | `\prod_{k=1}^{5}k` |
| LINEAR_ALGEBRA | texsolve_linear_algebra | `\det\begin{pmatrix}1&2\\3&4\end{pmatrix}` |
| OPTIMIZE | texsolve_optimize | `\min_{x,y}{(x-1)^2+y^2}` |
| ODE_IVP | texsolve_ode | `\frac{dy}{dt}=y,\;y(0)=1,\;t\in[0,1]` |
| DEFINE | texsolve_define | `f(x):=x^2+1` |

The engine returns OPERATION_MISMATCH when the selected tool does not match the
top-level structure. For example, texsolve_solve requires a relation, and
texsolve_ode requires an ODE clause with an interval.

Optimization needs an initial value for every declared variable. Supply them in
the `bindings` object, for example `{"x": "1", "y": "0"}`. Bindings may also be
objects with `value`, `lower`, and `upper` string fields. Least-squares problems
use `optimization_kind: "least_squares"` plus a non-empty `residuals` array.

Definitions (`:=`) only persist when a `context_id` is supplied; see
texsolve://docs/contexts.
)MD"},
             {"texsolve://docs/results",
                 "results",
                 "TexSolve result structure",
                 "Result kinds, metadata, approximations, diagnostics, and "
                 "structured output.",
                 "text/markdown",
                 R"MD(# Result structure

Each successful calculation returns both human-readable text and
`structuredContent`:

- `status`: `"ok"`.
- `kind`: stable result kind, such as `integer`, `rational`, `real`, `symbolic`,
  `list`, `mapping`, `matrix`, `root_set`, `optimum`, or `trajectory`.
- `exactLatex`: exact LaTeX value when available.
- `approximation`: decimal approximation when available.
- `backend`: backend that produced the value, when known.
- `children`: ordered mathematical children. Named children carry `name`.
- `metadata`: a separate node with `precision_digits` and, when available,
  `error_estimate`, `iterations`, `converged`, `termination_reason`, `domain`,
  or `steps`.
- `diagnostics`: non-fatal diagnostics.

Root sets contain `root` children with `value`, `multiplicity`, and
`search_kind` (`analytic`, `interval`, or `local`). Matrices contain row `list`
children. Optimization results contain `variables` and `objective`. Trajectory
results contain `sample` children with `t` and state values.

Tool execution failures use an MCP tool result with `isError: true` and a
readable message that includes the engine status and diagnostics. Protocol-level
failures (invalid JSON, unknown method, malformed params) use JSON-RPC errors.

Large result trees are capped. A truncated subtree carries `"truncated": true`,
and the text form ends with a truncation notice.
)MD"},
             {"texsolve://docs/contexts",
                 "contexts",
                 "Context lifecycle",
                 "Stateless versus persistent calculation contexts and "
                 "their isolation rules.",
                 "text/markdown",
                 R"MD(# Calculation contexts

TexSolve contexts hold variables, functions, precision defaults, and backend
preferences.

## Stateless calls

Every calculation tool call without `context_id` allocates a temporary context,
runs exactly one request, and destroys it. Nothing is retained between calls.

## Persistent contexts

Use the `texsolve_context` tool:

1. `{"action": "create"}` returns an id such as `ctx-1`. Optional
   `precision`, `deadline_ms`, `max_iterations`, and backend fields configure
   that context.
2. Pass `"context_id": "ctx-1"` to calculation tools to reuse it.
3. `{"action": "describe", "context_id": "ctx-1"}` returns a snapshot of
   variables, functions, and configuration.
4. `{"action": "reset", "context_id": "ctx-1"}` clears definitions but keeps
   configuration.
5. `{"action": "destroy", "context_id": "ctx-1"}` releases the context.
6. `{"action": "list"}` lists live ids.

Contexts are fully isolated. A definition stored in one context is invisible in
another and in stateless calls. At most 16 contexts may be live; the server
destroys all remaining contexts when it exits. The MCP connection lifetime and
the context lifetime are independent: destroying a context does not end the
session, and ending the session releases every context.
)MD"},
             {"texsolve://docs/limits",
                 "limits",
                 "Server limits and safety",
                 "Input, precision, deadline, output, and security limits.",
                 "text/markdown",
                 R"MD(# Limits and safety

- Maximum request line: 1 MiB of UTF-8 JSON.
- Maximum expression: 65536 UTF-8 bytes.
- Precision: 1 to 1000 decimal digits per request. The engine default is 15.
- Deadline: 1 to 600000 ms per request. The engine checks deadlines at safe
  points. It does not forcibly terminate threads, so a backend call that cannot
  be interrupted may overshoot a deadline.
- Iterations: 1 to 1000000.
- Bindings: at most 32; each value at most 8192 bytes.
- Residuals: 1 to 32 for least-squares problems.
- Text output: at most 256 KiB per tool result.
- Structured result nodes: at most 20000, with a depth limit of 32.
- Live persistent contexts: at most 16.
- JSON nesting depth: 64; duplicate object keys are rejected.
- JSON object members: at most 1024.
- Numeric backends use double precision; `precision_digits` reports the requested precision, but effective digits are limited to about 15-17.
- stdout carries protocol messages only; diagnostics and logs go to stderr.

The server exposes no file reading, shell execution, network access, or dynamic
tool loading. Tool arguments are validated before they reach the C ABI.
)MD"},
             }
        };

        const std::array<ResourceEntry, 6> & resource_catalog() {
            return kResources;
        }

        const ResourceEntry * find_resource(std::string_view uri) {
            for (const auto & entry : resource_catalog()) {
                if (entry.uri == uri)
                    return &entry;
            }
            return nullptr;
        }

        // ---------------------------------------------------------------------------
        // Prompts
        // ---------------------------------------------------------------------------

        struct PromptArgument {
                std::string_view name;
                std::string_view description;
                bool required;
        };

        struct PromptEntry {
                std::string_view name;
                std::string_view title;
                std::string_view description;
                std::vector<PromptArgument> arguments;
                std::string (*build)(const Json & arguments);
        };

        std::string argument_text(
            const Json & arguments,
            std::string_view name
        ) {
            const Json * value = arguments.find(name);
            if (value == nullptr || !value->is_string())
                return {};
            return value->as_string();
        }

        std::string build_simplify_prompt(const Json & arguments) {
            const std::string expression =
                argument_text(arguments, "expression");
            const std::string goal = argument_text(arguments, "goal");
            std::string text = "Use the texsolve_simplify MCP tool to simplify "
                               "this LaTeX expression.\n\n"
                               "Expression (LaTeX): " +
                               expression + "\n";
            if (!goal.empty())
                text += "Simplification goal: " + goal + "\n";
            text += "\nPass the expression as a plain JSON string without $ or "
                    "\\( \\) delimiters. "
                    "Report the exact LaTeX result, the decimal approximation "
                    "when present, and any "
                    "diagnostics. Do not claim a result that the tool did not "
                    "return.";
            return text;
        }

        std::string build_solve_prompt(const Json & arguments) {
            const std::string equation = argument_text(arguments, "equation");
            const std::string variable = argument_text(arguments, "variable");
            std::string text = "Use the texsolve_solve MCP tool to solve this "
                               "equation or relation set.\n\n"
                               "Equation (LaTeX): " +
                               equation + "\n";
            if (!variable.empty())
                text += "Preferred unknown to report: " + variable + "\n";
            text += "\nReport every root with its multiplicity and "
                    "search_kind, plus any domain metadata "
                    "for parametric solutions. If the engine reports that no "
                    "analytic solution is available, "
                    "say so instead of inventing a solution. If a numeric "
                    "search is needed, you may supply "
                    "an initial value through the bindings object.";
            return text;
        }

        std::string build_verify_prompt(const Json & arguments) {
            const std::string expression =
                argument_text(arguments, "expression");
            const std::string claimed =
                argument_text(arguments, "claimed_result");
            return "Verify the following mathematical claim with TexSolve.\n\n"
                   "Expression (LaTeX): " +
                   expression + "\nClaimed result: " + claimed +
                   "\n\nChoose the matching tool (texsolve_evaluate, "
                   "texsolve_simplify, "
                   "texsolve_solve, texsolve_differentiate, "
                   "texsolve_integrate, or another tool from "
                   "tools/list), run it, and compare its exact LaTeX result "
                   "and approximation with the "
                   "claim. State whether the claim is supported, contradicted, "
                   "or cannot be checked, and "
                   "quote the engine output. Do not treat a textual similarity "
                   "as proof.";
        }

        const std::array<PromptEntry, 3> & prompt_catalog() {
            static const std::array<PromptEntry, 3> entries{
                {
                 {"texsolve_simplify_expression",
                     "Simplify a LaTeX expression",
                     "Guides an agent to simplify an expression with "
                     "texsolve_simplify and report the exact "
                     "and approximate forms.",
                     {{"expression", "LaTeX expression to simplify", true},
                      {"goal",
                       "Optional simplification goal, such as a target form",
                       false}},
                     build_simplify_prompt},
                 {"texsolve_solve_equation",
                     "Solve an equation",
                     "Guides an agent to solve an equation or relation set "
                     "with texsolve_solve and report all "
                     "roots and domains.",
                     {{"equation", "Equation or relation set in LaTeX", true},
                      {"variable",
                       "Optional unknown to emphasize in the report",
                       false}},
                     build_solve_prompt},
                 {"texsolve_verify_calculation",
                     "Verify a mathematical claim",
                     "Guides an agent to check a claimed result with the "
                     "appropriate TexSolve tool.",
                     {{"expression",
                       "LaTeX expression or problem to evaluate",
                       true},
                      {"claimed_result",
                       "Result claimed by the user or another system",
                       true}},
                     build_verify_prompt},
                 }
            };
            return entries;
        }

        const PromptEntry * find_prompt(std::string_view name) {
            for (const auto & entry : prompt_catalog()) {
                if (entry.name == name)
                    return &entry;
            }
            return nullptr;
        }

        struct RpcRequest {
                const Json * id = nullptr;
                const Json * method = nullptr;
                const Json * params = nullptr;
        };

        std::optional<std::string> validate_rpc_message(
            const Json & message,
            RpcRequest & request
        ) {
            const Json null_id(nullptr);
            if (!message.is_object()) {
                return dump_json(make_error_response(
                    null_id,
                    -32600,
                    "Invalid Request: expected a JSON object"
                ));
            }
            const Json * version = message.find("jsonrpc");
            const Json * id = message.find("id");
            const Json * method = message.find("method");
            if (version == nullptr || !version->is_string() ||
                version->as_string() != "2.0") {
                return dump_json(make_error_response(
                    null_id,
                    -32600,
                    "Invalid Request: jsonrpc must be \"2.0\""
                ));
            }
            if (method == nullptr || !method->is_string()) {
                return dump_json(make_error_response(
                    null_id,
                    -32600,
                    "Invalid Request: method must be a string"
                ));
            }
            if (id != nullptr && !id->is_string() && !id->is_number()) {
                return dump_json(make_error_response(
                    null_id,
                    -32600,
                    "Invalid Request: id must be a string or number"
                ));
            }
            request.id = id;
            request.method = method;
            request.params = message.find("params");
            return std::nullopt;
        }

    } // namespace

    McpServer::McpServer(ServerOptions options)
        : contexts_(options.max_contexts), options_(options),
          negotiated_version_("2025-11-25") {
    }

    std::vector<std::string> McpServer::supported_protocol_versions() {
        std::vector<std::string> versions;
        versions.reserve(kSupportedProtocols.size());
        for (const auto & supported : kSupportedProtocols)
            versions.emplace_back(supported.version);
        return versions;
    }

    McpServer::MethodOutcome McpServer::fail(
        int code,
        std::string message
    ) const {
        MethodOutcome outcome;
        outcome.success = false;
        outcome.error_code = code;
        outcome.error_message = std::move(message);
        return outcome;
    }

    McpServer::MethodOutcome McpServer::initialize(const Json * params) {
        const Json * object = nullptr;
        std::string error;
        if (!require_params_object(params, object, error))
            return fail(-32602, error);
        const Json * requested_version = object->find("protocolVersion");
        if (requested_version == nullptr || !requested_version->is_string() ||
            requested_version->as_string().empty()) {
            return fail(
                -32602,
                "initialize requires params.protocolVersion as a non-empty "
                "string"
            );
        }
        negotiated_version_ =
            negotiate_protocol_version(requested_version->as_string());

        Json result = Json::object();
        result.set("protocolVersion", negotiated_version_);
        result.set("capabilities", server_capabilities());
        result.set("serverInfo", server_info_json());
        result.set("instructions", server_instructions());

        MethodOutcome outcome;
        outcome.result = std::move(result);
        return outcome;
    }

    McpServer::MethodOutcome McpServer::tools_list(const Json * params) {
        if (params != nullptr && !params->is_object())
            return fail(-32602, "params must be an object");
        Json tools = Json::array();
        for (const auto & tool : tool_definitions()) {
            Json item = Json::object();
            item.set("name", tool.name);
            item.set("title", tool.title);
            item.set("description", tool.description);
            item.set("inputSchema", tool.input_schema);
            if (!tool.output_schema.is_null())
                item.set("outputSchema", tool.output_schema);
            tools.push(std::move(item));
        }
        Json result = Json::object();
        result.set("tools", std::move(tools));
        MethodOutcome outcome;
        outcome.result = std::move(result);
        return outcome;
    }

    McpServer::MethodOutcome McpServer::tools_call(const Json * params) {
        const Json * object = nullptr;
        std::string error;
        if (!require_params_object(params, object, error))
            return fail(-32602, error);
        const Json * name = object->find("name");
        if (name == nullptr || !name->is_string() ||
            name->as_string().empty()) {
            return fail(
                -32602,
                "tools/call requires params.name as a non-empty string"
            );
        }
        const Json * arguments = object->find("arguments");
        if (arguments != nullptr && !arguments->is_object()) {
            return fail(
                -32602,
                "tools/call params.arguments must be an object"
            );
        }
        const ToolDefinition * tool = find_tool(name->as_string());
        if (tool == nullptr)
            return fail(-32602, "Unknown tool: " + name->as_string());

        const Json empty_arguments = Json::object();
        const ToolResult tool_result = call_tool(
            *tool,
            arguments == nullptr ? empty_arguments : *arguments,
            contexts_
        );

        Json content = Json::array();
        content.push(make_text_content(tool_result.text));
        Json result = Json::object();
        result.set("content", std::move(content));
        if (tool_result.ok && tool_result.has_structured) {
            result.set("structuredContent", tool_result.structured);
        }
        result.set("isError", !tool_result.ok);

        MethodOutcome outcome;
        outcome.result = std::move(result);
        return outcome;
    }

    McpServer::MethodOutcome McpServer::resources_list(const Json * params) {
        if (params != nullptr && !params->is_object())
            return fail(-32602, "params must be an object");
        Json resources = Json::array();
        for (const auto & entry : resource_catalog()) {
            Json item = Json::object();
            item.set("uri", std::string(entry.uri));
            item.set("name", std::string(entry.name));
            item.set("title", std::string(entry.title));
            item.set("description", std::string(entry.description));
            item.set("mimeType", std::string(entry.mime_type));
            item.set("size", static_cast<std::uint64_t>(entry.content.size()));
            resources.push(std::move(item));
        }
        Json result = Json::object();
        result.set("resources", std::move(resources));
        MethodOutcome outcome;
        outcome.result = std::move(result);
        return outcome;
    }

    McpServer::MethodOutcome McpServer::resources_read(const Json * params) {
        const Json * object = nullptr;
        std::string error;
        if (!require_params_object(params, object, error))
            return fail(-32602, error);
        const Json * uri = object->find("uri");
        if (uri == nullptr || !uri->is_string() || uri->as_string().empty()) {
            return fail(
                -32602,
                "resources/read requires params.uri as a non-empty string"
            );
        }
        const ResourceEntry * entry = find_resource(uri->as_string());
        if (entry == nullptr) {
            MethodOutcome outcome =
                fail(-32002, "Resource not found: " + uri->as_string());
            outcome.has_error_data = true;
            outcome.error_data = Json::object();
            outcome.error_data.set("uri", uri->as_string());
            return outcome;
        }
        Json content = Json::object();
        content.set("uri", std::string(entry->uri));
        content.set("mimeType", std::string(entry->mime_type));
        content.set("text", std::string(entry->content));
        Json contents = Json::array();
        contents.push(std::move(content));
        Json result = Json::object();
        result.set("contents", std::move(contents));
        MethodOutcome outcome;
        outcome.result = std::move(result);
        return outcome;
    }

    McpServer::MethodOutcome McpServer::prompts_list(const Json * params) {
        if (params != nullptr && !params->is_object())
            return fail(-32602, "params must be an object");
        Json prompts = Json::array();
        for (const auto & entry : prompt_catalog()) {
            Json item = Json::object();
            item.set("name", std::string(entry.name));
            item.set("title", std::string(entry.title));
            item.set("description", std::string(entry.description));
            if (!entry.arguments.empty()) {
                Json arguments = Json::array();
                for (const auto & argument : entry.arguments) {
                    Json argument_item = Json::object();
                    argument_item.set("name", std::string(argument.name));
                    argument_item.set(
                        "description",
                        std::string(argument.description)
                    );
                    argument_item.set("required", argument.required);
                    arguments.push(std::move(argument_item));
                }
                item.set("arguments", std::move(arguments));
            }
            prompts.push(std::move(item));
        }
        Json result = Json::object();
        result.set("prompts", std::move(prompts));
        MethodOutcome outcome;
        outcome.result = std::move(result);
        return outcome;
    }

    std::string validate_prompt_arguments(
        const PromptEntry & entry,
        const Json & values
    ) {
        for (const auto & argument : entry.arguments) {
            const Json * value = values.find(argument.name);
            if (value == nullptr && argument.required) {
                return "Missing required prompt argument: " +
                       std::string(argument.name);
            }
            if (value != nullptr && !value->is_string()) {
                return "Prompt argument '" + std::string(argument.name) +
                       "' must be a string";
            }
            if (value != nullptr &&
                value->as_string().size() > kMaxPromptArgumentBytes) {
                return "Prompt argument '" + std::string(argument.name) +
                       "' exceeds 65536 UTF-8 bytes";
            }
        }
        return {};
    }

    McpServer::MethodOutcome McpServer::prompts_get(const Json * params) {
        const Json * object = nullptr;
        std::string error;
        if (!require_params_object(params, object, error))
            return fail(-32602, error);
        const Json * name = object->find("name");
        if (name == nullptr || !name->is_string() ||
            name->as_string().empty()) {
            return fail(
                -32602,
                "prompts/get requires params.name as a non-empty string"
            );
        }
        const PromptEntry * entry = find_prompt(name->as_string());
        if (entry == nullptr)
            return fail(-32602, "Unknown prompt: " + name->as_string());

        const Json * arguments = object->find("arguments");
        if (arguments != nullptr && !arguments->is_object()) {
            return fail(
                -32602,
                "prompts/get params.arguments must be an object"
            );
        }
        const Json empty_arguments = Json::object();
        const Json & values =
            arguments == nullptr ? empty_arguments : *arguments;
        if (const auto validation_error =
                validate_prompt_arguments(*entry, values);
            !validation_error.empty()) {
            return fail(-32602, validation_error);
        }

        Json message = Json::object();
        message.set("role", "user");
        message.set("content", make_text_content(entry->build(values)));
        Json messages = Json::array();
        messages.push(std::move(message));

        Json result = Json::object();
        result.set("description", std::string(entry->description));
        result.set("messages", std::move(messages));
        MethodOutcome outcome;
        outcome.result = std::move(result);
        return outcome;
    }

    McpServer::MethodOutcome McpServer::dispatch(
        std::string_view method,
        const Json * params
    ) {
        if (method == "initialize")
            return initialize(params);
        if (method == "ping") {
            MethodOutcome outcome;
            outcome.result = Json::object();
            return outcome;
        }
        if (method == "tools/list")
            return tools_list(params);
        if (method == "tools/call")
            return tools_call(params);
        if (method == "resources/list")
            return resources_list(params);
        if (method == "resources/read")
            return resources_read(params);
        if (method == "prompts/list")
            return prompts_list(params);
        if (method == "prompts/get")
            return prompts_get(params);
        return fail(-32601, "Method not found: " + std::string(method));
    }

    void McpServer::handle_notification(std::string_view method) {
        if (method == "notifications/initialized")
            return;
        if (method == "notifications/cancelled")
            return;
        // Unknown notifications must not produce a response.
    }

    std::optional<std::string> McpServer::handle_line(std::string_view line) {
        if (line.size() > options_.max_message_bytes) {
            return dump_json(make_error_response(
                Json(nullptr),
                -32600,
                "Invalid Request: message exceeds the " +
                    std::to_string(options_.max_message_bytes) + "-byte limit"
            ));
        }
        if (line.find_first_not_of(" \t\r\n") == std::string_view::npos)
            return std::nullopt;

        const auto parsed = parse_json(line);
        if (!parsed.ok) {
            Json data = Json::object();
            data.set("offset", static_cast<std::uint64_t>(parsed.error.offset));
            return dump_json(make_error_response(
                Json(nullptr),
                -32700,
                "Parse error: " + parsed.error.message,
                &data
            ));
        }
        RpcRequest request;
        if (const auto validation_error =
                validate_rpc_message(parsed.value, request);
            validation_error.has_value()) {
            return *validation_error;
        }
        if (request.id == nullptr) {
            handle_notification(request.method->as_string());
            return std::nullopt;
        }
        try {
            const MethodOutcome outcome =
                dispatch(request.method->as_string(), request.params);
            if (outcome.success)
                return dump_json(make_response(*request.id, outcome.result));
            const Json * error_data =
                outcome.has_error_data ? &outcome.error_data : nullptr;
            return dump_json(make_error_response(
                *request.id,
                outcome.error_code,
                outcome.error_message,
                error_data
            ));
        } catch (const std::exception & exception) {
            return dump_json(make_error_response(
                *request.id,
                -32603,
                std::string("Internal error: ") + exception.what()
            ));
        } catch (...) {
            return dump_json(
                make_error_response(*request.id, -32603, "Internal error")
            );
        }
    }

} // namespace texsolve::mcp
