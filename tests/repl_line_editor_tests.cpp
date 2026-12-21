#define BOOST_TEST_MODULE TexSolveReplLineEditor
#include <boost/test/included/unit_test.hpp>

#include <string>
#include <vector>

#include "texsolve/cli/repl_line_editor.hpp"

namespace {
    std::string ascii(const std::wstring & value) {
        return std::string(value.begin(), value.end());
    }
} // namespace

BOOST_AUTO_TEST_CASE(navigates_and_cancels_line_editing) {
    using texsolve::cli::ReplLineEditor;

    const std::vector<std::wstring> history{L"first", L"second"};
    ReplLineEditor editor;

    editor.insert(L'x');
    BOOST_TEST(!editor.previous(history));
    BOOST_TEST(ascii(editor.text()) == "x");
    BOOST_TEST(editor.cancel());
    BOOST_TEST(editor.text().empty());

    BOOST_TEST(editor.previous(history));
    BOOST_TEST(ascii(editor.text()) == "second");
    BOOST_TEST(editor.previous(history));
    BOOST_TEST(ascii(editor.text()) == "first");
    BOOST_TEST(editor.next(history));
    BOOST_TEST(ascii(editor.text()) == "second");
    BOOST_TEST(editor.next(history));
    BOOST_TEST(editor.text().empty());

    BOOST_TEST(editor.previous(history));
    BOOST_TEST(editor.left());
    BOOST_TEST(editor.right());
    BOOST_TEST(editor.left());
    editor.insert(L'!');
    BOOST_TEST(ascii(editor.text()) == "secon!d");
    editor.home();
    BOOST_TEST(editor.erase());
    editor.end();
    BOOST_TEST(editor.backspace());
    BOOST_TEST(ascii(editor.text()) == "econ!");
    BOOST_TEST(editor.cancel());
    BOOST_TEST(!editor.cancel());
}

BOOST_AUTO_TEST_CASE(editing_a_history_entry_exits_navigation) {
    using texsolve::cli::ReplLineEditor;

    const std::vector<std::wstring> history{L"one", L"two"};
    ReplLineEditor editor;
    BOOST_TEST(editor.previous(history));
    BOOST_TEST(ascii(editor.text()) == "two");
    editor.insert(L'!');
    BOOST_TEST(ascii(editor.text()) == "two!");
    BOOST_TEST(!editor.previous(history));
    BOOST_TEST(!editor.next(history));
    BOOST_TEST(ascii(editor.text()) == "two!");

    BOOST_TEST(editor.cancel());
    BOOST_TEST(editor.previous(history));
    BOOST_TEST(editor.backspace());
    BOOST_TEST(!editor.previous(history));
    BOOST_TEST(!editor.next(history));
    BOOST_TEST(ascii(editor.text()) == "tw");

    BOOST_TEST(editor.cancel());
    BOOST_TEST(editor.previous(history));
    editor.home();
    BOOST_TEST(editor.erase());
    BOOST_TEST(!editor.next(history));
    BOOST_TEST(ascii(editor.text()) == "wo");
}

BOOST_AUTO_TEST_CASE(handles_surrogate_pairs) {
    using texsolve::cli::ReplLineEditor;

    ReplLineEditor unicode;
    unicode.insert(static_cast<wchar_t>(0xD83D));
    unicode.insert(static_cast<wchar_t>(0xDE00));
    BOOST_TEST(unicode.left());
    BOOST_TEST(unicode.cursor() == 0);
    BOOST_TEST(unicode.right());
    BOOST_TEST(unicode.cursor() == 2);
    BOOST_TEST(unicode.backspace());
    BOOST_TEST(unicode.text().empty());
}
