#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "texsolve/mcp/context/store.hpp"
#include "texsolve/mcp/json/codec.hpp"

namespace texsolve::mcp {

    constexpr std::size_t kDefaultMaxMessageBytes = 1U << 20;

    struct ServerOptions {
            std::size_t max_message_bytes = kDefaultMaxMessageBytes;
            std::size_t max_contexts = ContextStore::kDefaultLimit;
    };

    /**
     * MCP server core over newline-delimited JSON-RPC 2.0.
     *
     * handle_line consumes one message and returns one serialized response, or
     * no value for notifications and blank lines. The caller owns the stdout
     * framing and must not write anything else to that stream.
     */
    class McpServer {
        public:
            explicit McpServer(ServerOptions options = {});

            std::optional<std::string> handle_line(std::string_view line);

            /**
             * Protocol versions implemented by this build, newest first.
             *
             * The negotiation path consults this table instead of a hard-coded
             * string; the reserved 2026-07-28 stateless revision can be added
             * here together with its transport rules without changing message
             * dispatch.
             */
            static std::vector<std::string> supported_protocol_versions();

            std::size_t max_message_bytes() const {
                return options_.max_message_bytes;
            }

        private:
            struct MethodOutcome {
                    bool success = true;
                    Json result;
                    int error_code = 0;
                    std::string error_message;
                    bool has_error_data = false;
                    Json error_data;
            };

            MethodOutcome dispatch(
                std::string_view method,
                const Json * params
            );
            MethodOutcome fail(int code, std::string message) const;
            MethodOutcome initialize(const Json * params);
            MethodOutcome tools_list(const Json * params);
            MethodOutcome tools_call(const Json * params);
            MethodOutcome resources_list(const Json * params);
            MethodOutcome resources_read(const Json * params);
            MethodOutcome prompts_list(const Json * params);
            MethodOutcome prompts_get(const Json * params);

            void handle_notification(std::string_view method);

            ContextStore contexts_;
            ServerOptions options_;
            std::string negotiated_version_;
    };

} // namespace texsolve::mcp
