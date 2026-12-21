#include <array>
#include <cstdio>
#include <exception>
#include <optional>
#include <string>
#include <string_view>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "common/texsolve.h"

#include "texsolve/mcp/json/codec.hpp"
#include "texsolve/mcp/protocol/server.hpp"

namespace {

    constexpr std::size_t kInputBufferBytes = 65536;
    constexpr int kInvalidRequestCode = -32600;

    /** Read newline-delimited UTF-8 messages without buffering an unbounded
     * line. */
    class StdinLineReader {
        public:
            explicit StdinLineReader(std::size_t limit) : limit_(limit) {
            }

            enum class Status { Line, End, TooLong, Error };

            Status next(std::string & line) {
                line.clear();
                bool overflow = false;
                bool eof = false;
                for (;;) {
                    if (begin_ == end_) {
                        if (eof)
                            return finish(line, overflow, true);
                        // fread() may wait until the entire buffer is filled or
                        // EOF on a pipe, which stalls responses until the
                        // client closes stdin. Read only the bytes currently
                        // available.
                        const int count = _read(
                            _fileno(stdin),
                            buffer_.data(),
                            static_cast<unsigned int>(buffer_.size())
                        );
                        if (count < 0)
                            return Status::Error;
                        begin_ = 0;
                        end_ = static_cast<std::size_t>(count);
                        if (end_ == 0) {
                            eof = true;
                            continue;
                        }
                    }
                    const char character = buffer_[begin_++];
                    if (character == '\n')
                        return finish(line, overflow, false);
                    if (overflow)
                        continue;
                    if (line.size() >= limit_) {
                        overflow = true;
                        continue;
                    }
                    line.push_back(character);
                }
            }

        private:
            Status finish(std::string & line, bool overflow, bool at_eof) {
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                if (overflow)
                    return Status::TooLong;
                if (at_eof && line.empty())
                    return Status::End;
                return Status::Line;
            }

            std::array<char, kInputBufferBytes> buffer_{};
            std::size_t begin_ = 0;
            std::size_t end_ = 0;
            std::size_t limit_;
    };

    void write_stderr(std::string_view text) {
        std::fwrite(text.data(), 1, text.size(), stderr);
        std::fflush(stderr);
    }

    bool write_message(std::string_view message) {
        if (std::fwrite(message.data(), 1, message.size(), stdout) !=
            message.size())
            return false;
        if (std::fputc('\n', stdout) == EOF)
            return false;
        return std::fflush(stdout) == 0;
    }

    std::string too_large_response(std::size_t limit) {
        texsolve::mcp::Json error = texsolve::mcp::Json::object();
        error.set("jsonrpc", "2.0");
        error.set("id", nullptr);
        texsolve::mcp::Json detail = texsolve::mcp::Json::object();
        detail.set("code", kInvalidRequestCode);
        detail.set(
            "message",
            "Invalid Request: message exceeds the " + std::to_string(limit) +
                "-byte limit"
        );
        error.set("error", std::move(detail));
        return texsolve::mcp::dump_json(error);
    }

    int handle_arguments(int argc, char ** argv) {
        for (int index = 1; index < argc; ++index) {
            const std::string_view argument(argv[index]);
            if (argument == "--version") {
                write_stderr(
                    "texsolve-mcp " + std::to_string(TEXSOLVE_VERSION_MAJOR) +
                    "." + std::to_string(TEXSOLVE_VERSION_MINOR) + "." +
                    std::to_string(TEXSOLVE_VERSION_PATCH) + "\n"
                );
                return 0;
            }
            if (argument == "--help" || argument == "-h") {
                write_stderr(
                    "texsolve-mcp: MCP stdio server for the TexSolve engine.\n"
                    "The server reads newline-delimited JSON-RPC 2.0 from "
                    "stdin "
                    "and writes responses\n"
                    "to stdout. Start it from an MCP client configuration; no "
                    "arguments are required.\n"
                );
                return 0;
            }
            write_stderr(
                "texsolve-mcp: unknown argument: " + std::string(argument) +
                "\n"
            );
            return 2;
        }
        return -1;
    }

    int serve_stdio() {
        texsolve::mcp::McpServer server;
        StdinLineReader reader(server.max_message_bytes());
        std::string line;
        for (;;) {
            const StdinLineReader::Status status = reader.next(line);
            if (status == StdinLineReader::Status::End)
                return 0;
            if (status == StdinLineReader::Status::Error) {
                write_stderr("texsolve-mcp: failed to read stdin\n");
                return 1;
            }
            if (status == StdinLineReader::Status::TooLong) {
                if (!write_message(
                        too_large_response(server.max_message_bytes())
                    ))
                    return 1;
                continue;
            }
            const std::optional<std::string> response =
                server.handle_line(line);
            if (response.has_value() && !write_message(*response)) {
                write_stderr("texsolve-mcp: failed to write stdout\n");
                return 1;
            }
        }
    }

} // namespace

int main(int argc, char ** argv) {
#ifdef _WIN32
    // Binary mode avoids CRLF translation, which would alter message framing
    // and could corrupt JSON strings that contain literal CR or LF escapes.
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    texsolve_initialize_process_locale();

    const int argument_status = handle_arguments(argc, argv);
    if (argument_status >= 0)
        return argument_status;

    try {
        return serve_stdio();
    } catch (const std::exception & exception) {
        write_stderr(
            std::string("texsolve-mcp: fatal error: ") + exception.what() + "\n"
        );
        return 1;
    } catch (...) {
        write_stderr("texsolve-mcp: fatal error\n");
        return 1;
    }
}
