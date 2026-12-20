#ifndef TEXSOLVE_SOLVER_HPP
#define TEXSOLVE_SOLVER_HPP

#include "texsolve/internal.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace texsolve {

    struct SolverNode {
            int32_t kind = 0;
            std::string name;
            std::string exact;
            std::string approximation;
            std::string backend;
            std::vector<SolverNode> children;
            std::vector<SolverNode> metadata;
    };

    struct SolverOutput {
            int32_t status = 0;
            int32_t diagnostic_code = 0;
            std::string message;
            SolverNode root;
    };

    /** Request parameters for solving one validated problem AST. */
    struct SolveRequest {
            const Node & root;
            int32_t operation = 0;
            const std::map<std::string, Node> & bindings;
            uint32_t max_iterations = 0;
            uint32_t deadline_ms = 0;
            uint32_t precision_digits = 0;
            int32_t linear_algebra_backend = 0;
            int32_t optimization_backend = 0;
            int32_t optimization_kind = 0;
            const std::vector<Node> & residuals;
            const std::map<std::string, Node> & lower_bounds;
            const std::map<std::string, Node> & upper_bounds;
    };

    /**
     * Execute linear algebra, equation, optimization, or ODE requests.
     *
     * Args:
     *     request: Validated problem AST, operation, bindings, limits, backend
     *         selections, residuals, and variable bounds.
     * Returns:
     *     Backend-neutral structured result or stable failure information.
     */
    SolverOutput solve_problem(const SolveRequest & request);

} // namespace texsolve

#endif
