#include "texsolve/cli/execute.hpp"

#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>

#include "texsolve/cli/render.hpp"

namespace texsolve::cli {

    namespace {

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

    } // namespace

    int execute(
        texsolve_context * context,
        std::string_view input,
        int operation,
        bool debug
    ) {
        texsolve_request request{};
        request.struct_size = sizeof(request);
        request.abi_version = TEXSOLVE_ABI_VERSION;
        request.operation = operation;
        request.latex = {input.data(), input.size()};
        if (debug) {
            texsolve_result * ast_result = nullptr;
            const auto debug_status =
                texsolve_debug_ast(context, &request, &ast_result);
            if (debug_status == TEXSOLVE_STATUS_OK && ast_result != nullptr) {
                const auto ast = text(texsolve_result_exact_latex(ast_result));
                if (!ast.empty())
                    std::cerr << ast;
            }
            texsolve_result_destroy(ast_result);
        }
        texsolve_result * result = nullptr;
        const auto status = texsolve_execute(context, &request, &result);
        if (status == TEXSOLVE_STATUS_OK && result != nullptr) {
            print_result(result);
            print_metadata(result, "domain");
            if (text(texsolve_result_exact_latex(result)).empty() &&
                !text(texsolve_result_approximation(result)).empty()) {
                const auto backend = text(texsolve_result_backend(result));
                if (!backend.empty()) {
                    std::cout << translate_format_message(
                        "  backend: {0}\n",
                        {backend}
                    );
                }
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

} // namespace texsolve::cli
