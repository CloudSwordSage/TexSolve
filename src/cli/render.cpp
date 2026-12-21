#include "texsolve/cli/render.hpp"

#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>

#include "texsolve/i18n/translation.hpp"

namespace texsolve::cli {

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

    std::string text(texsolve_string_view view) {
        return view.data == nullptr ? std::string{}
                                    : std::string(view.data, view.size);
    }

    namespace {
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
    } // namespace

    void print_result(const texsolve_result * result, std::size_t indent) {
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

} // namespace texsolve::cli
