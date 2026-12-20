#include "common/texsolve.h"

#include "texsolve/i18n.hpp"
#include "texsolve/internal.hpp"
#include "texsolve/limits.hpp"
#include "texsolve/repl_line_editor.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <io.h>
#include <windows.h>

namespace {

    void print_help() {
        std::cout << texsolve::i18n::translate(
            "Usage: texsolve [options] [operation] [expression]\n"
            "       texsolve [options] --file <path>\n"
            "       texsolve --repl\n\n"
            "Options:\n"
            "  -h, --help       Show this help\n"
            "  -v, --version    Show version\n"
            "  -r, --repl       Start the interactive REPL\n"
            "  -f, --file PATH  Read an expression from PATH\n"
            "  -d, --debug      Write the parsed AST to stderr\n"
            "  -p, --precision DIGITS       Set decimal precision\n"
            "  -m, --max-iterations COUNT   Set the maximum iteration count\n"
            "  -b, --backend CATEGORY NAME  Select a backend:\n"
            "      symbolic: auto, symengine, ginac\n"
            "      linear: auto, eigen, armadillo\n"
            "      integration: auto, gsl, boost\n"
            "      optimization: auto, ceres, nlopt\n"
            "  --                End option parsing\n\n"
            "Operations:\n"
            "  evaluate simplify expand factor differentiate integrate limit\n"
            "  sum product solve linear optimize ode define\n"
        );
    }

    void print_repl_help() {
        std::cout << texsolve::i18n::translate(
            "REPL commands:\n"
            "  :help, :h                 Show this help\n"
            "  :help backend, :h backend List backend choices\n"
            "  :definitions              List saved definitions\n"
            "  :clear                    Clear saved definitions\n"
            "  :precision DIGITS         Set decimal precision\n"
            "  :max-iterations COUNT     Set the maximum iteration count\n"
            "  :backend CATEGORY NAME    Select a backend\n"
            "  :quit, :exit              Exit the REPL\n"
        );
    }

    void print_backend_help() {
        std::cout << texsolve::i18n::translate(
            "Backend choices:\n"
            "  symbolic: auto, symengine, ginac\n"
            "  linear: auto, eigen, armadillo\n"
            "  integration: auto, gsl, boost\n"
            "  optimization: auto, ceres, nlopt\n"
        );
    }

    int exit_code(texsolve_status status) {
        if (status == TEXSOLVE_STATUS_OK)
            return 0;
        if (status == TEXSOLVE_STATUS_INVALID_ARGUMENT ||
            status == TEXSOLVE_STATUS_ABI_MISMATCH)
            return 2;
        if (status == TEXSOLVE_STATUS_INVALID_UTF8 ||
            status == TEXSOLVE_STATUS_PARSE_ERROR ||
            status == TEXSOLVE_STATUS_SEMANTIC_ERROR ||
            status == TEXSOLVE_STATUS_OPERATION_MISMATCH)
            return 3;
        if (status == TEXSOLVE_STATUS_UNSUPPORTED ||
            status == TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION ||
            status == TEXSOLVE_STATUS_BACKEND_UNAVAILABLE ||
            status == TEXSOLVE_STATUS_BACKEND_UNSUPPORTED)
            return 4;
        if (status == TEXSOLVE_STATUS_NOT_CONVERGED)
            return 5;
        if (status == TEXSOLVE_STATUS_RESOURCE_LIMIT ||
            status == TEXSOLVE_STATUS_DEADLINE_EXCEEDED)
            return 6;
        return 70;
    }

    std::string text(texsolve_string_view view) {
        return view.data == nullptr ? std::string{}
                                    : std::string(view.data, view.size);
    }

