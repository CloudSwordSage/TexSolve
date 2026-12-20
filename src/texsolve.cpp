#include "common/texsolve.h"

#include "texsolve/evaluator.hpp"
#include "texsolve/i18n.hpp"
#include "texsolve/internal.hpp"
#include "texsolve/limits.hpp"
#include "texsolve/solver.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

    struct Config {
            uint32_t precision_digits = texsolve::kDefaultPrecisionDigits;
            uint32_t max_iterations = texsolve::kDefaultMaxIterations;
            uint32_t deadline_ms = texsolve::kDefaultDeadlineMs;
            uint32_t max_input_bytes = texsolve::kDefaultMaxInputBytes;
            uint32_t max_nesting_depth = texsolve::kDefaultMaxNestingDepth;
            uint32_t max_ast_nodes = texsolve::kDefaultMaxAstNodes;
            int32_t symbolic_backend = TEXSOLVE_SYMBOLIC_AUTO;
            int32_t linear_algebra_backend = TEXSOLVE_LINEAR_ALGEBRA_AUTO;
            int32_t integration_backend = TEXSOLVE_INTEGRATION_AUTO;
            int32_t optimization_backend = TEXSOLVE_OPTIMIZATION_AUTO;
    };

    struct DiagnosticStorage {
            int32_t severity = TEXSOLVE_SEVERITY_ERROR;
            int32_t code = TEXSOLVE_DIAGNOSTIC_NONE;
            size_t begin_byte = 0;
            size_t end_byte = 0;
            std::string message;
    };

    struct Definition {
            std::vector<std::string> parameters;
            std::string body;
    };

    struct DeadlineBudget {
            std::chrono::steady_clock::time_point started;
            uint32_t deadline_ms = 0;

            bool exceeded() const {
                const auto elapsed =
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - started
                    );
                return elapsed.count() >= deadline_ms;
            }

            uint32_t remaining_ms() const {
                const auto elapsed =
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - started
                    );
                return static_cast<uint32_t>(
                    deadline_ms -
                    std::min<int64_t>(deadline_ms, elapsed.count())
                );
            }

            std::chrono::steady_clock::time_point at() const {
                return started + std::chrono::milliseconds(deadline_ms);
            }
    };

    constexpr bool in_range(uint32_t value, uint32_t maximum) {
        return value == 0 || value <= maximum;
    }

    constexpr bool in_enum_range(int32_t value, int32_t maximum) {
        return value >= 0 && value <= maximum;
    }

    constexpr bool valid_config(const Config & config) {
        return in_range(
                   config.precision_digits,
                   texsolve::kPrecisionHardLimit
               ) &&
               in_range(config.max_iterations, texsolve::kIterationHardLimit) &&
               in_range(config.deadline_ms, texsolve::kDeadlineHardLimit) &&
               in_range(
                   config.max_input_bytes,
                   texsolve::kInputBytesHardLimit
               ) &&
               in_range(
                   config.max_nesting_depth,
                   texsolve::kNestingDepthHardLimit
               ) &&
               in_range(config.max_ast_nodes, texsolve::kAstNodeHardLimit) &&
               in_enum_range(
                   config.symbolic_backend,
                   TEXSOLVE_SYMBOLIC_GINAC
               ) &&
               in_enum_range(
                   config.linear_algebra_backend,
                   TEXSOLVE_LINEAR_ALGEBRA_ARMADILLO
               ) &&
               in_enum_range(
                   config.integration_backend,
                   TEXSOLVE_INTEGRATION_BOOST_MATH
               ) &&
               in_enum_range(
                   config.optimization_backend,
                   TEXSOLVE_OPTIMIZATION_NLOPT
               );
    }

    texsolve_string_view view_of(const std::string & value) {
        return {value.data(), value.size()};
    }

    std::unique_ptr<texsolve_result> make_node(
        int32_t kind,
        std::string name = {},
        std::string exact = {}
    );

} // namespace

struct texsolve_result {
        texsolve_status status = TEXSOLVE_STATUS_OK;
        int32_t kind = TEXSOLVE_RESULT_NONE;
        std::string name;
        std::string exact;
        std::string approximation;
        std::string backend;
        std::vector<std::unique_ptr<texsolve_result>> children;
        std::unique_ptr<texsolve_result> metadata;
        std::vector<DiagnosticStorage> diagnostics;
        const texsolve_result * parent = nullptr;
};

struct texsolve_context {
        Config config;
        std::map<std::string, std::string> variables;
        std::map<std::string, Definition> functions;
};

namespace {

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

    void append_integer(
        texsolve_result & parent,
        const char * name,
        uint32_t value
    ) {
        parent.children.push_back(
            make_node(TEXSOLVE_RESULT_INTEGER, name, std::to_string(value))
        );
    }

