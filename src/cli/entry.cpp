#include "common/texsolve.h"

#include "texsolve/cli/options.hpp"
#include "texsolve/cli/run.hpp"
#include "texsolve/i18n/translation.hpp"

int main(int argc, char ** argv) {
    texsolve::i18n::initialize();
    texsolve_context * context = nullptr;
    if (texsolve_context_create(&context) != TEXSOLVE_STATUS_OK)
        return 70;
    texsolve::cli::CommandLine command;
    const int parse_status =
        texsolve::cli::parse_command_line(argc, argv, command);
    if (parse_status >= 0) {
        texsolve_context_destroy(context);
        return parse_status;
    }
    const int status = texsolve::cli::run_command(context, command);
    texsolve_context_destroy(context);
    return status;
}
