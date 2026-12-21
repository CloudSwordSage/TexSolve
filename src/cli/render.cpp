#include "texsolve/cli/render.hpp"

#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>

namespace texsolve::cli {

    std::string translate_message(std::string_view message) {
        const texsolve_string_view id{message.data(), message.size()};
        std::size_t required = 0;
        auto status = texsolve_translate_message(id, nullptr, 0, &required);
        if (status != TEXSOLVE_STATUS_OK &&
            status != TEXSOLVE_STATUS_RESOURCE_LIMIT) {
            return std::string(message);
        }
        std::string translated(required + 1, '\0');
        status = texsolve_translate_message(
            id,
            translated.data(),
            translated.size(),
            &required
        );
        if (status != TEXSOLVE_STATUS_OK)
            return std::string(message);
        translated.resize(required);
        return translated;
    }

    std::string translate_format_message(
        std::string_view message,
        std::initializer_list<std::string> args
    ) {
        std::string result = translate_message(message);
        std::size_t index = 0;
        for (const auto & argument : args) {
            const std::string marker = "{" + std::to_string(index++) + "}";
            for (std::size_t position = result.find(marker);
                 position != std::string::npos;
                 position = result.find(marker, position + argument.size())) {
                result.replace(position, marker.size(), argument);
            }
        }
        return result;
    }

    void print_help() {
        std::cout << translate_message(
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
        std::cout << translate_message(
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
        std::cout << translate_message(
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
        const texsolve_result * find_named_child(
            const texsolve_result * result,
            std::string_view name
        ) {
            for (std::size_t index = 0;
                 index < texsolve_result_child_count(result);
                 ++index) {
                const auto * child = texsolve_result_child(result, index);
                if (text(texsolve_result_name(child)) == name)
                    return child;
            }
            return nullptr;
        }

        std::string kind_name(int32_t kind) {
            switch (kind) {
                case TEXSOLVE_RESULT_LIST:
                    return translate_message("list");
                case TEXSOLVE_RESULT_MAPPING:
                    return translate_message("mapping");
                case TEXSOLVE_RESULT_MATRIX:
                    return translate_message("matrix");
                case TEXSOLVE_RESULT_ROOT_SET:
                    return translate_message("roots");
                case TEXSOLVE_RESULT_ROOT:
                    return translate_message("root");
                case TEXSOLVE_RESULT_OPTIMUM:
                    return translate_message("optimum");
                case TEXSOLVE_RESULT_TRAJECTORY:
                    return translate_message("trajectory");
                case TEXSOLVE_RESULT_SAMPLE:
                    return translate_message("sample");
                default:
                    return translate_message("value");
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
        const auto status = texsolve_context_snapshot(context, &snapshot);
        if (status != TEXSOLVE_STATUS_OK || snapshot == nullptr) {
            texsolve_result_destroy(snapshot);
            std::cerr << translate_message("failed to list definitions\n");
            return;
        }
        const auto * variables = find_named_child(snapshot, "variables");
        const auto * functions = find_named_child(snapshot, "functions");
        if (variables == nullptr || functions == nullptr) {
            texsolve_result_destroy(snapshot);
            std::cerr << translate_message(
                "snapshot is missing definition collections\n"
            );
            return;
        }
        std::cout << translate_format_message(
            "{0} variables, {1} functions\n",
            {std::to_string(texsolve_result_child_count(variables)),
             std::to_string(texsolve_result_child_count(functions))}
        );
        texsolve_result_destroy(snapshot);
    }

} // namespace texsolve::cli
