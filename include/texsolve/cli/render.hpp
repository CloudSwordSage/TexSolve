#pragma once

#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>

#include "common/texsolve.h"

namespace texsolve::cli {

    void print_help();
    void print_repl_help();
    void print_backend_help();
    std::string translate_message(std::string_view message);
    std::string translate_format_message(
        std::string_view message,
        std::initializer_list<std::string> args
    );
    std::string text(texsolve_string_view view);
    void print_result(const texsolve_result * result, std::size_t indent = 0);
    void print_metadata(const texsolve_result * result, std::string_view name);
    void print_definitions(texsolve_context * context);

} // namespace texsolve::cli