    void append_real(
        texsolve_result & parent,
        const char * name,
        std::string value
    ) {
        parent.children.push_back(
            make_node(TEXSOLVE_RESULT_REAL, name, std::move(value))
        );
    }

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
        append_integer(settings, "precision_digits", config.precision_digits);
        append_integer(settings, "max_iterations", config.max_iterations);
        append_integer(settings, "deadline_ms", config.deadline_ms);
        append_integer(settings, "max_input_bytes", config.max_input_bytes);
        append_integer(settings, "max_nesting_depth", config.max_nesting_depth);
        append_integer(settings, "max_ast_nodes", config.max_ast_nodes);
        settings.children.push_back(make_node(
            TEXSOLVE_RESULT_SYMBOLIC,
            "symbolic_backend",
            backend_name(config.symbolic_backend, "symengine", "ginac")
        ));
        settings.children.push_back(make_node(
            TEXSOLVE_RESULT_SYMBOLIC,
            "linear_algebra_backend",
            backend_name(config.linear_algebra_backend, "eigen", "armadillo")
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

    void link_tree(
        texsolve_result & node,
        const texsolve_result * parent = nullptr
    ) {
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

    bool is_linear_algebra_syntax(const texsolve::Node & root) {
        using texsolve::NodeKind;
        if (root.kind == NodeKind::Matrix)
            return true;
        if (root.kind == NodeKind::Binary) {
            return root.children[0].kind == NodeKind::Matrix ||
                   root.children[1].kind == NodeKind::Matrix;
        }
        if (root.kind != NodeKind::Call)
            return false;
        return root.text == "det" || root.text == "rank" ||
               root.text == "inv" || root.text == "eigenvalues" ||
               root.text == "eigenvectors";
    }

    bool operation_matches(int32_t operation, const texsolve::Node & root) {
        using texsolve::NodeKind;
        if (operation == TEXSOLVE_OPERATION_AUTO)
            return true;
        if (operation == TEXSOLVE_OPERATION_DEFINE) {
            return root.kind == NodeKind::Definition;
        }
        if (operation == TEXSOLVE_OPERATION_INTEGRATE) {
            return root.kind == NodeKind::Integral;
        }
        if (operation == TEXSOLVE_OPERATION_LIMIT)
            return root.kind == NodeKind::Limit;
        if (operation == TEXSOLVE_OPERATION_SUM) {
            return root.kind == NodeKind::Fold && root.text.starts_with("sum");
        }
        if (operation == TEXSOLVE_OPERATION_PRODUCT) {
            return root.kind == NodeKind::Fold &&
                   root.text.starts_with("product");
        }
        if (operation == TEXSOLVE_OPERATION_SOLVE) {
            return root.kind == NodeKind::Relation;
        }
        if (operation == TEXSOLVE_OPERATION_OPTIMIZE) {
            return root.kind == NodeKind::Optimization;
        }
        if (operation == TEXSOLVE_OPERATION_ODE_IVP)
            return root.kind == NodeKind::Ode;
        if (operation == TEXSOLVE_OPERATION_LINEAR_ALGEBRA) {
            return is_linear_algebra_syntax(root);
        }
        return root.kind != NodeKind::Definition &&
               root.kind != NodeKind::Relation &&
               root.kind != NodeKind::Optimization &&
               root.kind != NodeKind::Ode;
    }

    int32_t resolve_operation(int32_t requested, const texsolve::Node & root) {
        using texsolve::NodeKind;
        if (requested != TEXSOLVE_OPERATION_AUTO)
            return requested;
        if (root.kind == NodeKind::Derivative) {
            return TEXSOLVE_OPERATION_DIFFERENTIATE;
        }
        if (root.kind == NodeKind::Integral)
            return TEXSOLVE_OPERATION_INTEGRATE;
        if (root.kind == NodeKind::Fold) {
            return root.text.starts_with("sum") ? TEXSOLVE_OPERATION_SUM
                                                : TEXSOLVE_OPERATION_PRODUCT;
        }
        if (is_linear_algebra_syntax(root)) {
            return TEXSOLVE_OPERATION_LINEAR_ALGEBRA;
        }
        if (root.kind == NodeKind::Relation)
            return TEXSOLVE_OPERATION_SOLVE;
        if (root.kind == NodeKind::Optimization) {
            return TEXSOLVE_OPERATION_OPTIMIZE;
        }
        if (root.kind == NodeKind::Ode)
            return TEXSOLVE_OPERATION_ODE_IVP;
        return TEXSOLVE_OPERATION_EVALUATE;
    }

    texsolve::Node substitute(
        texsolve::Node node,
        const std::map<std::string, texsolve::Node> & arguments
    ) {
        if (node.kind == texsolve::NodeKind::Symbol) {
            const auto found = arguments.find(node.text);
            if (found != arguments.end())
                return found->second;
        }
        for (auto & child : node.children) {
            child = substitute(std::move(child), arguments);
        }
        return node;
    }

    uint64_t count_nodes(const texsolve::Node & node, uint64_t limit) {
        uint64_t count = 1;
        for (const auto & child : node.children) {
            const uint64_t child_count = count_nodes(child, limit);
            if (child_count > limit || count > limit - child_count) {
                return limit + 1;
            }
            count += child_count;
        }
        return count;
    }

    uint64_t substituted_node_count(
        const texsolve::Node & node,
        const std::map<std::string, texsolve::Node> & arguments,
        uint64_t limit
    ) {
        if (node.kind == texsolve::NodeKind::Symbol) {
            const auto found = arguments.find(node.text);
            if (found != arguments.end()) {
                return count_nodes(found->second, limit);
            }
        }
        uint64_t count = 1;
        for (const auto & child : node.children) {
            const uint64_t child_count =
                substituted_node_count(child, arguments, limit);
            if (child_count > limit || count > limit - child_count) {
                return limit + 1;
            }
            count += child_count;
        }
        return count;
    }

    uint64_t substituted_depth(
        const texsolve::Node & node,
        const std::map<std::string, texsolve::Node> & arguments,
        uint64_t limit
    ) {
        if (node.kind == texsolve::NodeKind::Symbol) {
            const auto found = arguments.find(node.text);
            if (found != arguments.end()) {
                uint64_t depth = 1;
                for (const auto & child : found->second.children) {
                    depth = std::max(
                        depth,
                        1 + substituted_depth(child, {}, limit)
                    );
                    if (depth > limit)
                        return limit + 1;
                }
                return depth;
            }
        }
        uint64_t depth = 1;
        for (const auto & child : node.children) {
            depth =
                std::max(depth, 1 + substituted_depth(child, arguments, limit));
            if (depth > limit)
                return limit + 1;
        }
        return depth;
    }

    struct FunctionExpansionContext {
            const std::map<std::string, Definition> & definitions;
            std::vector<std::string> & active;
            texsolve::ParseOutput & error;
            uint32_t max_depth = 0;
            uint32_t max_nodes = 0;
            uint64_t & node_count;
            std::chrono::steady_clock::time_point deadline;
    };

    bool expand_functions(
        texsolve::Node & node,
        FunctionExpansionContext & context
    );

    bool fail_expansion(
        FunctionExpansionContext & context,
        const texsolve::Node & node,
        std::string message,
        int32_t code
    ) {
        context.error.message = std::move(message);
        context.error.diagnostic_code = code;
        context.error.error_begin = node.begin;
        context.error.error_end = node.end;
        return false;
    }

    bool expand_function_call(
        texsolve::Node & node,
        FunctionExpansionContext & context
    ) {
        const auto found = context.definitions.find(node.text);
        if (found == context.definitions.end())
            return true;
        if (found->second.parameters.size() != node.children.size()) {
            return fail_expansion(
                context,
                node,
                "user function arity mismatch",
                TEXSOLVE_DIAGNOSTIC_ARITY_MISMATCH
            );
        }
        if (std::find(
                context.active.begin(),
                context.active.end(),
                node.text
            ) != context.active.end()) {
            return fail_expansion(
                context,
                node,
                "recursive user functions are unsupported",
                TEXSOLVE_DIAGNOSTIC_ARITY_MISMATCH
            );
        }
        if (context.active.size() >= context.max_depth) {
            return fail_expansion(
                context,
                node,
                "function expansion nesting limit exceeded",
                TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT
            );
        }
        auto body = texsolve::parse_for_debug(
            found->second.body,
            context.max_depth - static_cast<uint32_t>(context.active.size()),
            context.max_nodes
        );
        if (!body.ok) {
            context.error = std::move(body);
            return false;
        }
        std::map<std::string, texsolve::Node> arguments;
        for (std::size_t index = 0; index < node.children.size(); ++index) {
            arguments.emplace(
                found->second.parameters[index],
                node.children[index]
            );
        }
        const uint64_t current_count = count_nodes(node, context.max_nodes);
        const uint64_t replacement_count =
            substituted_node_count(body.root, arguments, context.max_nodes);
        if (substituted_depth(body.root, arguments, context.max_depth + 1) >
            static_cast<uint64_t>(context.max_depth) + 1) {
            return fail_expansion(
                context,
                node,
                "function expansion nesting limit exceeded",
                TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT
            );
        }
        if (current_count > context.node_count ||
            replacement_count > context.max_nodes ||
            context.node_count - current_count >
                context.max_nodes - replacement_count) {
            return fail_expansion(
                context,
                node,
                "AST node limit exceeded during function expansion",
                TEXSOLVE_DIAGNOSTIC_AST_NODE_LIMIT
            );
        }
        context.node_count =
            context.node_count - current_count + replacement_count;
        node = substitute(std::move(body.root), arguments);
        context.active.push_back(found->first);
        const bool expanded = expand_functions(node, context);
        context.active.pop_back();
        return expanded;
    }

    bool expand_functions(
        texsolve::Node & node,
        FunctionExpansionContext & context
    ) {
        if (std::chrono::steady_clock::now() >= context.deadline) {
            context.error.message =
                "request deadline exceeded during function expansion";
            context.error.diagnostic_code = TEXSOLVE_DIAGNOSTIC_DEADLINE;
            context.error.error_begin = node.begin;
            context.error.error_end = node.end;
            return false;
        }
        for (auto & child : node.children) {
            if (!expand_functions(child, context))
                return false;
        }
        if (node.kind != texsolve::NodeKind::Call)
            return true;
        return expand_function_call(node, context);
    }

    texsolve_status status_from_parse_error(int32_t code) {
        if (code == TEXSOLVE_DIAGNOSTIC_INVALID_UTF8) {
            return TEXSOLVE_STATUS_INVALID_UTF8;
        }
        if (code == TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT ||
            code == TEXSOLVE_DIAGNOSTIC_AST_NODE_LIMIT) {
            return TEXSOLVE_STATUS_RESOURCE_LIMIT;
        }
        if (code == TEXSOLVE_DIAGNOSTIC_DUPLICATE_NAME ||
            code == TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM) {
            return TEXSOLVE_STATUS_SEMANTIC_ERROR;
        }
        return TEXSOLVE_STATUS_PARSE_ERROR;
    }

    texsolve_status status_from_expansion_error(int32_t code) {
        if (code == TEXSOLVE_DIAGNOSTIC_DEADLINE) {
            return TEXSOLVE_STATUS_DEADLINE_EXCEEDED;
        }
        if (code == TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT ||
            code == TEXSOLVE_DIAGNOSTIC_AST_NODE_LIMIT) {
            return TEXSOLVE_STATUS_RESOURCE_LIMIT;
        }
        return TEXSOLVE_STATUS_SEMANTIC_ERROR;
    }

    texsolve_status validate_request(const texsolve_request & request) {
        if (!valid_view(request.latex))
            return TEXSOLVE_STATUS_INVALID_ARGUMENT;
        if (request.operation < TEXSOLVE_OPERATION_AUTO ||
            request.operation > TEXSOLVE_OPERATION_DEFINE) {
            return TEXSOLVE_STATUS_INVALID_ARGUMENT;
        }
        if (!in_enum_range(request.symbolic_backend, TEXSOLVE_SYMBOLIC_GINAC) ||
            !in_enum_range(
                request.linear_algebra_backend,
                TEXSOLVE_LINEAR_ALGEBRA_ARMADILLO
            ) ||
            !in_enum_range(
                request.integration_backend,
                TEXSOLVE_INTEGRATION_BOOST_MATH
            ) ||
            !in_enum_range(
                request.optimization_backend,
                TEXSOLVE_OPTIMIZATION_NLOPT
            ) ||
            !in_enum_range(
                request.optimization_kind,
                TEXSOLVE_OPTIMIZATION_KIND_LEAST_SQUARES
            )) {
            return TEXSOLVE_STATUS_INVALID_ARGUMENT;
        }
        if ((request.binding_count != 0 && request.bindings == nullptr) ||
            (request.binding_count != 0 &&
             request.binding_stride < TEXSOLVE_BINDING_V1_SIZE) ||
            (request.binding_count != 0 &&
             request.binding_stride > std::numeric_limits<std::size_t>::max() /
                                          request.binding_count)) {
            return TEXSOLVE_STATUS_INVALID_ARGUMENT;
        }
        if ((request.residual_count != 0 && request.residuals == nullptr) ||
            request.residual_count > std::numeric_limits<std::size_t>::max() /
                                         sizeof(texsolve_string_view)) {
            return TEXSOLVE_STATUS_INVALID_ARGUMENT;
        }
        return TEXSOLVE_STATUS_OK;
    }

    texsolve_status check_request_limits(
        const texsolve_request & request,
        texsolve_result ** out
    ) {
        if (request.precision_digits > texsolve::kPrecisionHardLimit) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_PRECISION_LIMIT,
                "precision limit exceeded"
            );
        }
        if (request.max_iterations > texsolve::kIterationHardLimit) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_ITERATION_LIMIT,
                "iteration limit exceeded"
            );
        }
        if (request.deadline_ms > texsolve::kDeadlineHardLimit) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_DEADLINE,
                "deadline limit exceeded"
            );
        }
        if (request.max_input_bytes > texsolve::kInputBytesHardLimit) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_INPUT_LIMIT,
                "input byte limit exceeded"
            );
        }
        if (request.max_nesting_depth > texsolve::kNestingDepthHardLimit) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT,
                "nesting limit exceeded"
            );
        }
        if (request.max_ast_nodes > texsolve::kAstNodeHardLimit) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_AST_NODE_LIMIT,
                "AST node limit exceeded"
            );
        }
        return TEXSOLVE_STATUS_OK;
    }

    Config effective_config(
        const texsolve_context & context,
        const texsolve_request & request
    ) {
        return Config{
            request.precision_digits ? request.precision_digits
                                     : context.config.precision_digits,
            request.max_iterations ? request.max_iterations
                                   : context.config.max_iterations,
            request.deadline_ms ? request.deadline_ms
                                : context.config.deadline_ms,
            request.max_input_bytes ? request.max_input_bytes
                                    : context.config.max_input_bytes,
            request.max_nesting_depth ? request.max_nesting_depth
                                      : context.config.max_nesting_depth,
            request.max_ast_nodes ? request.max_ast_nodes
                                  : context.config.max_ast_nodes,
            request.symbolic_backend ? request.symbolic_backend
                                     : context.config.symbolic_backend,
            request.linear_algebra_backend
                ? request.linear_algebra_backend
                : context.config.linear_algebra_backend,
            request.integration_backend ? request.integration_backend
                                        : context.config.integration_backend,
            request.optimization_backend ? request.optimization_backend
                                         : context.config.optimization_backend
        };
    }

    struct BindingCollection {
            std::map<std::string, texsolve::Node> bindings;
            std::map<std::string, texsolve::Node> lower_bounds;
            std::map<std::string, texsolve::Node> upper_bounds;
    };

    struct RequestExecutionParams {
            texsolve_context & context;
            const texsolve_request & request;
            const Config & effective;
            const DeadlineBudget & deadline;
            std::string_view latex;
    };

    struct RequestExecution {
            explicit RequestExecution(const RequestExecutionParams & params)
                : context(params.context), request(params.request),
                  effective(params.effective), deadline(params.deadline),
                  latex(params.latex) {
            }

            texsolve_context & context;
            const texsolve_request & request;
            const Config & effective;
            const DeadlineBudget & deadline;
            std::string_view latex;
            texsolve::ParseOutput parsed;
            BindingCollection bindings;
            std::vector<texsolve::Node> residuals;
            std::size_t input_bytes = 0;
            int32_t optimization_kind = 0;
            bool residual_only = false;
            bool definition = false;
    };

    bool valid_binding_utf8(texsolve_string_view view) {
        return texsolve::is_valid_utf8(
            std::string_view(view.data == nullptr ? "" : view.data, view.size)
        );
    }

    texsolve_status validate_binding_inputs(
        const texsolve_binding & binding,
        std::size_t & input_bytes,
        uint32_t input_limit,
        texsolve_result ** out
    ) {
        if (binding.struct_size < TEXSOLVE_BINDING_V1_SIZE ||
            !valid_view(binding.name) || !valid_view(binding.value_latex) ||
            !valid_view(binding.lower_latex) ||
            !valid_view(binding.upper_latex)) {
            return TEXSOLVE_STATUS_INVALID_ARGUMENT;
        }
        if (!checked_add(binding.name.size, input_bytes) ||
            !checked_add(binding.value_latex.size, input_bytes) ||
            !checked_add(binding.lower_latex.size, input_bytes) ||
            !checked_add(binding.upper_latex.size, input_bytes)) {
            return TEXSOLVE_STATUS_INVALID_ARGUMENT;
        }
        if (input_bytes > input_limit) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_INPUT_LIMIT,
                "aggregate input byte limit exceeded"
            );
        }
        const std::string_view name_view(binding.name.data, binding.name.size);
        if (!texsolve::is_valid_utf8(name_view)) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_INVALID_UTF8,
                TEXSOLVE_DIAGNOSTIC_INVALID_UTF8,
                "binding name is not valid UTF-8"
            );
        }
        if (!valid_binding_utf8(binding.value_latex) ||
            !valid_binding_utf8(binding.lower_latex) ||
            !valid_binding_utf8(binding.upper_latex)) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_INVALID_UTF8,
                TEXSOLVE_DIAGNOSTIC_INVALID_UTF8,
                "binding expression is not valid UTF-8"
            );
        }
        return TEXSOLVE_STATUS_OK;
    }

    texsolve_status parse_binding_name(
        const texsolve_binding & binding,
        const Config & effective,
        std::string & name,
        texsolve_result ** out
    ) {
        const std::string_view name_view(binding.name.data, binding.name.size);
        const auto name_ast = texsolve::parse_for_debug(
            name_view,
            effective.max_nesting_depth,
            effective.max_ast_nodes
        );
        const bool plain_symbol =
            name_view.size() == 1 &&
            std::isalpha(static_cast<unsigned char>(name_view.front()));
        const bool command_symbol =
            name_view.starts_with("\\") && name_ast.ok &&
            name_ast.root.text == name_view && name_view != "\\pi" &&
            name_view != "\\infty";
        if (!name_ast.ok || name_ast.root.kind != texsolve::NodeKind::Symbol ||
            (!plain_symbol && !command_symbol)) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_SEMANTIC_ERROR,
                TEXSOLVE_DIAGNOSTIC_DUPLICATE_NAME,
                "binding name must be one scalar symbol"
            );
        }
        name.assign(name_view);
        return TEXSOLVE_STATUS_OK;
    }

    texsolve_status parse_binding_bounds(
        RequestExecution & exec,
        const texsolve_binding & binding,
        const std::string & name,
        texsolve_result ** out
    ) {
        const auto add_bound = [&](texsolve_string_view view, auto & bounds) {
            if (view.size == 0)
                return true;
            auto parsed_bound = texsolve::parse_for_debug(
                std::string_view(view.data, view.size),
                exec.effective.max_nesting_depth,
                exec.effective.max_ast_nodes
            );
            return parsed_bound.ok &&
                   bounds.emplace(name, std::move(parsed_bound.root)).second;
        };
        if (!add_bound(binding.lower_latex, exec.bindings.lower_bounds) ||
            !add_bound(binding.upper_latex, exec.bindings.upper_bounds)) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_SEMANTIC_ERROR,
                TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR,
                "binding bounds must be valid scalar expressions"
            );
        }
        return TEXSOLVE_STATUS_OK;
    }

    texsolve_status parse_binding_value(
        RequestExecution & exec,
        const texsolve_binding & binding,
        const std::string & name,
        texsolve_result ** out
    ) {
        const std::string_view value(
            binding.value_latex.data,
            binding.value_latex.size
        );
        auto value_ast = texsolve::parse_for_debug(
            value,
            exec.effective.max_nesting_depth,
            exec.effective.max_ast_nodes
        );
        if (!value_ast.ok ||
            value_ast.root.kind == texsolve::NodeKind::Definition ||
            !exec.bindings.bindings.emplace(name, std::move(value_ast.root))
                 .second) {
            texsolve::ParseOutput error;
            error.message = "binding names must be unique scalar symbols";
            error.diagnostic_code = TEXSOLVE_DIAGNOSTIC_DUPLICATE_NAME;
            *out = make_error(TEXSOLVE_STATUS_SEMANTIC_ERROR, error).release();
            return TEXSOLVE_STATUS_SEMANTIC_ERROR;
        }
        return parse_binding_bounds(exec, binding, name, out);
    }

    texsolve_status parse_bindings(
        RequestExecution & exec,
        texsolve_result ** out
    ) {
        if (!exec.definition) {
            for (const auto & [name, value] : exec.context.variables) {
                auto binding = texsolve::parse_for_debug(
                    value,
                    exec.effective.max_nesting_depth,
                    exec.effective.max_ast_nodes
                );
                if (binding.ok) {
                    exec.bindings.bindings.emplace(
                        name,
                        std::move(binding.root)
                    );
                }
            }
        }
        const auto * binding_bytes =
            reinterpret_cast<const unsigned char *>(exec.request.bindings);
        for (std::size_t index = 0; index < exec.request.binding_count;
             ++index) {
            const auto * binding = reinterpret_cast<const texsolve_binding *>(
                binding_bytes + index * exec.request.binding_stride
            );
            if (const auto status = validate_binding_inputs(
                    *binding,
                    exec.input_bytes,
                    exec.effective.max_input_bytes,
                    out
                );
                status != TEXSOLVE_STATUS_OK) {
                return status;
            }
            std::string name;
            if (const auto status =
                    parse_binding_name(*binding, exec.effective, name, out);
                status != TEXSOLVE_STATUS_OK) {
                return status;
            }
            if (const auto status =
                    parse_binding_value(exec, *binding, name, out);
                status != TEXSOLVE_STATUS_OK) {
                return status;
            }
            if (exec.deadline.exceeded()) {
                return fail_result(
                    out,
                    TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                    TEXSOLVE_DIAGNOSTIC_DEADLINE,
                    "request deadline exceeded"
                );
            }
        }
        return TEXSOLVE_STATUS_OK;
    }

    texsolve_status parse_residual_entry(
        RequestExecution & exec,
        std::size_t index,
        texsolve_result ** out
    ) {
        const auto residual = exec.request.residuals[index];
        if (!valid_view(residual) ||
            !checked_add(residual.size, exec.input_bytes)) {
            return TEXSOLVE_STATUS_INVALID_ARGUMENT;
        }
        if (exec.input_bytes > exec.effective.max_input_bytes) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_INPUT_LIMIT,
                "aggregate input byte limit exceeded"
            );
        }
        const auto parsed_residual = texsolve::parse_for_debug(
            std::string_view(residual.data, residual.size),
            exec.effective.max_nesting_depth,
            exec.effective.max_ast_nodes
        );
        if (!parsed_residual.ok) {
            const auto status = parsed_residual.diagnostic_code ==
                                        TEXSOLVE_DIAGNOSTIC_INVALID_UTF8
                                    ? TEXSOLVE_STATUS_INVALID_UTF8
                                    : TEXSOLVE_STATUS_PARSE_ERROR;
            *out = make_error(status, parsed_residual).release();
            return status;
        }
        exec.residuals.push_back(parsed_residual.root);
        if (exec.deadline.exceeded()) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                TEXSOLVE_DIAGNOSTIC_DEADLINE,
                "request deadline exceeded"
            );
        }
        return TEXSOLVE_STATUS_OK;
    }

    texsolve_status parse_residuals(
        RequestExecution & exec,
        texsolve_result ** out
    ) {
        for (std::size_t index = 0; index < exec.request.residual_count;
             ++index) {
            if (const auto status = parse_residual_entry(exec, index, out);
                status != TEXSOLVE_STATUS_OK) {
                return status;
            }
        }
        return TEXSOLVE_STATUS_OK;
    }

    int32_t resolve_optimization_kind(
        const texsolve_request & request,
        const std::vector<texsolve::Node> & residuals,
        texsolve_result ** out,
        texsolve_status & status
    ) {
        const int32_t kind =
            request.optimization_kind == TEXSOLVE_OPTIMIZATION_KIND_AUTO
                ? (residuals.empty() ? TEXSOLVE_OPTIMIZATION_KIND_GENERAL
                                     : TEXSOLVE_OPTIMIZATION_KIND_LEAST_SQUARES)
                : request.optimization_kind;
        if ((kind == TEXSOLVE_OPTIMIZATION_KIND_GENERAL &&
             !residuals.empty()) ||
            (kind == TEXSOLVE_OPTIMIZATION_KIND_LEAST_SQUARES &&
             residuals.empty())) {
            status = fail_result(
                out,
                TEXSOLVE_STATUS_INVALID_ARGUMENT,
                TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                "optimization kind and residual array disagree"
            );
            return 0;
        }
        return kind;
    }

    void append_residual_only_variables(
        texsolve::Node & root,
        const BindingCollection & collection
    ) {
        for (const auto & [name, value] : collection.bindings) {
            (void)value;
            texsolve::Node variable;
            variable.kind = texsolve::NodeKind::Symbol;
            variable.text = name;
            root.children.push_back(std::move(variable));
        }
        texsolve::Node objective;
        objective.kind = texsolve::NodeKind::Integer;
        objective.text = "0";
        root.children.push_back(std::move(objective));
    }

    texsolve_status commit_variable_definition(
        RequestExecution & exec,
        std::unique_ptr<texsolve_result> & result,
        texsolve_result ** out
    ) {
        const auto & target = exec.parsed.root.children[0];
        const auto & body = exec.parsed.root.children[1];
        result->name = target.text;
        std::map<std::string, std::string> pending_variable;
        pending_variable.emplace(target.text, source_of(exec.latex, body));
        if (exec.deadline.exceeded()) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                TEXSOLVE_DIAGNOSTIC_DEADLINE,
                "request deadline exceeded"
            );
        }
        exec.context.variables.erase(target.text);
        exec.context.functions.erase(target.text);
        exec.context.variables.insert(pending_variable.extract(target.text));
        *out = result.release();
        return TEXSOLVE_STATUS_OK;
    }

    texsolve_status commit_function_definition(
        RequestExecution & exec,
        std::unique_ptr<texsolve_result> & result,
        texsolve_result ** out
    ) {
        const auto & target = exec.parsed.root.children[0];
        const auto & body = exec.parsed.root.children[1];
        result->name = target.text;
        if (contains_call(body, target.text)) {
            texsolve::ParseOutput error = exec.parsed;
            error.message = "recursive user functions are unsupported";
            error.diagnostic_code = TEXSOLVE_DIAGNOSTIC_ARITY_MISMATCH;
            error.error_begin = body.begin;
            error.error_end = body.end;
            *out = make_error(TEXSOLVE_STATUS_SEMANTIC_ERROR, error).release();
            return TEXSOLVE_STATUS_SEMANTIC_ERROR;
        }
        Definition value;
        for (const auto & parameter : target.children) {
            value.parameters.push_back(parameter.text);
        }
        value.body = source_of(exec.latex, body);
        std::map<std::string, Definition> pending_function;
        pending_function.emplace(target.text, std::move(value));
        if (exec.deadline.exceeded()) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                TEXSOLVE_DIAGNOSTIC_DEADLINE,
                "request deadline exceeded"
            );
        }
        exec.context.variables.erase(target.text);
        exec.context.functions.erase(target.text);
        exec.context.functions.insert(pending_function.extract(target.text));
        *out = result.release();
        return TEXSOLVE_STATUS_OK;
    }

    texsolve_status commit_definition(
        RequestExecution & exec,
        std::unique_ptr<texsolve_result> & result,
        texsolve_result ** out
    ) {
        if (exec.parsed.root.children[0].kind == texsolve::NodeKind::Symbol) {
            return commit_variable_definition(exec, result, out);
        }
        return commit_function_definition(exec, result, out);
    }

    texsolve_status execute_solver(
        RequestExecution & exec,
        int32_t operation,
        texsolve_result ** out
    ) {
        texsolve::SolveRequest solve_request{
            exec.parsed.root,
            operation,
            exec.bindings.bindings,
            exec.effective.max_iterations,
            exec.deadline.remaining_ms(),
            exec.effective.precision_digits,
            exec.effective.linear_algebra_backend,
            exec.effective.optimization_backend,
            exec.optimization_kind,
            exec.residuals,
            exec.bindings.lower_bounds,
            exec.bindings.upper_bounds
        };
        auto solved = texsolve::solve_problem(solve_request);
        if (exec.deadline.exceeded()) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                TEXSOLVE_DIAGNOSTIC_DEADLINE,
                "request deadline exceeded"
            );
        }
        if (solved.status != TEXSOLVE_STATUS_OK) {
            texsolve::ParseOutput error;
            error.message = solved.message;
            error.diagnostic_code = solved.diagnostic_code;
            *out = make_error(solved.status, error).release();
            return solved.status;
        }
        auto converted = from_solver(solved.root);
        link_tree(*converted);
        *out = converted.release();
        return TEXSOLVE_STATUS_OK;
    }

    void append_evaluation_metadata(
        texsolve_result & result,
        const texsolve::Evaluation & evaluated,
        uint32_t default_precision
    ) {
        attach_metadata(
            result,
            evaluated.precision_digits ? evaluated.precision_digits
                                       : default_precision
        );
        if (!evaluated.error_estimate.empty()) {
            append_real(
                *result.metadata,
                "error_estimate",
                evaluated.error_estimate
            );
        }
        if (!evaluated.domain.empty()) {
            result.metadata->children.push_back(
                make_node(TEXSOLVE_RESULT_SYMBOLIC, "domain", evaluated.domain)
            );
        }
    }

    void apply_evaluation_result(
        RequestExecution & exec,
        const texsolve::Evaluation & evaluated,
        std::unique_ptr<texsolve_result> & result
    ) {
        result->kind = evaluated.kind;
        result->name = evaluated.name;
        result->exact = evaluated.exact;
        result->approximation = evaluated.approximation;
        result->backend = evaluated.backend;
        if (result->kind == TEXSOLVE_RESULT_COMPLEX) {
            result->children.push_back(
                make_node(evaluated.real_kind, "real", evaluated.real)
            );
            result->children.push_back(
                make_node(evaluated.imag_kind, "imag", evaluated.imag)
            );
        }
        append_evaluation_metadata(
            *result,
            evaluated,
            exec.effective.precision_digits
        );
        link_tree(*result);
    }

    texsolve_status execute_evaluator(
        RequestExecution & exec,
        int32_t operation,
        std::unique_ptr<texsolve_result> & result,
        texsolve_result ** out
    ) {
        texsolve::EvaluateRequest evaluate_request{
            exec.parsed.root,
            operation,
            exec.effective.symbolic_backend,
            exec.bindings.bindings,
            exec.effective.precision_digits,
            exec.effective.max_iterations,
            exec.deadline.remaining_ms(),
            exec.effective.integration_backend
        };
        auto evaluated = texsolve::evaluate(evaluate_request);
        if (exec.deadline.exceeded()) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                TEXSOLVE_DIAGNOSTIC_DEADLINE,
                "request deadline exceeded"
            );
        }
        if (evaluated.status != TEXSOLVE_STATUS_OK) {
            texsolve::ParseOutput error;
            error.message = evaluated.message;
            error.diagnostic_code = evaluated.diagnostic_code;
            *out = make_error(evaluated.status, error).release();
            (*out)->backend = evaluated.backend;
            return evaluated.status;
        }
        apply_evaluation_result(exec, evaluated, result);
        *out = result.release();
        return TEXSOLVE_STATUS_OK;
    }

    texsolve_status expand_request_functions(
        RequestExecution & exec,
        texsolve_result ** out
    ) {
        texsolve::ParseOutput expansion_error;
        std::vector<std::string> active_functions;
        uint64_t expansion_nodes =
            exec.parsed.node_count
                ? exec.parsed.node_count
                : count_nodes(exec.parsed.root, exec.effective.max_ast_nodes);
        FunctionExpansionContext expansion_context{
            exec.context.functions,
            active_functions,
            expansion_error,
            exec.effective.max_nesting_depth,
            exec.effective.max_ast_nodes,
            expansion_nodes,
            exec.deadline.at()
        };
        if (expand_functions(exec.parsed.root, expansion_context)) {
            return TEXSOLVE_STATUS_OK;
        }
        const auto status =
            status_from_expansion_error(expansion_error.diagnostic_code);
        *out = make_error(status, expansion_error).release();
        return status;
    }

    texsolve_status run_parsed_request(
        RequestExecution & exec,
        texsolve_result ** out
    ) {
        const bool definition =
            exec.parsed.root.kind == texsolve::NodeKind::Definition;
        exec.definition = definition;
        if (!operation_matches(exec.request.operation, exec.parsed.root)) {
            auto error = exec.parsed;
            error.message = "explicit operation conflicts with request syntax";
            error.diagnostic_code = TEXSOLVE_DIAGNOSTIC_OPERATION_CONFLICT;
            error.error_begin = 0;
            error.error_end = exec.request.latex.size;
            *out =
                make_error(TEXSOLVE_STATUS_OPERATION_MISMATCH, error).release();
            return TEXSOLVE_STATUS_OPERATION_MISMATCH;
        }
        auto result =
            make_node(TEXSOLVE_RESULT_SYMBOLIC, {}, std::string(exec.latex));
        if (!definition) {
            if (const auto status = expand_request_functions(exec, out);
                status != TEXSOLVE_STATUS_OK) {
                return status;
            }
        }
        if (const auto status = parse_bindings(exec, out);
            status != TEXSOLVE_STATUS_OK) {
            return status;
        }
        if (const auto status = parse_residuals(exec, out);
            status != TEXSOLVE_STATUS_OK) {
            return status;
        }
        texsolve_status status = TEXSOLVE_STATUS_OK;
        exec.optimization_kind = resolve_optimization_kind(
            exec.request,
            exec.residuals,
            out,
            status
        );
        if (status != TEXSOLVE_STATUS_OK)
            return status;
        if (definition)
            return commit_definition(exec, result, out);
        if (exec.residual_only) {
            append_residual_only_variables(exec.parsed.root, exec.bindings);
        }
        const int32_t operation =
            resolve_operation(exec.request.operation, exec.parsed.root);
        if (operation == TEXSOLVE_OPERATION_LINEAR_ALGEBRA ||
            operation == TEXSOLVE_OPERATION_SOLVE ||
            operation == TEXSOLVE_OPERATION_OPTIMIZE ||
            operation == TEXSOLVE_OPERATION_ODE_IVP) {
            return execute_solver(exec, operation, out);
        }
        return execute_evaluator(exec, operation, result, out);
    }

    texsolve_status parse_request_input(
        RequestExecution & exec,
        texsolve_result ** out
    ) {
        const bool residual_only =
            exec.latex.empty() && exec.request.residual_count != 0;
        if (residual_only) {
            exec.parsed.ok = true;
            exec.parsed.root.kind = texsolve::NodeKind::Optimization;
            exec.parsed.root.text = "min";
        } else {
            exec.parsed = texsolve::parse_for_debug(
                exec.latex,
                exec.effective.max_nesting_depth,
                exec.effective.max_ast_nodes
            );
        }
        if (!exec.parsed.ok) {
            const auto status =
                status_from_parse_error(exec.parsed.diagnostic_code);
            *out = make_error(status, exec.parsed).release();
            return status;
        }
        if (exec.deadline.exceeded()) {
            return fail_result(
                out,
                TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                TEXSOLVE_DIAGNOSTIC_DEADLINE,
                "request deadline exceeded"
            );
        }
        exec.residual_only = residual_only;
        exec.input_bytes = exec.request.latex.size;
        return run_parsed_request(exec, out);
    }

    texsolve_status execute_request(
        texsolve_context & context,
        const texsolve_request & request,
        texsolve_result ** out
    ) {
        if (const auto status = validate_request(request);
            status != TEXSOLVE_STATUS_OK) {
            return status;
        }
        if (const auto status = check_request_limits(request, out);
            status != TEXSOLVE_STATUS_OK) {
            return status;
        }
        const Config effective = effective_config(context, request);
        const DeadlineBudget deadline{
            std::chrono::steady_clock::now(),
            effective.deadline_ms
        };
        const std::string_view latex(request.latex.data, request.latex.size);
        if (request.latex.size > effective.max_input_bytes) {
            texsolve::ParseOutput error;
            error.message = "input byte limit exceeded";
            error.diagnostic_code = TEXSOLVE_DIAGNOSTIC_INPUT_LIMIT;
            *out = make_error(TEXSOLVE_STATUS_RESOURCE_LIMIT, error).release();
            return TEXSOLVE_STATUS_RESOURCE_LIMIT;
        }
        try {
            RequestExecution exec(
                RequestExecutionParams{
                    context,
                    request,
                    effective,
                    deadline,
                    latex
                }
            );
            return parse_request_input(exec, out);
        } catch (...) {
            return TEXSOLVE_STATUS_INTERNAL_ERROR;
        }
    }

    Config config_from_options(const texsolve_context_options & options) {
        const Config defaults;
        return Config{
            options.precision_digits ? options.precision_digits
                                     : defaults.precision_digits,
            options.max_iterations ? options.max_iterations
                                   : defaults.max_iterations,
            options.deadline_ms ? options.deadline_ms : defaults.deadline_ms,
            options.max_input_bytes ? options.max_input_bytes
                                    : defaults.max_input_bytes,
            options.max_nesting_depth ? options.max_nesting_depth
                                      : defaults.max_nesting_depth,
            options.max_ast_nodes ? options.max_ast_nodes
                                  : defaults.max_ast_nodes,
            options.symbolic_backend,
            options.linear_algebra_backend,
            options.integration_backend,
            options.optimization_backend
        };
    }

} // namespace

