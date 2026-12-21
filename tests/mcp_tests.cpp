#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "common/texsolve.h"

#include "texsolve/mcp/json/codec.hpp"
#include "texsolve/mcp/protocol/server.hpp"
#include "texsolve/mcp/tools/api.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

    int failures = 0;

    void expect(bool condition, const std::string & what) {
        if (condition)
            return;
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }

    texsolve::mcp::Json rpc(
        texsolve::mcp::Json id,
        std::string method,
        texsolve::mcp::Json params = texsolve::mcp::Json::object()
    ) {
        texsolve::mcp::Json request = texsolve::mcp::Json::object();
        request.set("jsonrpc", "2.0");
        request.set("id", std::move(id));
        request.set("method", std::move(method));
        request.set("params", std::move(params));
        return request;
    }

    texsolve::mcp::Json send(
        texsolve::mcp::McpServer & server,
        const texsolve::mcp::Json & request
    ) {
        const std::string line = texsolve::mcp::dump_json(request);
        const auto response = server.handle_line(line);
        if (!response.has_value()) {
            expect(
                false,
                "expected a JSON-RPC response for " + line.substr(0, 80)
            );
            return texsolve::mcp::Json::object();
        }
        const auto parsed = texsolve::mcp::parse_json(*response);
        expect(parsed.ok, "response must be valid JSON: " + *response);
        if (!parsed.ok)
            return texsolve::mcp::Json::object();
        return parsed.value;
    }

    const texsolve::mcp::Json * result_of(
        const texsolve::mcp::Json & response
    ) {
        return response.find("result");
    }

    const texsolve::mcp::Json * error_of(const texsolve::mcp::Json & response) {
        return response.find("error");
    }

    std::int64_t error_code(const texsolve::mcp::Json & response) {
        const auto * error = error_of(response);
        if (error == nullptr)
            return 0;
        const auto * code = error->find("code");
        if (code == nullptr || !code->is_number())
            return 0;
        return static_cast<std::int64_t>(code->as_number());
    }

    texsolve::mcp::Json call_tool(
        texsolve::mcp::McpServer & server,
        std::string name,
        texsolve::mcp::Json arguments,
        std::int64_t id = 10
    ) {
        texsolve::mcp::Json params = texsolve::mcp::Json::object();
        params.set("name", std::move(name));
        params.set("arguments", std::move(arguments));
        return send(
            server,
            rpc(texsolve::mcp::Json(id), "tools/call", std::move(params))
        );
    }

    const texsolve::mcp::Json * tool_result(
        const texsolve::mcp::Json & response
    ) {
        return result_of(response);
    }

    std::string first_text(const texsolve::mcp::Json & response) {
        const auto * result = result_of(response);
        if (result == nullptr)
            return {};
        const auto * content = result->find("content");
        if (content == nullptr || !content->is_array() ||
            content->items().empty())
            return {};
        const auto * text = content->items().front().find("text");
        return text != nullptr && text->is_string() ? text->as_string()
                                                    : std::string{};
    }

    const texsolve::mcp::Json * structured(
        const texsolve::mcp::Json & response
    ) {
        const auto * result = result_of(response);
        return result == nullptr ? nullptr : result->find("structuredContent");
    }

    std::string metadata_precision(const texsolve::mcp::Json & payload) {
        const auto * metadata = payload.find("metadata");
        if (metadata == nullptr)
            return {};
        const auto * children = metadata->find("children");
        if (children == nullptr || !children->is_array())
            return {};
        for (const auto & child : children->items()) {
            const auto * name = child.find("name");
            const auto * exact = child.find("exactLatex");
            if (name != nullptr && name->is_string() &&
                name->as_string() == "precision_digits" && exact != nullptr &&
                exact->is_string())
                return exact->as_string();
        }
        return {};
    }

    bool is_tool_error(const texsolve::mcp::Json & response) {
        const auto * result = result_of(response);
        if (result == nullptr)
            return false;
        const auto * flag = result->find("isError");
        return flag != nullptr && flag->is_boolean() && flag->as_boolean();
    }

    std::string engine_exact(
        std::int32_t operation,
        const std::string & latex,
        std::uint32_t precision = 0
    ) {
        texsolve_context * context = nullptr;
        if (texsolve_context_create(&context) != TEXSOLVE_STATUS_OK)
            return "<context failed>";
        texsolve_request request{};
        request.struct_size = sizeof(request);
        request.abi_version = TEXSOLVE_ABI_VERSION;
        request.operation = operation;
        request.precision_digits = precision;
        request.latex = {latex.data(), latex.size()};
        texsolve_result * result = nullptr;
        texsolve_execute(context, &request, &result);
        std::string exact;
        if (result != nullptr) {
            const auto view = texsolve_result_exact_latex(result);
            if (view.data != nullptr)
                exact.assign(view.data, view.size);
        }
        texsolve_result_destroy(result);
        texsolve_context_destroy(context);
        return exact;
    }

    void test_initialize(texsolve::mcp::McpServer & server) {
        texsolve::mcp::Json params = texsolve::mcp::Json::object();
        params.set("protocolVersion", "2025-11-25");
        params.set("capabilities", texsolve::mcp::Json::object());
        texsolve::mcp::Json client = texsolve::mcp::Json::object();
        client.set("name", "texsolve-tests");
        client.set("version", "1.1.0");
        params.set("clientInfo", std::move(client));

        const auto response = send(
            server,
            rpc(texsolve::mcp::Json(1), "initialize", std::move(params))
        );
        const auto * result = result_of(response);
        expect(result != nullptr, "initialize returns a result");
        if (result == nullptr)
            return;
        const auto * version = result->find("protocolVersion");
        expect(
            version != nullptr && version->is_string() &&
                version->as_string() == "2025-11-25",
            "initialize negotiates 2025-11-25"
        );
        const auto * capabilities = result->find("capabilities");
        expect(
            capabilities != nullptr && capabilities->is_object(),
            "initialize returns capabilities"
        );
        if (capabilities != nullptr) {
            expect(
                capabilities->find("tools") != nullptr,
                "tools capability is present"
            );
            expect(
                capabilities->find("resources") != nullptr,
                "resources capability is present"
            );
            expect(
                capabilities->find("prompts") != nullptr,
                "prompts capability is present"
            );
            const auto * tools = capabilities->find("tools");
            expect(
                tools != nullptr && tools->find("listChanged") == nullptr,
                "tools must not advertise listChanged"
            );
            const auto * resources = capabilities->find("resources");
            expect(
                resources != nullptr && resources->find("subscribe") == nullptr,
                "resources must not advertise subscribe"
            );
            expect(
                resources != nullptr &&
                    resources->find("listChanged") == nullptr,
                "resources must not advertise listChanged"
            );
        }
        const auto * server_info = result->find("serverInfo");
        expect(
            server_info != nullptr && server_info->find("name") != nullptr &&
                server_info->find("name")->as_string() == "texsolve-mcp",
            "serverInfo.name is texsolve-mcp"
        );
        expect(
            result->find("instructions") != nullptr,
            "initialize returns instructions"
        );

        texsolve::mcp::Json old_params = texsolve::mcp::Json::object();
        old_params.set("protocolVersion", "2024-11-05");
        old_params.set("capabilities", texsolve::mcp::Json::object());
        old_params.set("clientInfo", texsolve::mcp::Json::object());
        const auto fallback = send(
            server,
            rpc(texsolve::mcp::Json(2), "initialize", std::move(old_params))
        );
        const auto * fallback_result = result_of(fallback);
        expect(
            fallback_result != nullptr &&
                fallback_result->find("protocolVersion") != nullptr &&
                fallback_result->find("protocolVersion")->as_string() ==
                    "2025-11-25",
            "unsupported requested version falls back to the newest supported "
            "version"
        );

        expect(
            !server
                 .handle_line(
                     R"({"jsonrpc":"2.0","method":"notifications/initialized"})"
                 )
                 .has_value(),
            "notifications/initialized produces no response"
        );
        expect(
            !server
                 .handle_line(
                     R"({"jsonrpc":"2.0","method":"notifications/unknown"})"
                 )
                 .has_value(),
            "unknown notification produces no response"
        );
    }

    void test_ping(texsolve::mcp::McpServer & server) {
        const auto response =
            send(server, rpc(texsolve::mcp::Json("ping-1"), "ping"));
        const auto * result = result_of(response);
        expect(
            result != nullptr && result->is_object(),
            "ping returns an empty object result"
        );
        const auto * id = response.find("id");
        expect(
            id != nullptr && id->is_string() && id->as_string() == "ping-1",
            "ping response echoes a string id"
        );
    }

    void test_tools_list(texsolve::mcp::McpServer & server) {
        const auto response =
            send(server, rpc(texsolve::mcp::Json(3), "tools/list"));
        const auto * result = result_of(response);
        expect(result != nullptr, "tools/list returns a result");
        if (result == nullptr)
            return;
        const auto * tools = result->find("tools");
        expect(
            tools != nullptr && tools->is_array(),
            "tools/list returns a tools array"
        );
        if (tools == nullptr)
            return;
        expect(
            tools->items().size() == 15,
            "tools/list contains the 15 implemented tools"
        );
        std::vector<std::string> names;
        for (const auto & tool : tools->items()) {
            const auto * name = tool.find("name");
            const auto * description = tool.find("description");
            const auto * input = tool.find("inputSchema");
            const auto * output = tool.find("outputSchema");
            expect(
                name != nullptr && name->is_string() &&
                    !name->as_string().empty(),
                "every tool has a name"
            );
            expect(
                description != nullptr && description->is_string() &&
                    description->as_string().size() > 20,
                "every tool has a descriptive description"
            );
            expect(
                input != nullptr && input->is_object(),
                "every tool has an inputSchema object"
            );
            expect(
                output != nullptr && output->is_object(),
                "every tool has an outputSchema object"
            );
            if (input != nullptr) {
                const auto * type = input->find("type");
                expect(
                    type != nullptr && type->as_string() == "object",
                    "inputSchema is an object schema"
                );
                const auto * required = input->find("required");
                expect(
                    required != nullptr && required->is_array(),
                    "inputSchema declares required arguments"
                );
            }
            if (name != nullptr && name->is_string()) {
                for (const auto & other : names) {
                    expect(other != name->as_string(), "tool names are unique");
                }
                names.push_back(name->as_string());
            }
        }

        const texsolve::mcp::ToolDefinition * context_tool =
            texsolve::mcp::find_tool("texsolve_context");
        expect(context_tool != nullptr, "texsolve_context is registered");
        const texsolve::mcp::ToolDefinition * define_tool =
            texsolve::mcp::find_tool("texsolve_define");
        expect(define_tool != nullptr, "texsolve_define is registered");
        if (define_tool != nullptr) {
            const auto * required = define_tool->input_schema.find("required");
            bool has_context = false;
            if (required != nullptr) {
                for (const auto & item : required->items()) {
                    if (item.is_string() && item.as_string() == "context_id")
                        has_context = true;
                }
            }
            expect(has_context, "texsolve_define requires context_id");
        }
        const texsolve::mcp::ToolDefinition * optimize =
            texsolve::mcp::find_tool("texsolve_optimize");
        expect(optimize != nullptr, "texsolve_optimize is registered");
        if (optimize != nullptr) {
            const auto * properties = optimize->input_schema.find("properties");
            expect(
                properties != nullptr &&
                    properties->find("bindings") != nullptr,
                "texsolve_optimize declares bindings"
            );
            expect(
                properties != nullptr &&
                    properties->find("residuals") != nullptr,
                "texsolve_optimize declares residuals"
            );
            expect(
                properties != nullptr &&
                    properties->find("optimization_kind") != nullptr,
                "texsolve_optimize declares optimization_kind"
            );
        }
    }

    void test_calculations(texsolve::mcp::McpServer & server) {
        struct Case {
                const char * tool;
                const char * expression;
                std::int32_t operation;
                const char * expected_exact;
                bool compare_with_abi = true;
        };
        const Case cases[] = {
            {"texsolve_evaluate",
             "\\frac{1}{3}+\\frac{1}{6}", TEXSOLVE_OPERATION_EVALUATE,
             "\\frac{1}{2}"},
            {"texsolve_simplify",
             "\\frac{x^2-1}{x-1}", TEXSOLVE_OPERATION_SIMPLIFY,
             nullptr},
            {"texsolve_expand", "(x+1)^3", TEXSOLVE_OPERATION_EXPAND, nullptr},
            {"texsolve_factor",
             "x^2-1", TEXSOLVE_OPERATION_FACTOR,
             nullptr, false},
            {"texsolve_solve", "x^2-1=0", TEXSOLVE_OPERATION_SOLVE, nullptr},
            {"texsolve_differentiate",
             "\\frac{d}{dx}{x^3}", TEXSOLVE_OPERATION_DIFFERENTIATE,
             nullptr},
            {"texsolve_integrate",
             "\\int_{0}^{1}x^2\\,dx", TEXSOLVE_OPERATION_INTEGRATE,
             "\\frac{1}{3}"},
            {"texsolve_limit",
             "\\lim_{x\\to 0}\\frac{\\sin{x}}{x}", TEXSOLVE_OPERATION_LIMIT,
             "1"},
            {"texsolve_sum", "\\sum_{k=1}^{10}k", TEXSOLVE_OPERATION_SUM, "55"},
            {"texsolve_product",
             "\\prod_{k=1}^{5}k", TEXSOLVE_OPERATION_PRODUCT,
             "120"},
            {"texsolve_linear_algebra",
             "\\det\\begin{pmatrix}1&2\\\\3&4\\end{pmatrix}", TEXSOLVE_OPERATION_LINEAR_ALGEBRA,
             "-2"},
            {"texsolve_evaluate",
             "(\\sqrt{2})^2", TEXSOLVE_OPERATION_EVALUATE,
             "2"},
            {"texsolve_integrate",
             "\\int e^x \\,dx", TEXSOLVE_OPERATION_INTEGRATE,
             "e^{x}"},
        };

        for (const auto & item : cases) {
            texsolve::mcp::Json arguments = texsolve::mcp::Json::object();
            arguments.set("expression", item.expression);
            arguments.set("precision", 20);
            const auto response =
                call_tool(server, item.tool, std::move(arguments));
            const auto * result = tool_result(response);
            expect(
                result != nullptr,
                std::string(item.tool) + " returns a result"
            );
            if (result == nullptr)
                continue;
            expect(
                !is_tool_error(response),
                std::string(item.tool) + " succeeds for " + item.expression +
                    ": " + first_text(response)
            );
            const auto * payload = structured(response);
            expect(
                payload != nullptr,
                std::string(item.tool) + " returns structuredContent"
            );
            if (payload == nullptr)
                continue;
            const auto * exact = payload->find("exactLatex");
            const std::string engine =
                engine_exact(item.operation, item.expression, 20);
            if (item.compare_with_abi && !engine.empty()) {
                expect(
                    exact != nullptr && exact->is_string(),
                    std::string(item.tool) + " returns exactLatex"
                );
                if (exact != nullptr && exact->is_string()) {
                    expect(
                        exact->as_string() == engine,
                        std::string(item.tool) +
                            " exact result matches the C ABI (engine='" +
                            engine + "', tool='" + exact->as_string() + "')"
                    );
                }
            }
            if (item.expected_exact != nullptr) {
                expect(
                    exact != nullptr && exact->is_string() &&
                        exact->as_string() == item.expected_exact,
                    std::string(item.tool) + " returns the expected exact value"
                );
            }
            expect(
                first_text(response).find("kind:") != std::string::npos,
                std::string(item.tool) + " text includes result metadata"
            );
        }

        texsolve::mcp::Json optimize = texsolve::mcp::Json::object();
        optimize.set("expression", "\\min_{x}{(x-1)^2}");
        texsolve::mcp::Json bindings = texsolve::mcp::Json::object();
        bindings.set("x", "0");
        optimize.set("bindings", std::move(bindings));
        optimize.set("precision", 20);
        auto response =
            call_tool(server, "texsolve_optimize", std::move(optimize), 11);
        expect(
            !is_tool_error(response),
            "optimization succeeds: " + first_text(response)
        );
        const auto * optimum = structured(response);
        expect(
            optimum != nullptr && optimum->find("kind") != nullptr &&
                optimum->find("kind")->as_string() == "optimum",
            "optimization returns an optimum result"
        );
        expect(
            optimum != nullptr && metadata_precision(*optimum) == "20",
            "optimization reports the requested precision"
        );

        texsolve::mcp::Json ode = texsolve::mcp::Json::object();
        ode.set("expression", "\\frac{dy}{dt}=y,\\;y(0)=1,\\;t\\in[0,1]");
        ode.set("precision", 20);
        response = call_tool(server, "texsolve_ode", std::move(ode), 12);
        expect(
            !is_tool_error(response),
            "ODE IVP succeeds: " + first_text(response)
        );
        const auto * trajectory = structured(response);
        expect(
            trajectory != nullptr && trajectory->find("kind") != nullptr &&
                trajectory->find("kind")->as_string() == "trajectory",
            "ODE returns a trajectory result"
        );
        expect(
            trajectory != nullptr && metadata_precision(*trajectory) == "20",
            "ODE reports the requested precision"
        );

        texsolve::mcp::Json infeasible = texsolve::mcp::Json::object();
        infeasible.set("expression", "\\min_{x}{x^2},\\;x\\ge 1,\\;x\\le 0");
        texsolve::mcp::Json infeasible_bindings = texsolve::mcp::Json::object();
        infeasible_bindings.set("x", "1");
        infeasible.set("bindings", std::move(infeasible_bindings));
        response =
            call_tool(server, "texsolve_optimize", std::move(infeasible), 13);
        expect(
            is_tool_error(response),
            "infeasible optimization is not reported as converged"
        );
        expect(
            first_text(response).find("NOT_CONVERGED") != std::string::npos,
            "infeasible optimization reports non-convergence"
        );
    }

    void test_tool_validation(texsolve::mcp::McpServer & server) {
        texsolve::mcp::Json arguments = texsolve::mcp::Json::object();
        arguments.set("expression", "x^2+1");
        arguments.set("precision", 5000);
        auto response =
            call_tool(server, "texsolve_simplify", std::move(arguments));
        expect(
            is_tool_error(response),
            "precision above the MCP limit is a tool error"
        );
        expect(
            first_text(response).find("between 1 and 1000") !=
                std::string::npos,
            "precision error explains the allowed range"
        );

        texsolve::mcp::Json unknown = texsolve::mcp::Json::object();
        unknown.set("expression", "x");
        unknown.set("bogus", "value");
        response = call_tool(server, "texsolve_simplify", std::move(unknown));
        expect(is_tool_error(response), "unknown arguments are rejected");

        texsolve::mcp::Json meta = texsolve::mcp::Json::object();
        meta.set("expression", "x");
        meta.set("_meta", texsolve::mcp::Json::object());
        response = call_tool(server, "texsolve_simplify", std::move(meta));
        expect(
            is_tool_error(response),
            "undeclared _meta argument is rejected"
        );

        texsolve::mcp::Json optimize = texsolve::mcp::Json::object();
        optimize.set("expression", R"(\min_{x}{x^2})");
        response = call_tool(server, "texsolve_optimize", std::move(optimize));
        expect(
            is_tool_error(response) &&
                first_text(response).find("bindings") != std::string::npos,
            "optimize requires bindings"
        );

        texsolve::mcp::Json bad_lower = texsolve::mcp::Json::object();
        bad_lower.set("expression", R"(\min_{x}{x^2})");
        texsolve::mcp::Json bad_lower_bindings = texsolve::mcp::Json::object();
        texsolve::mcp::Json bad_lower_binding = texsolve::mcp::Json::object();
        bad_lower_binding.set("value", "0");
        bad_lower_binding.set("lower", 42);
        bad_lower_bindings.set("x", std::move(bad_lower_binding));
        bad_lower.set("bindings", std::move(bad_lower_bindings));
        response = call_tool(server, "texsolve_optimize", std::move(bad_lower));
        expect(
            is_tool_error(response) &&
                first_text(response).find("lower") != std::string::npos,
            "non-string binding lower bound is rejected"
        );

        texsolve::mcp::Json empty_lower = texsolve::mcp::Json::object();
        empty_lower.set("expression", R"(\min_{x}{x^2})");
        texsolve::mcp::Json empty_bindings = texsolve::mcp::Json::object();
        texsolve::mcp::Json empty_binding = texsolve::mcp::Json::object();
        empty_binding.set("value", "0");
        empty_binding.set("lower", "");
        empty_bindings.set("x", std::move(empty_binding));
        empty_lower.set("bindings", std::move(empty_bindings));
        response =
            call_tool(server, "texsolve_optimize", std::move(empty_lower));
        expect(
            is_tool_error(response) &&
                first_text(response).find("lower") != std::string::npos,
            "empty binding lower bound is rejected"
        );

        texsolve::mcp::Json unknown_binding_field =
            texsolve::mcp::Json::object();
        unknown_binding_field.set("expression", R"(\min_{x}{x^2})");
        texsolve::mcp::Json unknown_field_bindings =
            texsolve::mcp::Json::object();
        texsolve::mcp::Json unknown_field_binding =
            texsolve::mcp::Json::object();
        unknown_field_binding.set("value", "0");
        unknown_field_binding.set("bogus", "1");
        unknown_field_bindings.set("x", std::move(unknown_field_binding));
        unknown_binding_field.set(
            "bindings",
            std::move(unknown_field_bindings)
        );
        response = call_tool(
            server,
            "texsolve_optimize",
            std::move(unknown_binding_field)
        );
        expect(
            is_tool_error(response) &&
                first_text(response).find("unknown binding field") !=
                    std::string::npos,
            "nested unknown binding fields are rejected"
        );

        texsolve::mcp::Json malformed = texsolve::mcp::Json::object();
        malformed.set("expression", "\\frac{1}{");
        response = call_tool(server, "texsolve_simplify", std::move(malformed));
        expect(is_tool_error(response), "parse errors become tool errors");
        expect(
            first_text(response).find("PARSE_ERROR") != std::string::npos ||
                first_text(response).find("invalid") != std::string::npos,
            "parse error text reports the failure"
        );

        texsolve::mcp::Json string_arguments("not an object");
        response =
            call_tool(server, "texsolve_simplify", std::move(string_arguments));
        expect(
            error_code(response) == -32602,
            "non-object arguments are a protocol error"
        );

        texsolve::mcp::Json wrong_type = texsolve::mcp::Json::object();
        wrong_type.set("expression", 42);
        response =
            call_tool(server, "texsolve_evaluate", std::move(wrong_type));
        expect(
            is_tool_error(response),
            "non-string expression is a tool error"
        );

        texsolve::mcp::Json solve_arguments = texsolve::mcp::Json::object();
        solve_arguments.set("expression", "x^2-1=0");
        solve_arguments.set("bindings", texsolve::mcp::Json::object());
        response =
            call_tool(server, "texsolve_solve", std::move(solve_arguments));
        expect(
            !is_tool_error(response),
            "solve accepts an optional empty bindings object"
        );

        texsolve::mcp::Json missing_context = texsolve::mcp::Json::object();
        missing_context.set("expression", "a:=1");
        response =
            call_tool(server, "texsolve_define", std::move(missing_context));
        expect(is_tool_error(response), "texsolve_define requires context_id");
        expect(
            first_text(response).find("context_id") != std::string::npos,
            "texsolve_define missing context_id error names the argument"
        );

        texsolve::mcp::Json empty_context = texsolve::mcp::Json::object();
        empty_context.set("action", "create");
        empty_context.set("context_id", "");
        response =
            call_tool(server, "texsolve_context", std::move(empty_context), 70);
        expect(
            is_tool_error(response) &&
                first_text(response).find("invalid context_id") !=
                    std::string::npos,
            "empty context_id on create is rejected"
        );

        texsolve::mcp::ServerOptions small_options;
        small_options.max_message_bytes = 16;
        texsolve::mcp::McpServer small_server(small_options);
        const auto oversized = small_server.handle_line(std::string(32, 'x'));
        expect(oversized.has_value(), "handle_line rejects oversized messages");
        if (oversized.has_value()) {
            const auto parsed = texsolve::mcp::parse_json(*oversized);
            expect(
                parsed.ok && error_code(parsed.value) == -32600,
                "handle_line oversized message returns -32600"
            );
        }
    }

    void test_contexts(texsolve::mcp::McpServer & server) {
        texsolve::mcp::Json create = texsolve::mcp::Json::object();
        create.set("action", "create");
        create.set("context_id", "fx");
        create.set("precision", 25);
        auto response =
            call_tool(server, "texsolve_context", std::move(create), 20);
        const auto * payload = structured(response);
        expect(payload != nullptr, "context create returns structuredContent");
        if (payload == nullptr)
            return;
        const auto * id = payload->find("contextId");
        expect(
            id != nullptr && id->is_string(),
            "context create returns an id"
        );
        if (id == nullptr)
            return;
        const std::string context_id = id->as_string();
        expect(context_id == "fx", "context create honors a client-chosen id");

        texsolve::mcp::Json duplicate = texsolve::mcp::Json::object();
        duplicate.set("action", "create");
        duplicate.set("context_id", "fx");
        response =
            call_tool(server, "texsolve_context", std::move(duplicate), 32);
        expect(is_tool_error(response), "duplicate context ids are rejected");
        expect(
            first_text(response).find("already exists") != std::string::npos,
            "duplicate id error is readable"
        );

        texsolve::mcp::Json define = texsolve::mcp::Json::object();
        define.set("expression", "a:=10");
        define.set("context_id", context_id);
        response = call_tool(server, "texsolve_define", std::move(define), 21);
        expect(
            !is_tool_error(response),
            "define succeeds in a persistent context: " + first_text(response)
        );

        texsolve::mcp::Json evaluate = texsolve::mcp::Json::object();
        evaluate.set("expression", "a+5");
        evaluate.set("context_id", context_id);
        response =
            call_tool(server, "texsolve_evaluate", std::move(evaluate), 22);
        expect(
            !is_tool_error(response),
            "defined variable is visible in the same context"
        );
        const auto * value = structured(response);
        expect(
            value != nullptr && value->find("exactLatex") != nullptr &&
                value->find("exactLatex")->as_string() == "15",
            "context evaluation returns 15"
        );

        texsolve::mcp::Json isolated_create = texsolve::mcp::Json::object();
        isolated_create.set("action", "create");
        response = call_tool(
            server,
            "texsolve_context",
            std::move(isolated_create),
            23
        );
        const auto * isolated_payload = structured(response);
        expect(
            isolated_payload != nullptr &&
                isolated_payload->find("contextId") != nullptr,
            "second context is created"
        );
        if (isolated_payload == nullptr)
            return;
        const std::string isolated_id =
            isolated_payload->find("contextId")->as_string();

        texsolve::mcp::Json isolated_eval = texsolve::mcp::Json::object();
        isolated_eval.set("expression", "a+5");
        isolated_eval.set("context_id", isolated_id);
        response = call_tool(
            server,
            "texsolve_evaluate",
            std::move(isolated_eval),
            24
        );
        const auto * isolated_value = structured(response);
        expect(
            isolated_value != nullptr &&
                isolated_value->find("exactLatex") != nullptr &&
                isolated_value->find("exactLatex")->as_string() != "15",
            "a definition is invisible in another context"
        );

        texsolve::mcp::Json stateless_eval = texsolve::mcp::Json::object();
        stateless_eval.set("expression", "a+5");
        response = call_tool(
            server,
            "texsolve_evaluate",
            std::move(stateless_eval),
            25
        );
        const auto * stateless_value = structured(response);
        expect(
            stateless_value != nullptr &&
                stateless_value->find("exactLatex") != nullptr &&
                stateless_value->find("exactLatex")->as_string() != "15",
            "a definition is invisible to stateless calls"
        );

        texsolve::mcp::Json reset = texsolve::mcp::Json::object();
        reset.set("action", "reset");
        reset.set("context_id", context_id);
        response = call_tool(server, "texsolve_context", std::move(reset), 26);
        expect(!is_tool_error(response), "context reset succeeds");
        texsolve::mcp::Json after_reset = texsolve::mcp::Json::object();
        after_reset.set("expression", "a+5");
        after_reset.set("context_id", context_id);
        response =
            call_tool(server, "texsolve_evaluate", std::move(after_reset), 27);
        const auto * reset_value = structured(response);
        expect(
            reset_value != nullptr &&
                reset_value->find("exactLatex") != nullptr &&
                reset_value->find("exactLatex")->as_string() != "15",
            "reset clears definitions"
        );

        texsolve::mcp::Json destroy = texsolve::mcp::Json::object();
        destroy.set("action", "destroy");
        destroy.set("context_id", context_id);
        response =
            call_tool(server, "texsolve_context", std::move(destroy), 28);
        expect(!is_tool_error(response), "context destroy succeeds");
        texsolve::mcp::Json destroy_again = texsolve::mcp::Json::object();
        destroy_again.set("action", "destroy");
        destroy_again.set("context_id", context_id);
        response =
            call_tool(server, "texsolve_context", std::move(destroy_again), 29);
        expect(
            is_tool_error(response),
            "destroying a missing context is a tool error"
        );

        texsolve::mcp::Json list = texsolve::mcp::Json::object();
        list.set("action", "list");
        response = call_tool(server, "texsolve_context", std::move(list), 30);
        const auto * list_payload = structured(response);
        expect(
            list_payload != nullptr &&
                list_payload->find("contexts") != nullptr,
            "context list returns the live ids"
        );

        texsolve::mcp::Json invalid_id = texsolve::mcp::Json::object();
        invalid_id.set("expression", "1+1");
        invalid_id.set("context_id", "../escape");
        response =
            call_tool(server, "texsolve_evaluate", std::move(invalid_id), 31);
        expect(is_tool_error(response), "malformed context ids are rejected");
    }

    void test_context_limit() {
        texsolve::mcp::ServerOptions options;
        options.max_contexts = 2;
        texsolve::mcp::McpServer server(options);
        for (int index = 0; index < 2; ++index) {
            texsolve::mcp::Json create = texsolve::mcp::Json::object();
            create.set("action", "create");
            const auto response = call_tool(
                server,
                "texsolve_context",
                std::move(create),
                40 + index
            );
            expect(
                !is_tool_error(response),
                "context within the limit is created"
            );
        }
        texsolve::mcp::Json create = texsolve::mcp::Json::object();
        create.set("action", "create");
        const auto response =
            call_tool(server, "texsolve_context", std::move(create), 42);
        expect(
            is_tool_error(response),
            "context creation fails at the configured limit"
        );
        expect(
            first_text(response).find("context limit reached") !=
                std::string::npos,
            "limit error is readable"
        );
    }

    void test_resources(texsolve::mcp::McpServer & server) {
        const auto list =
            send(server, rpc(texsolve::mcp::Json(50), "resources/list"));
        const auto * result = result_of(list);
        expect(result != nullptr, "resources/list returns a result");
        if (result == nullptr)
            return;
        const auto * resources = result->find("resources");
        expect(
            resources != nullptr && resources->is_array() &&
                resources->items().size() == 6,
            "resources/list returns six resources"
        );
        if (resources == nullptr)
            return;
        for (const auto & resource : resources->items()) {
            expect(
                resource.find("uri") != nullptr &&
                    resource.find("name") != nullptr &&
                    resource.find("mimeType") != nullptr,
                "every resource declares uri, name, and mimeType"
            );
        }

        texsolve::mcp::Json params = texsolve::mcp::Json::object();
        params.set("uri", "texsolve://docs/latex-syntax");
        auto read = send(
            server,
            rpc(texsolve::mcp::Json(51), "resources/read", std::move(params))
        );
        const auto * read_result = result_of(read);
        expect(read_result != nullptr, "resources/read returns a result");
        if (read_result != nullptr) {
            const auto * contents = read_result->find("contents");
            expect(
                contents != nullptr && contents->is_array() &&
                    !contents->items().empty(),
                "resources/read returns contents"
            );
            if (contents != nullptr && !contents->items().empty()) {
                const auto * text = contents->items().front().find("text");
                expect(
                    text != nullptr && text->is_string() &&
                        text->as_string().find("# LaTeX input subset") !=
                            std::string::npos,
                    "latex-syntax resource has the expected body"
                );
            }
        }

        texsolve::mcp::Json missing = texsolve::mcp::Json::object();
        missing.set("uri", "texsolve://docs/missing");
        read = send(
            server,
            rpc(texsolve::mcp::Json(52), "resources/read", std::move(missing))
        );
        expect(error_code(read) == -32002, "unknown resources return -32002");
        const auto * error = error_of(read);
        expect(
            error != nullptr && error->find("data") != nullptr,
            "resource error includes the requested uri"
        );
    }

    void test_prompts(texsolve::mcp::McpServer & server) {
        const auto list =
            send(server, rpc(texsolve::mcp::Json(60), "prompts/list"));
        const auto * result = result_of(list);
        expect(result != nullptr, "prompts/list returns a result");
        if (result == nullptr)
            return;
        const auto * prompts = result->find("prompts");
        expect(
            prompts != nullptr && prompts->is_array() &&
                prompts->items().size() == 3,
            "prompts/list returns three prompts"
        );

        texsolve::mcp::Json params = texsolve::mcp::Json::object();
        params.set("name", "texsolve_simplify_expression");
        texsolve::mcp::Json arguments = texsolve::mcp::Json::object();
        arguments.set("expression", "\\frac{x^2-1}{x-1}");
        arguments.set("goal", "最简形式");
        params.set("arguments", std::move(arguments));
        auto response = send(
            server,
            rpc(texsolve::mcp::Json(61), "prompts/get", std::move(params))
        );
        const auto * get_result = result_of(response);
        expect(get_result != nullptr, "prompts/get returns a result");
        if (get_result != nullptr) {
            const auto * messages = get_result->find("messages");
            expect(
                messages != nullptr && !messages->items().empty(),
                "prompt has messages"
            );
            if (messages != nullptr && !messages->items().empty()) {
                const auto & message = messages->items().front();
                const auto * role = message.find("role");
                const auto * content = message.find("content");
                expect(
                    role != nullptr && role->as_string() == "user",
                    "prompt message role is user"
                );
                expect(
                    content != nullptr && content->find("type") != nullptr &&
                        content->find("text") != nullptr,
                    "prompt content is a text block"
                );
                if (content != nullptr && content->find("text") != nullptr) {
                    const std::string & text =
                        content->find("text")->as_string();
                    expect(
                        text.find("texsolve_simplify") != std::string::npos,
                        "prompt text names the tool"
                    );
                    expect(
                        text.find("\\frac{x^2-1}{x-1}") != std::string::npos,
                        "prompt text inserts the expression"
                    );
                    expect(
                        text.find("最简形式") != std::string::npos,
                        "prompt text preserves non-ASCII arguments"
                    );
                }
            }
        }

        texsolve::mcp::Json missing = texsolve::mcp::Json::object();
        missing.set("name", "texsolve_simplify_expression");
        missing.set("arguments", texsolve::mcp::Json::object());
        response = send(
            server,
            rpc(texsolve::mcp::Json(62), "prompts/get", std::move(missing))
        );
        expect(
            error_code(response) == -32602,
            "missing required prompt arguments return -32602"
        );

        texsolve::mcp::Json unknown = texsolve::mcp::Json::object();
        unknown.set("name", "does_not_exist");
        response = send(
            server,
            rpc(texsolve::mcp::Json(63), "prompts/get", std::move(unknown))
        );
        expect(error_code(response) == -32602, "unknown prompts return -32602");
    }

    void test_protocol_errors(texsolve::mcp::McpServer & server) {
        auto response = server.handle_line("{not json");
        expect(response.has_value(), "invalid JSON produces a response");
        if (response.has_value()) {
            const auto parsed = texsolve::mcp::parse_json(*response);
            expect(
                parsed.ok && error_code(parsed.value) == -32700,
                "invalid JSON returns -32700"
            );
        }

        response = server.handle_line("[]");
        expect(response.has_value(), "non-object messages produce a response");
        if (response.has_value()) {
            const auto parsed = texsolve::mcp::parse_json(*response);
            expect(
                parsed.ok && error_code(parsed.value) == -32600,
                "non-object messages return -32600"
            );
        }

        texsolve::mcp::Json unknown = texsolve::mcp::Json::object();
        unknown.set("jsonrpc", "2.0");
        unknown.set("id", 70);
        unknown.set("method", "no/such/method");
        response = server.handle_line(texsolve::mcp::dump_json(unknown));
        expect(response.has_value(), "unknown methods produce a response");
        if (response.has_value()) {
            const auto parsed = texsolve::mcp::parse_json(*response);
            expect(
                parsed.ok && error_code(parsed.value) == -32601,
                "unknown methods return -32601"
            );
            const auto * id = parsed.ok ? parsed.value.find("id") : nullptr;
            expect(
                id != nullptr && id->number_text() == "70",
                "error response preserves the id"
            );
        }

        texsolve::mcp::Json missing_name = texsolve::mcp::Json::object();
        missing_name.set("jsonrpc", "2.0");
        missing_name.set("id", 71);
        missing_name.set("method", "tools/call");
        missing_name.set("params", texsolve::mcp::Json::object());
        response = server.handle_line(texsolve::mcp::dump_json(missing_name));
        if (response.has_value()) {
            const auto parsed = texsolve::mcp::parse_json(*response);
            expect(
                parsed.ok && error_code(parsed.value) == -32602,
                "missing tool name returns -32602"
            );
        }

        texsolve::mcp::Json unknown_tool = texsolve::mcp::Json::object();
        unknown_tool.set("jsonrpc", "2.0");
        unknown_tool.set("id", 72);
        unknown_tool.set("method", "tools/call");
        texsolve::mcp::Json params = texsolve::mcp::Json::object();
        params.set("name", "not_a_tool");
        params.set("arguments", texsolve::mcp::Json::object());
        unknown_tool.set("params", std::move(params));
        response = server.handle_line(texsolve::mcp::dump_json(unknown_tool));
        if (response.has_value()) {
            const auto parsed = texsolve::mcp::parse_json(*response);
            expect(
                parsed.ok && error_code(parsed.value) == -32602,
                "unknown tools return -32602"
            );
        }

        texsolve::mcp::Json bad_id = texsolve::mcp::Json::object();
        bad_id.set("jsonrpc", "2.0");
        bad_id.set("id", nullptr);
        bad_id.set("method", "ping");
        response = server.handle_line(texsolve::mcp::dump_json(bad_id));
        if (response.has_value()) {
            const auto parsed = texsolve::mcp::parse_json(*response);
            expect(
                parsed.ok && error_code(parsed.value) == -32600,
                "null ids are invalid requests"
            );
        }
    }

    void test_ids_and_continuity(texsolve::mcp::McpServer & server) {
        const auto first = send(server, rpc(texsolve::mcp::Json(7), "ping"));
        expect(
            first.find("id") != nullptr &&
                first.find("id")->number_text() == "7",
            "numeric id 7 is echoed exactly"
        );
        const auto second =
            send(server, rpc(texsolve::mcp::Json("abc"), "ping"));
        expect(
            second.find("id") != nullptr &&
                second.find("id")->as_string() == "abc",
            "string id abc is echoed exactly"
        );
        const auto large = send(
            server,
            rpc(texsolve::mcp::Json::number_with_text(
                    9007199254740993.0,
                    "9007199254740993"
                ),
                "ping")
        );
        expect(
            large.find("id") != nullptr &&
                large.find("id")->number_text() == "9007199254740993",
            "large numeric ids keep their exact spelling"
        );

        std::string expression;
        for (int index = 0; index < 200; ++index) {
            if (!expression.empty())
                expression += "+";
            expression += "1";
        }
        texsolve::mcp::Json arguments = texsolve::mcp::Json::object();
        arguments.set("expression", expression);
        const auto response =
            call_tool(server, "texsolve_evaluate", std::move(arguments), 80);
        const auto * payload = structured(response);
        expect(
            payload != nullptr && payload->find("exactLatex") != nullptr &&
                payload->find("exactLatex")->as_string() == "200",
            "long chained expressions are evaluated"
        );
    }

    void test_json_layer() {
        const auto parsed = texsolve::mcp::parse_json(
            R"({"s":"a\\b\"c\u00e9\u03c0\ud83d\ude00","n":-1.5e2,"a":[true,null],"o":{}})"
        );
        expect(
            parsed.ok,
            "JSON parser accepts escapes, numbers, arrays, and objects"
        );
        if (!parsed.ok)
            return;
        const auto * text = parsed.value.find("s");
        expect(
            text != nullptr &&
                text->as_string().find("\\") != std::string::npos &&
                text->as_string().find("\"") != std::string::npos,
            "JSON parser decodes escaped quotes and backslashes"
        );
        expect(
            text != nullptr && texsolve::mcp::valid_utf8(text->as_string()),
            "decoded string remains valid UTF-8"
        );
        const auto * number = parsed.value.find("n");
        expect(
            number != nullptr && number->number_text() == "-1.5e2",
            "JSON number keeps its original spelling"
        );

        const std::string round_trip = texsolve::mcp::dump_json(parsed.value);
        const auto reparsed = texsolve::mcp::parse_json(round_trip);
        expect(
            reparsed.ok &&
                texsolve::mcp::dump_json(reparsed.value) == round_trip,
            "JSON serialization round-trips deterministically"
        );
        expect(
            round_trip.find('\n') == std::string::npos,
            "serialized JSON contains no embedded newline"
        );

        expect(
            !texsolve::mcp::parse_json("{\"a\":1,\"a\":2}").ok,
            "duplicate object keys are rejected"
        );
        expect(
            !texsolve::mcp::parse_json("\"\\ud800\"").ok,
            "lone high surrogates are rejected"
        );
        expect(
            !texsolve::mcp::parse_json(std::string("\"\xFF\"", 3)).ok,
            "invalid UTF-8 is rejected"
        );
        expect(
            !texsolve::mcp::parse_json("01").ok,
            "numbers with leading zeros are rejected"
        );

        const auto deep_ok = texsolve::mcp::parse_json("[[[1]]]", 3);
        expect(deep_ok.ok, "nesting within the depth limit is accepted");
        const auto deep_fail = texsolve::mcp::parse_json("[[[[1]]]]", 3);
        expect(!deep_fail.ok, "nesting beyond the depth limit is rejected");
    }

