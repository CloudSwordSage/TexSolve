#include "texsolve/solver/optimization_dispatch.hpp"
#include "texsolve/solver/common.hpp"
#include "texsolve/solver/ceres.hpp"
#include "texsolve/solver/optimization.hpp"
#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace texsolve::solver {

    namespace {
        Node squared_residuals_sum(const std::vector<Node> & residuals) {
            Node sum;
            for (const auto & residual : residuals) {
                Node exponent;
                exponent.kind = NodeKind::Integer;
                exponent.text = "2";
                Node square;
                square.kind = NodeKind::Binary;
                square.text = "^";
                square.children = {residual, std::move(exponent)};
                if (sum.children.empty()) {
                    sum = std::move(square);
                } else {
                    Node addition;
                    addition.kind = NodeKind::Binary;
                    addition.text = "+";
                    addition.children = {std::move(sum), std::move(square)};
                    sum = std::move(addition);
                }
            }
            return sum;
        }

        Node replace_objective_with_squared_residuals(
            const Node & root,
            const std::vector<Node> & residuals
        ) {
            Node nlopt_root = root;
            auto objective = std::find_if(
                nlopt_root.children.begin(),
                nlopt_root.children.end(),
                is_objective_node
            );
            *objective = squared_residuals_sum(residuals);
            return nlopt_root;
        }

        SolverOutput solve_ceres_least_squares(
            const SolveRequest & request,
            bool has_bounds
        ) {
            if (has_bounds) {
                return failure(
                    TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "Ceres least squares does not accept variable bounds"
                );
            }
            const auto objective = find_objective_position(request.root);
            if (objective != request.root.children.end() &&
                objective + 1 != request.root.children.end()) {
                return failure(
                    TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "Ceres least squares does not accept general relation "
                    "constraints"
                );
            }
            const LeastSquaresRequest least_squares_request{
                .root = request.root,
                .bindings = request.bindings,
                .residuals = request.residuals,
                .max_iterations = request.max_iterations,
                .deadline_ms = request.deadline_ms,
                .precision = request.precision_digits
            };
            return solve_least_squares(least_squares_request);
        }

        OptimizationRequest make_optimization_request(
            const SolveRequest & request,
            const Node & root
        ) {
            return OptimizationRequest{
                .root = root,
                .bindings = request.bindings,
                .lower_bounds = request.lower_bounds,
                .upper_bounds = request.upper_bounds,
                .max_iterations = request.max_iterations,
                .deadline_ms = request.deadline_ms,
                .precision = request.precision_digits
            };
        }

        SolverOutput solve_nlopt_least_squares(const SolveRequest & request) {
            const Node nlopt_root = replace_objective_with_squared_residuals(
                request.root,
                request.residuals
            );
            return solve_optimization(
                make_optimization_request(request, nlopt_root)
            );
        }

        bool should_use_ceres_least_squares(
            const SolveRequest & request,
            bool has_bounds
        ) {
            return request.optimization_kind ==
                       TEXSOLVE_OPTIMIZATION_KIND_LEAST_SQUARES &&
                   request.optimization_backend !=
                       TEXSOLVE_OPTIMIZATION_NLOPT &&
                   !(request.optimization_backend ==
                         TEXSOLVE_OPTIMIZATION_AUTO &&
                     has_bounds);
        }
    } // namespace

    SolverOutput solve_optimize_operation(const SolveRequest & request) {
        if (request.optimization_backend == TEXSOLVE_OPTIMIZATION_CERES &&
            request.optimization_kind !=
                TEXSOLVE_OPTIMIZATION_KIND_LEAST_SQUARES) {
            return failure(
                TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                "Ceres requires a least-squares residual request"
            );
        }
        const bool has_bounds =
            !request.lower_bounds.empty() || !request.upper_bounds.empty();
        if (should_use_ceres_least_squares(request, has_bounds)) {
            return solve_ceres_least_squares(request, has_bounds);
        }
        if (request.optimization_kind ==
            TEXSOLVE_OPTIMIZATION_KIND_LEAST_SQUARES) {
            return solve_nlopt_least_squares(request);
        }
        return solve_optimization(
            make_optimization_request(request, request.root)
        );
    }

} // namespace texsolve::solver
