#include "texsolve/cli/repl.hpp"

#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "texsolve/cli/console.hpp"
#include "texsolve/cli/execute.hpp"
#include "texsolve/cli/options.hpp"
#include "texsolve/cli/render.hpp"

namespace texsolve::cli {

    namespace {
        bool handle_repl_command(
            texsolve_context * context,
            texsolve_context_options & options,
            std::string_view line
        ) {
            if (line == ":help backend" || line == ":h backend") {
                print_backend_help();
                return true;
            }
            if (line == ":help" || line == ":h") {
                print_repl_help();
                return true;
            }
            if (line == ":clear") {
                if (texsolve_context_reset(context) != TEXSOLVE_STATUS_OK) {
                    std::cerr << translate_message(
                        "failed to clear context definitions\n"
                    );
                }
                return true;
            }
            if (line == ":definitions") {
                print_definitions(context);
                return true;
            }
            if (line.starts_with(":precision ") ||
                line.starts_with(":max-iterations ") ||
                line.starts_with(":backend ")) {
                std::string error;
                if (!configure_repl(context, options, line, error)) {
                    std::cerr
                        << (error.empty()
                                ? translate_message("invalid REPL setting\n")
                                : error);
                }
                return true;
            }
            return false;
        }
    } // namespace

    int repl(texsolve_context * context, texsolve_context_options options) {
        std::vector<std::wstring> history;
        for (;;) {
            std::string line;
            if (stdin_is_terminal()) {
                std::cout.flush();
                const auto input = read_console_line(history);
                if (input.status == ConsoleLineStatus::end)
                    return 0;
                if (input.status == ConsoleLineStatus::cancelled)
                    continue;
                line = input.utf8_text.empty() ? utf8(input.text)
                                               : input.utf8_text;
                if (!input.text.empty())
                    history.push_back(input.text);
            } else {
                if (!std::getline(std::cin, line))
                    return 0;
            }
            if (line == ":quit" || line == ":exit")
                return 0;
            if (handle_repl_command(context, options, line))
                continue;
            if (!line.empty())
                execute(context, line, TEXSOLVE_OPERATION_AUTO, false);
        }
    }

} // namespace texsolve::cli
