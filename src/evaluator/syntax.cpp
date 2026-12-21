#include "texsolve/evaluator/dispatch.hpp"
#include "texsolve/evaluator/common.hpp"
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace texsolve::evaluator {

    namespace {
        bool contains_imaginary_unit(const SymEngine::Basic & expression) {
            if (SymEngine::is_a_Complex(expression))
                return true;
            for (const auto & argument : expression.get_args()) {
                if (contains_imaginary_unit(*argument))
                    return true;
            }
            return false;
        }

        std::optional<std::string> backend_square_root_simplification(
            const Node & node,
            const Node & radicand,
            const std::map<std::string, Node> * real_bindings
        ) {
            if (node.text != "sqrt:2")
                return std::nullopt;
            if (const Node * base = real_symbol_square_base(radicand);
                base != nullptr && real_bindings != nullptr &&
                !real_bindings->contains(base->text)) {
                return "abs(" + to_backend_syntax(*base, real_bindings) + ")";
            }
            if (radicand.kind == NodeKind::Binary &&
                (radicand.text == "/" || radicand.text == "frac")) {
                if (const Node * base =
                        real_symbol_square_base(radicand.children[1]);
                    base != nullptr && real_bindings != nullptr &&
                    !real_bindings->contains(base->text)) {
                    return "((" +
                           to_backend_syntax(
                               radicand.children[0],
                               real_bindings
                           ) +
                           ")^(1/2)/abs(" +
                           to_backend_syntax(*base, real_bindings) + "))";
                }
            }
            return std::nullopt;
        }

        std::optional<std::string> backend_odd_root_syntax(
            const Node & node,
            std::string_view degree,
            const std::map<std::string, Node> * real_bindings
        ) {
            if (is_odd_root_degree(degree)) {
                if (const Node * magnitude =
                        negative_numeric_literal(node.children.front())) {
                    return "(-(" +
                           to_backend_syntax(*magnitude, real_bindings) +
                           ")^(1/" + std::string(degree) + "))";
                }
            }
            if (const Node * base =
                    odd_root_power_base(node.children.front(), degree);
                base != nullptr && real_symbol(*base, real_bindings)) {
                return to_backend_syntax(*base, real_bindings);
            }
            return std::nullopt;
        }

        std::optional<std::string> backend_nested_root_syntax(
            const Node & radicand,
            std::string_view degree,
            const std::map<std::string, Node> * real_bindings
        ) {
            if (radicand.kind != NodeKind::Call ||
                !radicand.text.starts_with(kSqrtPrefix) ||
                radicand.children.size() != 1 ||
                radicand.children.front().kind != NodeKind::Symbol ||
                real_bindings == nullptr ||
                real_bindings->contains(radicand.children.front().text)) {
                return std::nullopt;
            }
            return "(" +
                   to_backend_syntax(radicand.children.front(), real_bindings) +
                   ")^(1/(" + std::string(degree) + "*" +
                   radicand.text.substr(kSqrtPrefix.size()) + "))";
        }

        std::string backend_root_syntax(
            const Node & node,
            const std::map<std::string, Node> * real_bindings
        ) {
            const std::string_view degree(
                node.text.data() + kSqrtPrefix.size(),
                node.text.size() - kSqrtPrefix.size()
            );
            if (auto odd = backend_odd_root_syntax(node, degree, real_bindings))
                return *odd;
            const Node & radicand = node.children.front();
            if (auto nested =
                    backend_nested_root_syntax(radicand, degree, real_bindings))
                return *nested;
            if (auto simplified = backend_square_root_simplification(
                    node,
                    radicand,
                    real_bindings
                )) {
                return *simplified;
            }
            return "(" + to_backend_syntax(radicand, real_bindings) + ")^(1/" +
                   node.text.substr(kSqrtPrefix.size()) + ")";
        }

        std::string backend_call_syntax(
            const Node & node,
            const std::map<std::string, Node> * real_bindings
        ) {
            if (node.text.starts_with(kSqrtPrefix)) {
                return backend_root_syntax(node, real_bindings);
            }
            if (node.text == "log" &&
                (node.children.size() == 1 || node.children.size() == 2)) {
                const std::string value =
                    to_backend_syntax(node.children[0], real_bindings);
                const std::string base =
                    node.children.size() == 2
                        ? to_backend_syntax(node.children[1], real_bindings)
                        : "10";
                return "(log(" + value + ")/log(" + base + "))";
            }
            if (node.text.size() == 1 &&
                std::isalpha(static_cast<unsigned char>(node.text.front())) &&
                node.children.size() == 1) {
                return "((" + symbol_name(node.text) + ")*(" +
                       to_backend_syntax(node.children.front(), real_bindings) +
                       "))";
            }
            const std::string function_name =
                node.text == "ceil" ? "ceiling" : node.text;
            std::string result = function_name + "(";
            for (std::size_t index = 0; index < node.children.size(); ++index) {
                if (index != 0)
                    result += ',';
                result +=
                    to_backend_syntax(node.children[index], real_bindings);
            }
            return result + ')';
        }
    } // namespace

    int32_t select_symbolic_backend(const EvaluateRequest & request) {
        if (request.symbolic_backend != TEXSOLVE_SYMBOLIC_AUTO)
            return request.symbolic_backend;
        return request.operation == TEXSOLVE_OPERATION_FACTOR
                   ? TEXSOLVE_SYMBOLIC_GINAC
                   : TEXSOLVE_SYMBOLIC_SYMENGINE;
    }

    Evaluation dispatch_symbolic_backend(
        int32_t selected,
        const EvaluateRequest & request,
        const EvaluationConfig & config
    ) {
        if (selected == TEXSOLVE_SYMBOLIC_SYMENGINE) {
            if (request.operation == TEXSOLVE_OPERATION_FACTOR) {
                return failure(
                    TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "SymEngine does not provide polynomial factorization",
                    "symengine"
                );
            }
            return evaluate_symengine(request.root, config);
        }
        if (selected == TEXSOLVE_SYMBOLIC_GINAC) {
            return evaluate_ginac(request.root, config);
        }
        return failure(
            TEXSOLVE_STATUS_INVALID_ARGUMENT,
            TEXSOLVE_DIAGNOSTIC_BACKEND_MISSING,
            "unknown symbolic backend"
        );
    }

} // namespace texsolve::evaluator

