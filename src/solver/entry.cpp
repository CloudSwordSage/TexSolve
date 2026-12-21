#include "texsolve/solver/api.hpp"
#include "texsolve/solver/common.hpp"
#include "texsolve/solver/equation.hpp"
#include "texsolve/solver/linear.hpp"
#include "texsolve/solver/linear_armadillo.hpp"
#include "texsolve/solver/ode.hpp"
#include "texsolve/solver/optimization_dispatch.hpp"
#include <string>

namespace texsolve {

    using solver::failure;
    using solver::OdeRequest;
    using solver::solve_equation;
    using solver::solve_linear;
    using solver::solve_linear_armadillo;
    using solver::solve_ode;
    using solver::solve_optimize_operation;

    SolverOutput solve_problem(const SolveRequest & request) {
        if (request.operation == TEXSOLVE_OPERATION_LINEAR_ALGEBRA) {
            return request.linear_algebra_backend ==
                           TEXSOLVE_LINEAR_ALGEBRA_ARMADILLO
                       ? solve_linear_armadillo(
                             request.root,
                             request.precision_digits
                         )
                       : solve_linear(
                             request.root,
                             request.deadline_ms,
                             request.precision_digits
                         );
        }
        if (request.operation == TEXSOLVE_OPERATION_SOLVE) {
            return solve_equation(request);
        }
        if (request.operation == TEXSOLVE_OPERATION_OPTIMIZE) {
            return solve_optimize_operation(request);
        }
        if (request.operation == TEXSOLVE_OPERATION_ODE_IVP) {
            const OdeRequest ode_request{
                request.root,
                request.max_iterations,
                request.deadline_ms,
                request.precision_digits
            };
            return solve_ode(ode_request);
        }
        return failure(
            TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
            TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
            "unsupported solver operation"
        );
    }

} // namespace texsolve