    std::string kind_name(int32_t kind) {
        switch (kind) {
            case TEXSOLVE_RESULT_LIST:
                return texsolve::i18n::translate("list");
            case TEXSOLVE_RESULT_MAPPING:
                return texsolve::i18n::translate("mapping");
            case TEXSOLVE_RESULT_MATRIX:
                return texsolve::i18n::translate("matrix");
            case TEXSOLVE_RESULT_ROOT_SET:
                return texsolve::i18n::translate("roots");
            case TEXSOLVE_RESULT_ROOT:
                return texsolve::i18n::translate("root");
            case TEXSOLVE_RESULT_OPTIMUM:
                return texsolve::i18n::translate("optimum");
            case TEXSOLVE_RESULT_TRAJECTORY:
                return texsolve::i18n::translate("trajectory");
            case TEXSOLVE_RESULT_SAMPLE:
                return texsolve::i18n::translate("sample");
            default:
                return texsolve::i18n::translate("value");
        }
    }

    void print_result(const texsolve_result * result, std::size_t indent = 0) {
        const auto exact = text(texsolve_result_exact_latex(result));
        const auto approximate = text(texsolve_result_approximation(result));
        const auto name = text(texsolve_result_name(result));
        std::cout << std::string(indent * 2, ' ');
        if (!name.empty())
            std::cout << name << ": ";
        if (!exact.empty()) {
            std::cout << exact;
            if (!approximate.empty() && approximate != exact)
                std::cout << " ~= " << approximate;
            std::cout << '\n';
            return;
        }
        if (!approximate.empty()) {
            std::cout << approximate << '\n';
            return;
        }
        std::cout << kind_name(texsolve_result_kind(result)) << '\n';
        for (std::size_t index = 0; index < texsolve_result_child_count(result);
             ++index) {
            print_result(texsolve_result_child(result, index), indent + 1);
        }
    }

    /** Print a named top-level metadata value when it is present. */
    void print_metadata(const texsolve_result * result, std::string_view name) {
        const auto * metadata = texsolve_result_metadata(result);
        if (metadata == nullptr)
            return;
        for (std::size_t index = 0;
             index < texsolve_result_child_count(metadata);
             ++index) {
            const auto * item = texsolve_result_child(metadata, index);
            if (text(texsolve_result_name(item)) == name) {
                print_result(item, 1);
                return;
            }
        }
    }

    int execute(
        texsolve_context * context,
        std::string_view input,
        int operation,
        bool debug
    ) {
        if (debug) {
            const auto parsed = texsolve::parse_for_debug(
                input,
                texsolve::kDefaultMaxNestingDepth,
                texsolve::kDefaultMaxAstNodes
            );
            if (parsed.ok)
                std::cerr << parsed.ast;
        }
        texsolve_request request{};
        request.struct_size = sizeof(request);
        request.abi_version = TEXSOLVE_ABI_VERSION;
        request.operation = operation;
        request.latex = {input.data(), input.size()};
        texsolve_result * result = nullptr;
        const auto status = texsolve_execute(context, &request, &result);
        if (status == TEXSOLVE_STATUS_OK && result != nullptr) {
            print_result(result);
            print_metadata(result, "domain");
            if (text(texsolve_result_exact_latex(result)).empty() &&
                !text(texsolve_result_approximation(result)).empty()) {
                const auto backend = text(texsolve_result_backend(result));
                if (!backend.empty())
                    std::cout << texsolve::i18n::translate("  backend: ")
                              << backend << '\n';
                print_metadata(result, "precision_digits");
            }
        }
        if (result != nullptr) {
            for (std::size_t index = 0;
                 index < texsolve_result_diagnostic_count(result);
                 ++index) {
                texsolve_diagnostic diagnostic{};
                diagnostic.struct_size = sizeof(diagnostic);
                if (texsolve_result_diagnostic(result, index, &diagnostic) ==
                    TEXSOLVE_STATUS_OK) {
                    std::cerr << "[" << diagnostic.begin_byte << ','
                              << diagnostic.end_byte << ") "
                              << text(diagnostic.message) << '\n';
                }
            }
        }
        texsolve_result_destroy(result);
        return exit_code(status);
    }

    bool parse_uint_in_range(
        std::string_view value,
        uint32_t minimum,
        uint32_t maximum,
        uint32_t & out
    ) {
        uint32_t parsed = 0;
        const auto [end, error] =
            std::from_chars(value.data(), value.data() + value.size(), parsed);
        if (error != std::errc{} || end != value.data() + value.size() ||
            parsed < minimum || parsed > maximum) {
            return false;
        }
        out = parsed;
        return true;
    }

