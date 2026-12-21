#include "texsolve/cli/run.hpp"

#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>

#include "texsolve/cli/console.hpp"
#include "texsolve/cli/execute.hpp"
#include "texsolve/cli/options.hpp"
#include "texsolve/cli/repl.hpp"
#include "texsolve/i18n/translation.hpp"

namespace texsolve::cli {

    namespace {
        int read_input(const CommandLine & command, std::string & input) {
            if (!command.file.empty()) {
                if (!stdin_is_terminal() &&
                    std::cin.peek() != std::char_traits<char>::eof()) {
                    return 2;
                }
                std::ifstream stream(command.file, std::ios::binary);
                if (!stream) {
                    std::cerr << texsolve::i18n::translate(
                        "cannot open input file\n"
                    );
                    return 2;
                }
                input.assign(std::istreambuf_iterator<char>(stream), {});
                return -1;
            }
            if (!command.expressions.empty()) {
                for (std::size_t index = 0; index < command.expressions.size();
                     ++index) {
                    if (index != 0)
                        input.push_back(' ');
                    input += command.expressions[index];
                }
                return -1;
            }
            input.assign(std::istreambuf_iterator<char>(std::cin), {});
            return input.empty() ? 2 : -1;
        }
    } // namespace

    int run_command(texsolve_context * context, const CommandLine & command) {
        if (command.configure_context &&
            texsolve_context_configure(context, &command.options) !=
                TEXSOLVE_STATUS_OK) {
            std::cerr << texsolve::i18n::translate("invalid CLI setting\n");
            return 2;
        }
        if (command.force_repl) {
            if (!command.file.empty() || !command.expressions.empty() ||
                command.debug || command.operation != TEXSOLVE_OPERATION_AUTO) {
                std::cerr << texsolve::i18n::translate(
                    "--repl cannot be combined with input, operation, or debug "
                    "options\n"
                );
                return 2;
            }
            return repl(context, command.options);
        }
        if (command.file.empty() && command.expressions.empty() &&
            stdin_is_terminal()) {
            return repl(context, command.options);
        }
        std::string input;
        const int input_status = read_input(command, input);
        if (input_status >= 0)
            return input_status;
        return execute(context, input, command.operation, command.debug);
    }

} // namespace texsolve::cli
