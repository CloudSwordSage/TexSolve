#include "texsolve/cli/repl.hpp"

#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "texsolve/cli/console.hpp"
#include "texsolve/cli/execute.hpp"
#include "texsolve/cli/options.hpp"
#include "texsolve/cli/render.hpp"
#include "texsolve/i18n/translation.hpp"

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
                texsolve_context_reset(context);
                return true;
            }
            if (line == ":definitions") {
                print_definitions(context);
                return true;
            }
            if (line.starts_with(":precision ") ||
                line.starts_with(":max-iterations ") ||
                line.starts_with(":backend ")) {
                if (!configure_repl(context, options, line)) {
                    std::cerr
                        << texsolve::i18n::translate("invalid REPL setting\n");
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
                std::cout << "> ";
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