    /**
     * Parse and store one decimal precision value.
     *
     * Args:
     *     options: Context options to update.
     *     value: Decimal precision text in the supported range.
     * Returns:
     *     bool: True when value is valid and stored.
     */
    bool set_precision(
        texsolve_context_options & options,
        std::string_view value
    ) {
        return parse_uint_in_range(
            value,
            1,
            texsolve::kPrecisionHardLimit,
            options.precision_digits
        );
    }

    /**
     * Parse and store one maximum iteration count.
     *
     * Args:
     *     options: Context options to update.
     *     value: Iteration count text in the supported range.
     * Returns:
     *     bool: True when value is valid and stored.
     */
    bool set_max_iterations(
        texsolve_context_options & options,
        std::string_view value
    ) {
        return parse_uint_in_range(
            value,
            1,
            texsolve::kIterationHardLimit,
            options.max_iterations
        );
    }

    /**
     * Parse and store one category-specific backend selection.
     *
     * Args:
     *     options: Context options to update.
     *     category: Backend category name.
     *     name: Backend name within category.
     * Returns:
     *     bool: True when category and name form a valid selection.
     */
    bool set_backend(
        texsolve_context_options & options,
        std::string_view category,
        std::string_view name
    ) {
        const auto parse = [&](std::string_view automatic,
                               std::string_view first,
                               std::string_view second) {
            if (name == automatic)
                return 0;
            if (name == first)
                return 1;
            if (name == second)
                return 2;
            return -1;
        };
        int selected = -1;
        int32_t * target = nullptr;
        if (category == "symbolic") {
            selected = parse("auto", "symengine", "ginac");
            target = &options.symbolic_backend;
        } else if (category == "linear") {
            selected = parse("auto", "eigen", "armadillo");
            target = &options.linear_algebra_backend;
        } else if (category == "integration") {
            selected = parse("auto", "gsl", "boost");
            target = &options.integration_backend;
        } else if (category == "optimization") {
            selected = parse("auto", "ceres", "nlopt");
            target = &options.optimization_backend;
        }
        if (target == nullptr || selected < 0)
            return false;
        *target = selected;
        return true;
    }

    bool configure_repl(
        texsolve_context * context,
        texsolve_context_options & options,
        std::string_view line
    ) {
        const auto previous = options;
        bool valid = false;
        if (line.starts_with(":precision ")) {
            valid = set_precision(options, line.substr(11));
        } else if (line.starts_with(":max-iterations ")) {
            valid = set_max_iterations(options, line.substr(16));
        } else if (line.starts_with(":backend ")) {
            std::istringstream input(std::string(line.substr(9)));
            std::string category;
            std::string name;
            std::string trailing;
            valid = (input >> category >> name) && !(input >> trailing) &&
                    set_backend(options, category, name);
        }
        if (valid &&
            texsolve_context_configure(context, &options) == TEXSOLVE_STATUS_OK)
            return true;
        options = previous;
        return false;
    }

    bool stdin_is_terminal();

    enum class ConsoleLineStatus { line, cancelled, end };

    struct ConsoleLine {
            ConsoleLineStatus status;
            std::wstring text;
            std::string utf8_text;
    };

    class ConsoleInputMode {
        public:
            explicit ConsoleInputMode(HANDLE input) : input_(input) {
                active_ =
                    GetConsoleMode(input_, &previous_) &&
                    SetConsoleMode(
                        input_,
                        previous_ & ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT |
                                      ENABLE_PROCESSED_INPUT)
                    );
            }
            ~ConsoleInputMode() {
                if (active_)
                    SetConsoleMode(input_, previous_);
            }
            bool active() const {
                return active_;
            }

