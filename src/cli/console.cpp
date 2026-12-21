#include "texsolve/cli/console.hpp"

#include <algorithm>
#include <cstdint>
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

        int codepoint_width(uint32_t codepoint) {
            if (codepoint == 0)
                return 0;
            if (codepoint < 0x20 || (codepoint >= 0x7F && codepoint < 0xA0))
                return 0;
            const bool wide = (codepoint >= 0x1100 && codepoint <= 0x115F) ||
                              (codepoint >= 0x2E80 && codepoint <= 0xA4CF) ||
                              (codepoint >= 0xAC00 && codepoint <= 0xD7A3) ||
                              (codepoint >= 0xF900 && codepoint <= 0xFAFF) ||
                              (codepoint >= 0xFE30 && codepoint <= 0xFE6F) ||
                              (codepoint >= 0xFF00 && codepoint <= 0xFF60) ||
                              (codepoint >= 0xFFE0 && codepoint <= 0xFFE6) ||
                              (codepoint >= 0x20000 && codepoint <= 0x3FFFD);
            return wide ? 2 : 1;
        }

        std::size_t display_width(std::wstring_view text) {
            std::size_t width = 0;
            for (std::size_t index = 0; index < text.size(); ++index) {
                uint32_t codepoint = text[index];
                if (codepoint >= 0xD800 && codepoint <= 0xDBFF &&
                    index + 1 < text.size()) {
                    const uint32_t low = text[index + 1];
                    if (low >= 0xDC00 && low <= 0xDFFF) {
                        codepoint = 0x10000 + ((codepoint - 0xD800) << 10) +
                                    (low - 0xDC00);
                        ++index;
                    }
                }
                width += static_cast<std::size_t>(codepoint_width(codepoint));
            }
            return width;
        }

        void position_console_cursor(
            HANDLE output,
            COORD origin,
            std::size_t cells
        ) {
            CONSOLE_SCREEN_BUFFER_INFO info{};
            if (!GetConsoleScreenBufferInfo(output, &info) ||
                info.dwSize.X <= 0)
                return;
            const std::size_t width = static_cast<std::size_t>(info.dwSize.X);
            const std::size_t absolute =
                static_cast<std::size_t>(origin.Y) * width +
                static_cast<std::size_t>(origin.X) + cells;
            COORD target{};
            target.X = static_cast<SHORT>(absolute % width);
            target.Y = static_cast<SHORT>(absolute / width);
            SetConsoleCursorPosition(output, target);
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
            previous_cells = display_width(rendered);
            const std::wstring_view prefix =
                std::wstring_view(rendered).substr(0, 2 + editor.cursor());
            position_console_cursor(output, origin, display_width(prefix));
        }

        ConsoleLine read_fallback_line() {
            std::cout << "> ";
            std::string line;
            if (!std::getline(std::cin, line))
                return {ConsoleLineStatus::end, {}, {}};
            UINT code_page = GetConsoleCP();
            if (code_page == 0)
                code_page = CP_ACP;
            const int wide_length = MultiByteToWideChar(
                code_page,
                0,
                line.data(),
                static_cast<int>(line.size()),
                nullptr,
                0
            );
            if (wide_length <= 0) {
                return {
                    ConsoleLineStatus::line,
                    std::wstring(line.begin(), line.end()),
                    std::move(line)
                };
            }
            std::wstring wide(static_cast<std::size_t>(wide_length), L'\0');
            MultiByteToWideChar(
                code_page,
                0,
                line.data(),
                static_cast<int>(line.size()),
                wide.data(),
                wide_length
            );
            std::string utf8_text = utf8(wide);
            return {
                ConsoleLineStatus::line,
                std::move(wide),
                std::move(utf8_text)
            };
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