extern "C" {

uint32_t TEXSOLVE_CALL texsolve_abi_version(void) {
    return TEXSOLVE_ABI_VERSION;
}

texsolve_status TEXSOLVE_CALL texsolve_context_create(texsolve_context ** out) {
    if (out == nullptr)
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    texsolve::i18n::initialize();
    *out = nullptr;
    try {
        *out = new texsolve_context();
        return TEXSOLVE_STATUS_OK;
    } catch (const std::bad_alloc &) {
        return TEXSOLVE_STATUS_INTERNAL_ERROR;
    } catch (...) {
        return TEXSOLVE_STATUS_INTERNAL_ERROR;
    }
}

void TEXSOLVE_CALL texsolve_context_destroy(texsolve_context * ctx) {
    delete ctx;
}

texsolve_status TEXSOLVE_CALL texsolve_context_configure(
    texsolve_context * ctx,
    const texsolve_context_options * options
) {
    if (ctx == nullptr || options == nullptr) {
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    }
    if (options->struct_size < TEXSOLVE_CONTEXT_OPTIONS_V1_SIZE ||
        options->abi_version != TEXSOLVE_ABI_VERSION) {
        return TEXSOLVE_STATUS_ABI_MISMATCH;
    }
    if (!in_enum_range(options->symbolic_backend, TEXSOLVE_SYMBOLIC_GINAC) ||
        !in_enum_range(
            options->linear_algebra_backend,
            TEXSOLVE_LINEAR_ALGEBRA_ARMADILLO
        ) ||
        !in_enum_range(
            options->integration_backend,
            TEXSOLVE_INTEGRATION_BOOST_MATH
        ) ||
        !in_enum_range(
            options->optimization_backend,
            TEXSOLVE_OPTIMIZATION_NLOPT
        )) {
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    }
    const Config next = config_from_options(*options);
    if (!valid_config(next))
        return TEXSOLVE_STATUS_RESOURCE_LIMIT;
    ctx->config = next;
    return TEXSOLVE_STATUS_OK;
}

texsolve_status TEXSOLVE_CALL texsolve_context_snapshot(
    const texsolve_context * ctx,
    texsolve_result ** out
) {
    if (out == nullptr)
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    *out = nullptr;
    if (ctx == nullptr)
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    try {
        *out = make_snapshot(*ctx).release();
        return TEXSOLVE_STATUS_OK;
    } catch (...) {
        return TEXSOLVE_STATUS_INTERNAL_ERROR;
    }
}

texsolve_status TEXSOLVE_CALL texsolve_context_reset(texsolve_context * ctx) {
    if (ctx == nullptr)
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    ctx->variables.clear();
    ctx->functions.clear();
    return TEXSOLVE_STATUS_OK;
}

texsolve_status TEXSOLVE_CALL texsolve_execute(
    texsolve_context * ctx,
    const texsolve_request * request,
    texsolve_result ** out
) {
    if (out == nullptr)
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    *out = nullptr;
    if (ctx == nullptr || request == nullptr) {
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    }
    if (request->struct_size < TEXSOLVE_REQUEST_V1_SIZE ||
        request->abi_version != TEXSOLVE_ABI_VERSION) {
        return TEXSOLVE_STATUS_ABI_MISMATCH;
    }
    try {
        return execute_request(*ctx, *request, out);
    } catch (...) {
        return TEXSOLVE_STATUS_INTERNAL_ERROR;
    }
}

void TEXSOLVE_CALL texsolve_result_destroy(texsolve_result * result) {
    delete result;
}

texsolve_status TEXSOLVE_CALL
texsolve_result_status(const texsolve_result * result) {
    return result == nullptr ? TEXSOLVE_STATUS_INVALID_ARGUMENT
                             : result->status;
}

int32_t TEXSOLVE_CALL texsolve_result_kind(const texsolve_result * result) {
    return result == nullptr ? TEXSOLVE_RESULT_NONE : result->kind;
}

texsolve_string_view TEXSOLVE_CALL
texsolve_result_name(const texsolve_result * result) {
    return result == nullptr ? texsolve_string_view{nullptr, 0}
                             : view_of(result->name);
}

texsolve_string_view TEXSOLVE_CALL
texsolve_result_exact_latex(const texsolve_result * result) {
    return result == nullptr ? texsolve_string_view{nullptr, 0}
                             : view_of(result->exact);
}

texsolve_string_view TEXSOLVE_CALL
texsolve_result_approximation(const texsolve_result * result) {
    return result == nullptr ? texsolve_string_view{nullptr, 0}
                             : view_of(result->approximation);
}

texsolve_string_view TEXSOLVE_CALL
texsolve_result_backend(const texsolve_result * result) {
    if (result == nullptr)
        return {nullptr, 0};
    const texsolve_result * node = result;
    while (node != nullptr && node->backend.empty())
        node = node->parent;
    return node == nullptr ? texsolve_string_view{nullptr, 0}
                           : view_of(node->backend);
}

size_t TEXSOLVE_CALL
texsolve_result_child_count(const texsolve_result * result) {
    return result == nullptr ? 0 : result->children.size();
}

const texsolve_result * TEXSOLVE_CALL
texsolve_result_child(const texsolve_result * result, size_t index) {
    return result == nullptr || index >= result->children.size()
               ? nullptr
               : result->children[index].get();
}

size_t TEXSOLVE_CALL
texsolve_result_diagnostic_count(const texsolve_result * result) {
    return result == nullptr ? 0 : result->diagnostics.size();
}

texsolve_status TEXSOLVE_CALL texsolve_result_diagnostic(
    const texsolve_result * result,
    size_t index,
    texsolve_diagnostic * out
) {
    if (result == nullptr || out == nullptr ||
        index >= result->diagnostics.size()) {
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    }
    if (out->struct_size < TEXSOLVE_DIAGNOSTIC_V1_MIN_SIZE) {
        return TEXSOLVE_STATUS_ABI_MISMATCH;
    }
    const uint32_t caller_size = out->struct_size;
    const auto & source = result->diagnostics[index];
    texsolve_diagnostic value{
        sizeof(texsolve_diagnostic),
        source.severity,
        source.code,
        source.begin_byte,
        source.end_byte,
        view_of(source.message)
    };
    std::memcpy(out, &value, std::min<size_t>(caller_size, sizeof(value)));
    return TEXSOLVE_STATUS_OK;
}

const texsolve_result * TEXSOLVE_CALL
texsolve_result_metadata(const texsolve_result * result) {
    while (result != nullptr && !result->metadata)
        result = result->parent;
    return result == nullptr ? nullptr : result->metadata.get();
}

} // extern "C"