        private:
            HANDLE input_;
            DWORD previous_ = 0;
            bool active_ = false;
    };

    void write_console(HANDLE output, std::wstring_view text) {
        DWORD written = 0;
        WriteConsoleW(
            output,
            text.data(),
            static_cast<DWORD>(text.size()),
            &written,
            nullptr
        );
    }

    void redraw_console_line(
        HANDLE output,
        COORD origin,
        const ReplLineEditor & editor,
        std::size_t & previous_cells
    ) {
        CONSOLE_SCREEN_BUFFER_INFO info{};
        if (!GetConsoleScreenBufferInfo(output, &info) || info.dwSize.X <= 0)
            return;
        const std::wstring rendered = L"> " + editor.text();
        DWORD written = 0;
        FillConsoleOutputCharacterW(
            output,
            L' ',
            static_cast<DWORD>(previous_cells),
            origin,
            &written
        );
        SetConsoleCursorPosition(output, origin);
        write_console(output, rendered);
        if (GetConsoleScreenBufferInfo(output, &info)) {
            previous_cells =
                static_cast<std::size_t>(info.dwCursorPosition.Y - origin.Y) *
                    info.dwSize.X +
                info.dwCursorPosition.X - origin.X;
        }
        SetConsoleCursorPosition(output, origin);
        write_console(
            output,
            std::wstring_view(rendered).substr(0, 2 + editor.cursor())
        );
    }

    ConsoleLine read_fallback_line() {
        std::cout << "> ";
        std::string line;
        return std::getline(std::cin, line)
                   ? ConsoleLine{ConsoleLineStatus::line, {}, std::move(line)}
                   : ConsoleLine{ConsoleLineStatus::end, {}, {}};
    }

    enum class ConsoleKeyResult { none, changed, submit, cancel };

    ConsoleKeyResult handle_console_key(
        const KEY_EVENT_RECORD & key,
        ReplLineEditor & editor,
        const std::vector<std::wstring> & history
    ) {
        const bool control = (key.dwControlKeyState &
                              (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;
        if ((control && key.wVirtualKeyCode == 'C') ||
            key.uChar.UnicodeChar == 3) {
            return ConsoleKeyResult::cancel;
        }
        if (key.wVirtualKeyCode == VK_RETURN)
            return ConsoleKeyResult::submit;
        bool changed = false;
        const WORD repeats = (std::max)(key.wRepeatCount, static_cast<WORD>(1));
        for (WORD repeat = 0; repeat < repeats; ++repeat) {
            switch (key.wVirtualKeyCode) {
                case VK_LEFT:
                    changed = editor.left() || changed;
                    break;
                case VK_RIGHT:
                    changed = editor.right() || changed;
                    break;
                case VK_HOME:
                    editor.home();
                    changed = true;
                    break;
                case VK_END:
                    editor.end();
                    changed = true;
                    break;
                case VK_BACK:
                    changed = editor.backspace() || changed;
                    break;
                case VK_DELETE:
                    changed = editor.erase() || changed;
                    break;
                case VK_UP:
                    changed = editor.previous(history) || changed;
                    break;
                case VK_DOWN:
                    changed = editor.next(history) || changed;
                    break;
                default:
                    if (key.uChar.UnicodeChar >= L' ') {
                        editor.insert(key.uChar.UnicodeChar);
                        changed = true;
                    }
                    break;
            }
        }
        return changed ? ConsoleKeyResult::changed : ConsoleKeyResult::none;
    }

    ConsoleLine read_console_line(const std::vector<std::wstring> & history) {
        const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
        const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
        CONSOLE_SCREEN_BUFFER_INFO info{};
        if (!GetConsoleScreenBufferInfo(output, &info))
            return read_fallback_line();
        ConsoleInputMode mode(input);
        if (!mode.active())
            return read_fallback_line();

        ReplLineEditor editor;
        const COORD origin = info.dwCursorPosition;
        std::size_t rendered_size = 0;
        redraw_console_line(output, origin, editor, rendered_size);
        for (;;) {
            INPUT_RECORD record{};
            DWORD read = 0;
            if (!ReadConsoleInputW(input, &record, 1, &read) || read == 0) {
                return {ConsoleLineStatus::end, {}, {}};
            }
            if (record.EventType != KEY_EVENT ||
                !record.Event.KeyEvent.bKeyDown)
                continue;
            const auto result =
                handle_console_key(record.Event.KeyEvent, editor, history);
            if (result == ConsoleKeyResult::cancel) {
                if (!editor.text().empty()) {
                    editor.end();
                    redraw_console_line(output, origin, editor, rendered_size);
                    write_console(output, L"^C");
                }
                write_console(output, L"\r\n");
                return {ConsoleLineStatus::cancelled, {}, {}};
            }
            if (result == ConsoleKeyResult::submit) {
                write_console(output, L"\r\n");
                return {ConsoleLineStatus::line, editor.text(), {}};
            }
            if (result == ConsoleKeyResult::changed) {
                redraw_console_line(output, origin, editor, rendered_size);
            }
        }
    }

    std::string utf8(const std::wstring & value) {
        if (value.empty())
            return {};
        const int size = WideCharToMultiByte(
            CP_UTF8,
            0,
            value.data(),
            static_cast<int>(value.size()),
            nullptr,
            0,
            nullptr,
            nullptr
        );
        std::string result(static_cast<std::size_t>(size), '\0');
        WideCharToMultiByte(
            CP_UTF8,
            0,
            value.data(),
            static_cast<int>(value.size()),
            result.data(),
            size,
            nullptr,
            nullptr
        );
        return result;
    }

    void print_definitions(texsolve_context * context) {
        texsolve_result * snapshot = nullptr;
        if (texsolve_context_snapshot(context, &snapshot) ==
            TEXSOLVE_STATUS_OK) {
            const auto * variables = texsolve_result_child(snapshot, 0);
            const auto * functions = texsolve_result_child(snapshot, 1);
            std::cout << texsolve_result_child_count(variables) << ' '
                      << texsolve::i18n::translate("variables, ")
                      << texsolve_result_child_count(functions) << ' '
                      << texsolve::i18n::translate("functions\n");
        }
        texsolve_result_destroy(snapshot);
    }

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
                std::cerr << texsolve::i18n::translate(
                    "invalid REPL setting\n"
                );
            }
            return true;
        }
        return false;
    }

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

    int operation_for(std::string_view name) {
        if (name == "evaluate")
            return TEXSOLVE_OPERATION_EVALUATE;
        if (name == "simplify")
            return TEXSOLVE_OPERATION_SIMPLIFY;
        if (name == "expand")
            return TEXSOLVE_OPERATION_EXPAND;
        if (name == "factor")
            return TEXSOLVE_OPERATION_FACTOR;
        if (name == "differentiate")
            return TEXSOLVE_OPERATION_DIFFERENTIATE;
        if (name == "integrate")
            return TEXSOLVE_OPERATION_INTEGRATE;
        if (name == "limit")
            return TEXSOLVE_OPERATION_LIMIT;
        if (name == "sum")
            return TEXSOLVE_OPERATION_SUM;
        if (name == "product")
            return TEXSOLVE_OPERATION_PRODUCT;
        if (name == "solve")
            return TEXSOLVE_OPERATION_SOLVE;
        if (name == "linear" || name == "linear-algebra")
            return TEXSOLVE_OPERATION_LINEAR_ALGEBRA;
        if (name == "optimize")
            return TEXSOLVE_OPERATION_OPTIMIZE;
        if (name == "ode")
            return TEXSOLVE_OPERATION_ODE_IVP;
        if (name == "define")
            return TEXSOLVE_OPERATION_DEFINE;
        return -1;
    }

    bool stdin_is_terminal() {
        return _isatty(_fileno(stdin)) != 0;
    }

    struct CommandLine {
            bool debug = false;
            bool force_repl = false;
            texsolve_context_options options{};
            bool configure_context = false;
            std::string file;
            std::vector<std::string> expressions;
            int operation = TEXSOLVE_OPERATION_AUTO;
    };

    int parse_precision_option(
        CommandLine & command,
        int argc,
        char ** argv,
        int & index
    ) {
        if (++index >= argc || !set_precision(command.options, argv[index])) {
            std::cerr << texsolve::i18n::translate("invalid precision value\n");
            return 2;
        }
        command.configure_context = true;
        return -1;
    }

    int parse_iterations_option(
        CommandLine & command,
        int argc,
        char ** argv,
        int & index
    ) {
        if (++index >= argc ||
            !set_max_iterations(command.options, argv[index])) {
            std::cerr << texsolve::i18n::translate(
                "invalid maximum iteration count\n"
            );
            return 2;
        }
        command.configure_context = true;
        return -1;
    }

    int parse_backend_option(
        CommandLine & command,
        int argc,
        char ** argv,
        int & index
    ) {
        if (index + 2 >= argc ||
            !set_backend(command.options, argv[index + 1], argv[index + 2])) {
            std::cerr << texsolve::i18n::translate(
                "invalid backend selection\n"
            );
            return 2;
        }
        index += 2;
        command.configure_context = true;
        return -1;
    }

    int parse_file_option(
        CommandLine & command,
        int argc,
        char ** argv,
        int & index
    ) {
        if (++index >= argc) {
            std::cerr << texsolve::i18n::translate("missing path after ")
                      << argv[index - 1] << '\n';
            return 2;
        }
        command.file = argv[index];
        return -1;
    }

    int handle_value_option(
        int argc,
        char ** argv,
        int & index,
        CommandLine & command
    ) {
        const std::string_view argument(argv[index]);
        if (argument == "-p" || argument == "--precision")
            return parse_precision_option(command, argc, argv, index);
        if (argument == "-m" || argument == "--max-iterations")
            return parse_iterations_option(command, argc, argv, index);
        if (argument == "-b" || argument == "--backend")
            return parse_backend_option(command, argc, argv, index);
        if (argument == "-f" || argument == "--file")
            return parse_file_option(command, argc, argv, index);
        return -2;
    }

    int handle_flag_option(
        CommandLine & command,
        std::string_view argument,
        bool & options_ended
    ) {
        if (argument == "--") {
            options_ended = true;
            return -1;
        }
        if (argument == "-h" || argument == "--help") {
            print_help();
            return 0;
        }
        if (argument == "-v" || argument == "--version") {
            std::cout << "texsolve " << TEXSOLVE_VERSION_MAJOR << '.'
                      << TEXSOLVE_VERSION_MINOR << '.' << TEXSOLVE_VERSION_PATCH
                      << '\n';
            return 0;
        }
        if (argument == "-d" || argument == "--debug") {
            command.debug = true;
            return -1;
        }
        if (argument == "-r" || argument == "--repl") {
            command.force_repl = true;
            return -1;
        }
        return -2;
    }

    bool is_unknown_option(std::string_view argument) {
        return argument.starts_with("--") ||
               (argument.size() > 1 && argument.front() == '-' &&
                std::isalpha(static_cast<unsigned char>(argument[1])));
    }

    int parse_command_line(int argc, char ** argv, CommandLine & command) {
        command.options.struct_size = sizeof(command.options);
        command.options.abi_version = TEXSOLVE_ABI_VERSION;
        bool options_ended = false;
        for (int index = 1; index < argc; ++index) {
            const std::string_view argument(argv[index]);
            if (options_ended) {
                command.expressions.emplace_back(argument);
                continue;
            }
            const int flag_status =
                handle_flag_option(command, argument, options_ended);
            if (flag_status != -2) {
                if (flag_status >= 0)
                    return flag_status;
                continue;
            }
            const int value_status =
                handle_value_option(argc, argv, index, command);
            if (value_status != -2) {
                if (value_status >= 0)
                    return value_status;
                continue;
            }
            if (const int selected = operation_for(argument);
                selected >= 0 && command.expressions.empty()) {
                command.operation = selected;
                continue;
            }
            if (is_unknown_option(argument)) {
                std::cerr << texsolve::i18n::translate("unknown option: ")
                          << argument << '\n';
                return 2;
            }
            command.expressions.emplace_back(argument);
        }
        return -1;
    }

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

} // namespace

int main(int argc, char ** argv) {
    texsolve::i18n::initialize();
    texsolve_context * context = nullptr;
    if (texsolve_context_create(&context) != TEXSOLVE_STATUS_OK)
        return 70;
    CommandLine command;
    const int parse_status = parse_command_line(argc, argv, command);
    if (parse_status >= 0) {
        texsolve_context_destroy(context);
        return parse_status;
    }
    const int status = run_command(context, command);
    texsolve_context_destroy(context);
    return status;
}
