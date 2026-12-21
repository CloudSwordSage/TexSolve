#pragma once

#include <string>
#include <vector>

namespace texsolve::cli {

    enum class ConsoleLineStatus { line, cancelled, end };

    struct ConsoleLine {
            ConsoleLineStatus status;
            std::wstring text;
            std::string utf8_text;
    };

    std::string utf8(const std::wstring & value);
    bool stdin_is_terminal();
    ConsoleLine read_console_line(const std::vector<std::wstring> & history);

} // namespace texsolve::cli