#ifdef _WIN32
    struct ProcessResult {
            bool started = false;
            unsigned long exit_code = 0;
            std::string stdout_text;
            std::string stderr_text;
            bool timed_out = false;
    };

    std::wstring wide(const std::string & text);

    /** A stdio server child whose stdin stays open for interactive requests. */
    class InteractiveServer {
        public:
            ~InteractiveServer() {
                if (input_ != nullptr)
                    CloseHandle(input_);
                if (output_ != nullptr)
                    CloseHandle(output_);
                if (process_info_.hProcess != nullptr) {
                    TerminateProcess(process_info_.hProcess, 1);
                    CloseHandle(process_info_.hProcess);
                }
                if (process_info_.hThread != nullptr)
                    CloseHandle(process_info_.hThread);
            }

            bool start(const std::string & executable) {
                SECURITY_ATTRIBUTES attributes{};
                attributes.nLength = sizeof(attributes);
                attributes.bInheritHandle = TRUE;
                HANDLE input_read = nullptr;
                HANDLE output_write = nullptr;
                if (!CreatePipe(&input_read, &input_, &attributes, 0))
                    return false;
                if (!CreatePipe(&output_, &output_write, &attributes, 0)) {
                    CloseHandle(input_read);
                    return false;
                }
                SetHandleInformation(input_, HANDLE_FLAG_INHERIT, 0);
                SetHandleInformation(output_, HANDLE_FLAG_INHERIT, 0);
                HANDLE null_output = CreateFileW(
                    L"NUL",
                    GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE,
                    &attributes,
                    OPEN_EXISTING,
                    0,
                    nullptr
                );
                STARTUPINFOW startup{};
                startup.cb = sizeof(startup);
                startup.dwFlags = STARTF_USESTDHANDLES;
                startup.hStdInput = input_read;
                startup.hStdOutput = output_write;
                startup.hStdError = null_output == INVALID_HANDLE_VALUE
                                        ? output_write
                                        : null_output;
                std::wstring command = L"\"" + wide(executable) + L"\"";
                const BOOL created = CreateProcessW(
                    nullptr,
                    command.data(),
                    nullptr,
                    nullptr,
                    TRUE,
                    0,
                    nullptr,
                    nullptr,
                    &startup,
                    &process_info_
                );
                CloseHandle(input_read);
                CloseHandle(output_write);
                if (null_output != INVALID_HANDLE_VALUE)
                    CloseHandle(null_output);
                return created != 0;
            }

            bool write_line(const std::string & line) {
                std::string message = line + "\n";
                std::size_t written = 0;
                while (written < message.size()) {
                    DWORD chunk = 0;
                    const DWORD remaining = static_cast<DWORD>(
                        std::min<std::size_t>(message.size() - written, 65536)
                    );
                    if (!WriteFile(
                            input_,
                            message.data() + written,
                            remaining,
                            &chunk,
                            nullptr
                        ) ||
                        chunk == 0)
                        return false;
                    written += chunk;
                }
                return true;
            }

            bool read_line(std::string & line, unsigned long timeout_ms) {
                line.clear();
                const ULONGLONG start = GetTickCount64();
                while (GetTickCount64() - start < timeout_ms) {
                    DWORD available = 0;
                    if (!PeekNamedPipe(
                            output_,
                            nullptr,
                            0,
                            nullptr,
                            &available,
                            nullptr
                        ))
                        return false;
                    if (available == 0) {
                        Sleep(10);
                        continue;
                    }
                    char character = 0;
                    DWORD read = 0;
                    if (!ReadFile(output_, &character, 1, &read, nullptr) ||
                        read == 0)
                        return false;
                    if (character == '\n')
                        return true;
                    line.push_back(character);
                }
                return false;
            }

            bool finish(unsigned long & exit_code) {
                if (input_ != nullptr) {
                    CloseHandle(input_);
                    input_ = nullptr;
                }
                if (process_info_.hProcess == nullptr)
                    return false;
                if (WaitForSingleObject(process_info_.hProcess, 30000) !=
                    WAIT_OBJECT_0)
                    return false;
                DWORD code = 0;
                GetExitCodeProcess(process_info_.hProcess, &code);
                exit_code = code;
                CloseHandle(process_info_.hProcess);
                process_info_.hProcess = nullptr;
                CloseHandle(process_info_.hThread);
                process_info_.hThread = nullptr;
                return true;
            }

        private:
            HANDLE input_ = nullptr;
            HANDLE output_ = nullptr;
            PROCESS_INFORMATION process_info_{};
    };

    void test_stdio_interactive(const char * executable) {
        if (executable == nullptr || *executable == '\0')
            return;
        InteractiveServer server;
        expect(server.start(executable), "interactive server starts");
        const std::string initialize =
            R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"interactive","version":"1"}}})";
        expect(server.write_line(initialize), "initialize request is written");
        std::string line;
        expect(
            server.read_line(line, 10000),
            "initialize response arrives while stdin is still open"
        );
        const auto parsed = texsolve::mcp::parse_json(line);
        expect(
            parsed.ok && parsed.value.find("id") != nullptr &&
                parsed.value.find("id")->number_text() == "1",
            "interactive initialize response matches the request id"
        );
        expect(
            server.write_line(R"({"jsonrpc":"2.0","id":"p2","method":"ping"})"),
            "ping request is written"
        );
        expect(
            server.read_line(line, 10000),
            "ping response arrives while stdin is still open"
        );
        const auto ping = texsolve::mcp::parse_json(line);
        expect(
            ping.ok && ping.value.find("id") != nullptr &&
                ping.value.find("id")->as_string() == "p2",
            "interactive ping response matches the request id"
        );
        unsigned long exit_code = 1;
        expect(
            server.finish(exit_code),
            "interactive server exits after stdin closes"
        );
        expect(exit_code == 0, "interactive server exits with code 0");
    }

    std::wstring wide(const std::string & text) {
        if (text.empty())
            return {};
        const int size = MultiByteToWideChar(
            CP_UTF8,
            0,
            text.data(),
            static_cast<int>(text.size()),
            nullptr,
            0
        );
        std::wstring result(static_cast<std::size_t>(size), L'\0');
        MultiByteToWideChar(
            CP_UTF8,
            0,
            text.data(),
            static_cast<int>(text.size()),
            result.data(),
            size
        );
        return result;
    }

    ProcessResult run_process(
        const std::string & executable,
        const std::string & input
    ) {
        ProcessResult result;
        SECURITY_ATTRIBUTES attributes{};
        attributes.nLength = sizeof(attributes);
        attributes.bInheritHandle = TRUE;
        HANDLE input_read = nullptr;
        HANDLE input_write = nullptr;
        HANDLE output_read = nullptr;
        HANDLE output_write = nullptr;
        if (!CreatePipe(&input_read, &input_write, &attributes, 0))
            return result;
        if (!CreatePipe(&output_read, &output_write, &attributes, 0)) {
            CloseHandle(input_read);
            CloseHandle(input_write);
            return result;
        }
        SetHandleInformation(input_write, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(output_read, HANDLE_FLAG_INHERIT, 0);
        HANDLE null_output = CreateFileW(
            L"NUL",
            GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            &attributes,
            OPEN_EXISTING,
            0,
            nullptr
        );

        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = input_read;
        startup.hStdOutput = output_write;
        startup.hStdError =
            null_output == INVALID_HANDLE_VALUE ? output_write : null_output;
        PROCESS_INFORMATION process{};
        std::wstring command = L"\"" + wide(executable) + L"\"";
        const BOOL created = CreateProcessW(
            nullptr,
            command.data(),
            nullptr,
            nullptr,
            TRUE,
            0,
            nullptr,
            nullptr,
            &startup,
            &process
        );
        CloseHandle(input_read);
        CloseHandle(output_write);
        if (null_output != INVALID_HANDLE_VALUE)
            CloseHandle(null_output);
        if (!created) {
            CloseHandle(input_write);
            CloseHandle(output_read);
            return result;
        }
        result.started = true;

        std::size_t written = 0;
        while (written < input.size()) {
            DWORD chunk = 0;
            const DWORD remaining = static_cast<DWORD>(
                std::min<std::size_t>(input.size() - written, 65536)
            );
            if (!WriteFile(
                    input_write,
                    input.data() + written,
                    remaining,
                    &chunk,
                    nullptr
                ) ||
                chunk == 0) {
                break;
            }
            written += chunk;
        }
        CloseHandle(input_write);

        std::string captured;
        char buffer[8192];
        for (;;) {
            DWORD read = 0;
            if (!ReadFile(
                    output_read,
                    buffer,
                    sizeof(buffer),
                    &read,
                    nullptr
                ) ||
                read == 0)
                break;
            captured.append(buffer, read);
        }
        CloseHandle(output_read);
        const DWORD waited = WaitForSingleObject(process.hProcess, 60000);
        if (waited == WAIT_TIMEOUT) {
            result.timed_out = true;
            TerminateProcess(process.hProcess, 1);
            WaitForSingleObject(process.hProcess, 5000);
        }
        DWORD exit_code = 0;
        GetExitCodeProcess(process.hProcess, &exit_code);
        result.exit_code = exit_code;
        result.stdout_text = std::move(captured);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return result;
    }

    std::vector<std::string> split_lines(const std::string & text) {
        std::vector<std::string> lines;
        std::size_t start = 0;
        while (start < text.size()) {
            const std::size_t end = text.find('\n', start);
            if (end == std::string::npos) {
                lines.push_back(text.substr(start));
                break;
            }
            lines.push_back(text.substr(start, end - start));
            start = end + 1;
        }
        return lines;
    }

    void test_stdio_process(const char * executable) {
        if (executable == nullptr || *executable == '\0') {
            std::fprintf(
                stderr,
                "SKIP: stdio process tests need the texsolve-mcp path\n"
            );
            return;
        }
        const std::string initialize =
            R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"stdio-test","version":"1"}}})";
        const std::string initialized =
            R"({"jsonrpc":"2.0","method":"notifications/initialized"})";
        const std::string ping =
            R"({"jsonrpc":"2.0","id":"p1","method":"ping"})";
        const std::string call =
            R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"texsolve_evaluate","arguments":{"expression":"\\sqrt{2}","precision":30}}})";
        const std::string input =
            initialize + "\n" + initialized + "\n" + ping + "\n" + call + "\n";
        const ProcessResult result = run_process(executable, input);
        expect(result.started, "the MCP server process starts");
        if (!result.started)
            return;
        expect(!result.timed_out, "the MCP server exits after stdin closes");
        expect(
            result.exit_code == 0,
            "the MCP server exits with code 0 on EOF"
        );

        const auto lines = split_lines(result.stdout_text);
        expect(
            lines.size() == 3,
            "stdout contains exactly one line per request (notification "
            "excluded)"
        );
        for (const auto & line : lines) {
            const auto parsed = texsolve::mcp::parse_json(line);
            expect(
                parsed.ok,
                "every stdout line is valid JSON: " + line.substr(0, 120)
            );
            expect(
                !parsed.ok || parsed.value.find("jsonrpc") != nullptr,
                "every stdout line is a JSON-RPC message"
            );
        }
        if (lines.size() == 3) {
            const auto init = texsolve::mcp::parse_json(lines[0]);
            const auto ping_response = texsolve::mcp::parse_json(lines[1]);
            const auto call_response = texsolve::mcp::parse_json(lines[2]);
            expect(
                init.ok && init.value.find("id") != nullptr &&
                    init.value.find("id")->number_text() == "1",
                "initialize response id is 1"
            );
            expect(
                ping_response.ok && ping_response.value.find("id") != nullptr &&
                    ping_response.value.find("id")->as_string() == "p1",
                "ping response id is p1"
            );
            expect(
                call_response.ok && call_response.value.find("id") != nullptr &&
                    call_response.value.find("id")->number_text() == "3",
                "tools/call response id is 3"
            );
            if (call_response.ok) {
                const auto * payload = structured(call_response.value);
                expect(
                    payload != nullptr &&
                        payload->find("approximation") != nullptr &&
                        payload->find("approximation")
                            ->as_string()
                            .starts_with("1.4142135623"),
                    "tools/call over stdio returns the expected approximation"
                );
            }
        }

        // A line above the message limit is rejected without breaking the
        // stream.
        std::string oversized(1200000, 'x');
        const std::string oversized_input = oversized + "\n" + ping + "\n";
        const ProcessResult oversized_result =
            run_process(executable, oversized_input);
        expect(
            oversized_result.started,
            "the server starts for the oversized-message test"
        );
        if (!oversized_result.started)
            return;
        expect(
            !oversized_result.timed_out,
            "the server keeps running after an oversized message"
        );
        const auto oversized_lines = split_lines(oversized_result.stdout_text);
        expect(
            oversized_lines.size() == 2,
            "oversized message produces one error and the ping response"
        );
        if (oversized_lines.size() == 2) {
            const auto error_response =
                texsolve::mcp::parse_json(oversized_lines[0]);
            expect(
                error_response.ok && error_code(error_response.value) == -32600,
                "oversized messages return -32600"
            );
            const auto ping_response =
                texsolve::mcp::parse_json(oversized_lines[1]);
            expect(
                ping_response.ok && ping_response.value.find("id") != nullptr &&
                    ping_response.value.find("id")->as_string() == "p1",
                "the server still serves requests after an oversized message"
            );
        }
    }
#else
    void test_stdio_process(const char *) {
    }

    void test_stdio_interactive(const char *) {
    }
#endif

} // namespace

int main(int argc, char ** argv) {
    const char * executable = argc > 1 ? argv[1] : nullptr;

    texsolve::mcp::McpServer server;
    test_initialize(server);
    test_ping(server);
    test_tools_list(server);
    test_calculations(server);
    test_tool_validation(server);
    test_contexts(server);
    test_context_limit();
    test_resources(server);
    test_prompts(server);
    test_protocol_errors(server);
    test_ids_and_continuity(server);
    test_json_layer();
    test_stdio_interactive(executable);
    test_stdio_process(executable);

    if (failures != 0) {
        std::fprintf(stderr, "%d MCP test checks failed\n", failures);
        return 1;
    }
    std::fprintf(stderr, "all MCP test checks passed\n");
    return 0;
}
