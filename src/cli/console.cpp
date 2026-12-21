#include "texsolve/cli/console.hpp"

#include <algorithm>
#include <cstdio>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include <io.h>
#include <windows.h>

#include "texsolve/cli/repl_line_editor.hpp"

namespace texsolve::cli {

    namespace {
        class ConsoleInputMode {
            public:
                explicit ConsoleInputMode(HANDLE input) : input_(input) {
                    active_ = GetConsoleMode(input_, &previous_) &&
                              SetConsoleMode(
                                  input_,
                                  previous_ &
                                      ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT |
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
            if (!GetConsoleScreenBufferInfo(output, &info) ||
                info.dwSize.X <= 0)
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
                previous_cells = static_cast<std::size_t>(
                                     info.dwCursorPosition.Y - origin.Y
                                 ) * info.dwSize.X +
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
            const bool control =
                (key.dwControlKeyState &
                 (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;
            if ((control && key.wVirtualKeyCode == 'C') ||
                key.uChar.UnicodeChar == 3) {
                return ConsoleKeyResult::cancel;
            }
            if (key.wVirtualKeyCode == VK_RETURN)
                return ConsoleKeyResult::submit;
            bool changed = false;
            const WORD repeats =
                (std::max)(key.wRepeatCount, static_cast<WORD>(1));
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
    } // namespace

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

    bool stdin_is_terminal() {
        return _isatty(_fileno(stdin)) != 0;
    }

} // namespace texsolve::cli
