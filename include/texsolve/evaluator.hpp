#ifndef TEXSOLVE_EVALUATOR_HPP
#define TEXSOLVE_EVALUATOR_HPP

#include "texsolve/internal.hpp"

#include <cstdint>
#include <map>
#include <string>

namespace SymEngine {
    class Basic;
}

namespace texsolve {

    struct Evaluation {
            int32_t status = 0;
            int32_t kind = 0;
            int32_t diagnostic_code = 0;
            std::string exact;
            std::string approximation;
            std::string backend;
            std::string message;
            std::string error_estimate;
            std::string domain;
            std::string name;
            uint32_t precision_digits = 0;
            int32_t real_kind = 0;
            int32_t imag_kind = 0;
            std::string real;
            std::string imag;
    };

    /** Request parameters for evaluating one validated scalar AST. */
    struct EvaluateRequest {
            const Node & root;
            int32_t operation = 0;
            int32_t symbolic_backend = 0;
            const std::map<std::string, Node> & bindings;
            uint32_t precision_digits = 0;
            uint32_t max_iterations = 0;
            uint32_t deadline_ms = 0;
            int32_t integration_backend = 0;
    };

    /**
     * Evaluate a validated AST through the selected symbolic backend.
     *
     * Args:
     *     request: Validated AST, operation, backend selection, bindings,
     * precision, iteration budget, cooperative deadline, and integration
     * backend. Returns: Backend-independent exact/approximate result data or a
     * stable failure.
     */
    Evaluation evaluate(const EvaluateRequest & request);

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

    /**
     * Render a SymEngine expression as LaTeX using the documented imaginary
     * unit.
     */
    std::string symengine_latex(const SymEngine::Basic & expression);

} // namespace texsolve

#endif
