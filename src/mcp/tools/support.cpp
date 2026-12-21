#include "texsolve/mcp/tools/support.hpp"

namespace texsolve::mcp::tools {

    namespace {
        std::string_view text_of(texsolve_string_view view) {
            if (view.data == nullptr || view.size == 0)
                return {};
            return {view.data, view.size};
        }

        template <std::size_t N>
        std::string_view lookup_name(
            const std::array<NameEntry, N> & entries,
            std::int32_t value,
            std::string_view fallback
        ) {
            for (const auto & entry : entries) {
                if (entry.value == value)
                    return entry.name;
            }
            return fallback;
        }
    } // namespace

    std::string string_of(texsolve_string_view view) {
        return std::string(text_of(view));
    }

    std::string_view result_kind_name(std::int32_t kind) {
        return lookup_name(kResultKindNames, kind, "unknown");
    }

    namespace {

        constexpr std::array<NameEntry, 15> kStatusNames{
            {
             {TEXSOLVE_STATUS_OK, "OK"},
             {TEXSOLVE_STATUS_INVALID_ARGUMENT, "INVALID_ARGUMENT"},
             {TEXSOLVE_STATUS_ABI_MISMATCH, "ABI_MISMATCH"},
             {TEXSOLVE_STATUS_INVALID_UTF8, "INVALID_UTF8"},
             {TEXSOLVE_STATUS_PARSE_ERROR, "PARSE_ERROR"},
             {TEXSOLVE_STATUS_SEMANTIC_ERROR, "SEMANTIC_ERROR"},
             {TEXSOLVE_STATUS_OPERATION_MISMATCH, "OPERATION_MISMATCH"},
             {TEXSOLVE_STATUS_UNSUPPORTED, "UNSUPPORTED"},
             {TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION, "NO_ANALYTIC_SOLUTION"},
             {TEXSOLVE_STATUS_BACKEND_UNAVAILABLE, "BACKEND_UNAVAILABLE"},
             {TEXSOLVE_STATUS_BACKEND_UNSUPPORTED, "BACKEND_UNSUPPORTED"},
             {TEXSOLVE_STATUS_NOT_CONVERGED, "NOT_CONVERGED"},
             {TEXSOLVE_STATUS_RESOURCE_LIMIT, "RESOURCE_LIMIT"},
             {TEXSOLVE_STATUS_DEADLINE_EXCEEDED, "DEADLINE_EXCEEDED"},
             {TEXSOLVE_STATUS_INTERNAL_ERROR, "INTERNAL_ERROR"},
             }
        };

        constexpr std::array<NameEntry, 3> kSeverityNames{
            {
             {TEXSOLVE_SEVERITY_INFO, "info"},
             {TEXSOLVE_SEVERITY_WARNING, "warning"},
             {TEXSOLVE_SEVERITY_ERROR, "error"},
             }
        };

        constexpr std::array<NameEntry, 25> kDiagnosticCodeNames{
            {
             {TEXSOLVE_DIAGNOSTIC_NONE, "none"},
             {TEXSOLVE_DIAGNOSTIC_INVALID_UTF8, "invalid_utf8"},
             {TEXSOLVE_DIAGNOSTIC_UNKNOWN_COMMAND, "unknown_command"},
             {TEXSOLVE_DIAGNOSTIC_UNEXPECTED_TOKEN, "unexpected_token"},
             {TEXSOLVE_DIAGNOSTIC_TRAILING_INPUT, "trailing_input"},
             {TEXSOLVE_DIAGNOSTIC_INVALID_SPAN, "invalid_span"},
             {TEXSOLVE_DIAGNOSTIC_UNKNOWN_NAME, "unknown_name"},
             {TEXSOLVE_DIAGNOSTIC_DUPLICATE_NAME, "duplicate_name"},
             {TEXSOLVE_DIAGNOSTIC_ARITY_MISMATCH, "arity_mismatch"},
             {TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR, "domain_error"},
             {TEXSOLVE_DIAGNOSTIC_DIMENSION_MISMATCH, "dimension_mismatch"},
             {TEXSOLVE_DIAGNOSTIC_SINGULAR_MATRIX, "singular_matrix"},
             {TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM, "incomplete_problem"},
             {TEXSOLVE_DIAGNOSTIC_OPERATION_CONFLICT, "operation_conflict"},
             {TEXSOLVE_DIAGNOSTIC_INPUT_LIMIT, "input_limit"},
             {TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT, "nesting_limit"},
             {TEXSOLVE_DIAGNOSTIC_AST_NODE_LIMIT, "ast_node_limit"},
             {TEXSOLVE_DIAGNOSTIC_ITERATION_LIMIT, "iteration_limit"},
             {TEXSOLVE_DIAGNOSTIC_PRECISION_LIMIT, "precision_limit"},
             {TEXSOLVE_DIAGNOSTIC_DEADLINE, "deadline"},
             {TEXSOLVE_DIAGNOSTIC_BACKEND_MISSING, "backend_missing"},
             {TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY, "backend_capability"},
             {TEXSOLVE_DIAGNOSTIC_NOT_CONVERGED, "not_converged"},
             {TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE, "numerical_failure"},
             {TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION, "internal_exception"},
             }
        };

    } // namespace

    std::string_view status_name(texsolve_status status) {
        return lookup_name(kStatusNames, status, "UNKNOWN_STATUS");
    }

    std::string_view severity_name(std::int32_t severity) {
        return lookup_name(kSeverityNames, severity, "info");
    }

    std::string_view diagnostic_code_name(std::int32_t code) {
        return lookup_name(kDiagnosticCodeNames, code, "unknown_code");
    }

} // namespace texsolve::mcp::tools
