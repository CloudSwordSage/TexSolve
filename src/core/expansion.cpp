#include "texsolve/core/expansion.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "texsolve/parser/api.hpp"

namespace texsolve::core {

    namespace {
        bool is_linear_algebra_syntax(const texsolve::Node & root) {
            using texsolve::NodeKind;
            if (root.kind == NodeKind::Matrix)
                return true;
            if (root.kind == NodeKind::Binary) {
                return is_linear_algebra_syntax(root.children[0]) ||
                       is_linear_algebra_syntax(root.children[1]);
            }
            if (root.kind != NodeKind::Call)
                return false;
            return root.text == "det" || root.text == "rank" ||
                   root.text == "inv" || root.text == "eigenvalues" ||
                   root.text == "eigenvectors";
        }
    } // namespace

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
        if (root.kind == NodeKind::Limit)
            return TEXSOLVE_OPERATION_LIMIT;
        if (root.kind == NodeKind::Derivative) {
            return TEXSOLVE_OPERATION_DIFFERENTIATE;
        }
        if (root.kind == NodeKind::Integral)
            return TEXSOLVE_OPERATION_INTEGRATE;
        if (root.kind == NodeKind::Limit)
            return TEXSOLVE_OPERATION_LIMIT;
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

    namespace {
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
    } // namespace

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

    namespace {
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
                depth = std::max(
                    depth,
                    1 + substituted_depth(child, arguments, limit)
                );
                if (depth > limit)
                    return limit + 1;
            }
            return depth;
        }
    } // namespace

    bool expand_functions(
        texsolve::Node & node,
        FunctionExpansionContext & context
    );

    namespace {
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
            auto body = texsolve::parse(
                found->second.body,
                context.max_depth -
                    static_cast<uint32_t>(context.active.size()),
                context.max_nodes
            );
            if (!body.ok) {
                context.error = std::move(body);
                context.error.error_begin = node.begin;
                context.error.error_end = node.end;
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
    } // namespace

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

} // namespace texsolve::core
