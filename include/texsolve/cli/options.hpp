#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "common/texsolve.h"

namespace texsolve::cli {

    struct CommandLine {
            bool debug = false;
            bool force_repl = false;
            texsolve_context_options options{};
            bool configure_context = false;
            std::string file;
            std::vector<std::string> expressions;
            int operation = TEXSOLVE_OPERATION_AUTO;
    };

    /**
     * Apply one REPL setting line to options and the live context.
     *
     * options is restored when the line is invalid or context configuration
     * is rejected, so the context and options stay consistent.
     */
    bool configure_repl(
        texsolve_context * context,
        texsolve_context_options & options,
        std::string_view line,
        std::string & error
    );

    /**
     * Parse CLI arguments into command.
     *
     * Returns -1 when execution should continue, or a non-negative exit code
     * after printing help, version, or a usage error.
     */
    int parse_command_line(int argc, char ** argv, CommandLine & command);

} // namespace texsolve::cli
