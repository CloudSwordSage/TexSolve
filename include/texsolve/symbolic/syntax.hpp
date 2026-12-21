#pragma once

#include <map>
#include <string>
#include <string_view>

#include "texsolve/model/ast.hpp"

namespace SymEngine {
    class Basic;
}

namespace texsolve::symbolic {

    inline constexpr std::string_view kSqrtPrefix = "sqrt:";

    std::string exact_real_syntax(std::string_view value);
    bool is_odd_root_degree(std::string_view degree);
    const Node * negative_numeric_literal(const Node & node);
    std::string strip_latex_spaces(std::string text);
    bool is_product_operator(std::string_view op);
    const Node * real_symbol_square_base(const Node & node);
    std::string symbol_name(std::string value);
    const Node * odd_root_power_base(
        const Node & radicand,
        std::string_view degree
    );
    bool real_symbol(
        const Node & symbol,
        const std::map<std::string, Node> * bindings
    );

    /**
     * Render a scalar AST into the common backend expression syntax.
     *
     * Args:
     *     node: Scalar AST to render.
     *     real_bindings: When non-null, unbound ordinary symbols use
     * real-domain root identities; bound symbols retain the value's actual
     * domain. Returns: Backend expression syntax.
     */
    std::string to_backend_syntax(
        const Node & node,
        const std::map<std::string, Node> * real_bindings = nullptr
    );

    /** Render a SymEngine expression as LaTeX using the documented imaginary
     * unit. */
    std::string symengine_latex(const SymEngine::Basic & expression);

    /** Classify a SymEngine scalar into a stable TEXSOLVE_RESULT_* kind. */
    int classify_symengine_scalar(const SymEngine::Basic & expression);

} // namespace texsolve::symbolic