namespace texsolve {

    using evaluator::backend_call_syntax;
    using evaluator::contains_imaginary_unit;
    using evaluator::exact_real_syntax;
    using evaluator::is_product_operator;
    using evaluator::symbol_name;

    std::string symengine_latex(const SymEngine::Basic & expression) {
        std::string rendered = SymEngine::latex(expression);
        if (!contains_imaginary_unit(expression))
            return rendered;
        for (std::size_t index = 0; index < rendered.size(); ++index) {
            if (rendered[index] != 'j')
                continue;
            const bool left_alpha =
                index > 0 &&
                std::isalpha(static_cast<unsigned char>(rendered[index - 1]));
            const bool right_alpha =
                index + 1 < rendered.size() &&
                std::isalpha(static_cast<unsigned char>(rendered[index + 1]));
            if (!left_alpha && !right_alpha)
                rendered[index] = 'i';
        }
        return rendered;
    }

    std::string to_backend_syntax(
        const Node & node,
        const std::map<std::string, Node> * real_bindings
    ) {
        switch (node.kind) {
            case NodeKind::Integer:
                return node.text;
            case NodeKind::Real:
                return exact_real_syntax(node.text);
            case NodeKind::Symbol:
                return symbol_name(node.text);
            case NodeKind::Unary:
                return "(" + node.text +
                       to_backend_syntax(node.children.front(), real_bindings) +
                       ")";
            case NodeKind::Binary: {
                const std::string op = node.text == "frac" ? "/"
                                       : is_product_operator(node.text)
                                           ? "*"
                                           : node.text;
                // Parenthesize each operand: nested powers, subtraction, and
                // division are otherwise re-associated by the backend parser
                // (for example (sqrt(2))^2 would become 2^(1/(2^2))).
                return "((" +
                       to_backend_syntax(node.children[0], real_bindings) +
                       ")" + op + "(" +
                       to_backend_syntax(node.children[1], real_bindings) +
                       "))";
            }
            case NodeKind::Call:
                return backend_call_syntax(node, real_bindings);
            default:
                throw std::invalid_argument(
                    "AST node is not a scalar expression"
                );
        }
    }

} // namespace texsolve
