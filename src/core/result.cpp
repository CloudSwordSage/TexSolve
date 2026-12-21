#include "texsolve/core/result.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "texsolve/i18n/translation.hpp"
#include "texsolve/solver/api.hpp"

namespace texsolve::core {

    std::unique_ptr<texsolve_result> make_node(
        int32_t kind,
        std::string name,
        std::string exact
    ) {
        auto node = std::make_unique<texsolve_result>();
        node->kind = kind;
        node->name = std::move(name);
        node->exact = std::move(exact);
        return node;
    }

    namespace {
        void append_integer(
            texsolve_result & parent,
            const char * name,
            uint32_t value
        ) {
            parent.children.push_back(
                make_node(TEXSOLVE_RESULT_INTEGER, name, std::to_string(value))
            );
        }
    } // namespace

    void append_real(
        texsolve_result & parent,
        const char * name,
        std::string value
    ) {
        parent.children.push_back(
            make_node(TEXSOLVE_RESULT_REAL, name, std::move(value))
        );
    }

    namespace {
        const char * backend_name(
            int32_t value,
            const char * first,
            const char * second
        ) {
            return value == 0 ? "auto" : (value == 1 ? first : second);
        }

        void append_config_settings(
            texsolve_result & settings,
            const Config & config
        ) {
            append_integer(
                settings,
                "precision_digits",
                config.precision_digits
            );
            append_integer(settings, "max_iterations", config.max_iterations);
            append_integer(settings, "deadline_ms", config.deadline_ms);
            append_integer(settings, "max_input_bytes", config.max_input_bytes);
            append_integer(
                settings,
                "max_nesting_depth",
                config.max_nesting_depth
            );
            append_integer(settings, "max_ast_nodes", config.max_ast_nodes);
            settings.children.push_back(make_node(
                TEXSOLVE_RESULT_SYMBOLIC,
                "symbolic_backend",
                backend_name(config.symbolic_backend, "symengine", "ginac")
            ));
            settings.children.push_back(make_node(
                TEXSOLVE_RESULT_SYMBOLIC,
                "linear_algebra_backend",
                backend_name(
                    config.linear_algebra_backend,
                    "eigen",
                    "armadillo"
                )
            ));
            settings.children.push_back(make_node(
                TEXSOLVE_RESULT_SYMBOLIC,
                "integration_backend",
                backend_name(config.integration_backend, "gsl", "boost_math")
            ));
            settings.children.push_back(make_node(
                TEXSOLVE_RESULT_SYMBOLIC,
                "optimization_backend",
                backend_name(config.optimization_backend, "ceres", "nlopt")
            ));
        }
    } // namespace

    std::unique_ptr<texsolve_result> make_snapshot(
        const texsolve_context & context
    ) {
        auto root = make_node(TEXSOLVE_RESULT_MAPPING);
        auto variables = make_node(TEXSOLVE_RESULT_MAPPING, "variables");
        for (const auto & [name, value] : context.variables) {
            variables->children.push_back(
                make_node(TEXSOLVE_RESULT_SYMBOLIC, name, value)
            );
        }
        root->children.push_back(std::move(variables));
        auto functions = make_node(TEXSOLVE_RESULT_MAPPING, "functions");
        for (const auto & [name, definition] : context.functions) {
            auto function = make_node(TEXSOLVE_RESULT_MAPPING, name);
            auto parameters = make_node(TEXSOLVE_RESULT_LIST, "parameters");
            for (const auto & parameter : definition.parameters) {
                parameters->children.push_back(
                    make_node(TEXSOLVE_RESULT_SYMBOLIC, {}, parameter)
                );
            }
            function->children.push_back(std::move(parameters));
            function->children.push_back(
                make_node(TEXSOLVE_RESULT_SYMBOLIC, "body", definition.body)
            );
            functions->children.push_back(std::move(function));
        }
        root->children.push_back(std::move(functions));
        auto settings = make_node(TEXSOLVE_RESULT_MAPPING, "config");
        append_config_settings(*settings, context.config);
        root->children.push_back(std::move(settings));
        return root;
    }

    namespace {
        texsolve_result * build_error_result(
            texsolve_status status,
            int32_t diagnostic_code,
            std::string message,
            std::size_t begin_byte,
            std::size_t end_byte,
            std::string backend
        ) {
            auto result = make_node(TEXSOLVE_RESULT_NONE);
            result->status = status;
            result->backend = std::move(backend);
            result->diagnostics.push_back(
                {TEXSOLVE_SEVERITY_ERROR,
                 diagnostic_code,
                 begin_byte,
                 end_byte,
                 texsolve::i18n::translate(message)}
            );
            return result.release();
        }
    } // namespace

    std::unique_ptr<texsolve_result> make_error(
        texsolve_status status,
        const texsolve::ParseOutput & parsed
    ) {
        auto result = make_node(TEXSOLVE_RESULT_NONE);
        result->status = status;
        result->diagnostics.push_back(
            {TEXSOLVE_SEVERITY_ERROR,
             parsed.diagnostic_code,
             parsed.error_begin,
             parsed.error_end,
             texsolve::i18n::translate(parsed.message)}
        );
        return result;
    }

    std::unique_ptr<texsolve_result> make_diagnostic_error(
        texsolve_status status,
        int32_t diagnostic_code,
        std::string message,
        std::size_t begin_byte,
        std::size_t end_byte,
        std::string backend
    ) {
        return std::unique_ptr<texsolve_result>(build_error_result(
            status,
            diagnostic_code,
            std::move(message),
            begin_byte,
            end_byte,
            std::move(backend)
        ));
    }

    void clamp_diagnostic_spans(
        texsolve_result & result,
        std::size_t input_bytes
    ) {
        for (auto & diagnostic : result.diagnostics) {
            if (diagnostic.begin_byte > input_bytes)
                diagnostic.begin_byte = input_bytes;
            if (diagnostic.end_byte < diagnostic.begin_byte)
                diagnostic.end_byte = diagnostic.begin_byte;
            if (diagnostic.end_byte > input_bytes)
                diagnostic.end_byte = input_bytes;
        }
        for (auto & child : result.children)
            clamp_diagnostic_spans(*child, input_bytes);
        if (result.metadata)
            clamp_diagnostic_spans(*result.metadata, input_bytes);
    }

    texsolve_status fail_result(
        texsolve_result ** out,
        texsolve_status status,
        int32_t code,
        std::string message
    ) noexcept {
        try {
            texsolve::ParseOutput error;
            error.message = std::move(message);
            error.diagnostic_code = code;
            *out = make_error(status, error).release();
            return status;
        } catch (...) {
            return TEXSOLVE_STATUS_INTERNAL_ERROR;
        }
    }

    bool valid_view(texsolve_string_view view) {
        return view.data != nullptr || view.size == 0;
    }

    bool checked_add(std::size_t value, std::size_t & total) {
        if (value > std::numeric_limits<std::size_t>::max() - total)
            return false;
        total += value;
        return true;
    }

    void attach_metadata(texsolve_result & result, uint32_t precision) {
        result.metadata = make_node(TEXSOLVE_RESULT_METADATA);
        append_integer(*result.metadata, "precision_digits", precision);
    }

    std::unique_ptr<texsolve_result> from_solver(
        const texsolve::SolverNode & source
    ) {
        auto result = make_node(source.kind, source.name, source.exact);
        result->approximation = source.approximation;
        result->backend = source.backend;
        for (const auto & child : source.children) {
            result->children.push_back(from_solver(child));
        }
        if (!source.metadata.empty()) {
            result->metadata = make_node(TEXSOLVE_RESULT_METADATA);
            for (const auto & item : source.metadata) {
                result->metadata->children.push_back(from_solver(item));
            }
        }
        return result;
    }

    void link_tree(texsolve_result & node, const texsolve_result * parent) {
        node.parent = parent;
        for (auto & child : node.children)
            link_tree(*child, &node);
        if (node.metadata)
            link_tree(*node.metadata, &node);
    }

    std::string source_of(std::string_view input, const texsolve::Node & node) {
        if (node.end < node.begin || node.end > input.size())
            return {};
        return std::string(input.substr(node.begin, node.end - node.begin));
    }

    bool contains_call(const texsolve::Node & node, std::string_view name) {
        if (node.kind == texsolve::NodeKind::Call && node.text == name)
            return true;
        return std::any_of(
            node.children.begin(),
            node.children.end(),
            [&](const auto & child) { return contains_call(child, name); }
        );
    }

} // namespace texsolve::core
