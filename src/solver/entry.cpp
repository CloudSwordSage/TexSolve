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
        try {
            if (request.operation == TEXSOLVE_OPERATION_LINEAR_ALGEBRA) {
                return request.linear_algebra_backend ==
                               TEXSOLVE_LINEAR_ALGEBRA_ARMADILLO
                           ? solve_linear_armadillo(
                                 request.root,
                                 request.deadline_ms,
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
                    .root = request.root,
                    .bindings = request.bindings,
                    .max_iterations = request.max_iterations,
                    .deadline_ms = request.deadline_ms,
                    .precision = request.precision_digits
                };
                return solve_ode(ode_request);
            }
            return failure(
                TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                "unsupported solver operation"
            );
        } catch (const std::bad_alloc &) {
            return failure(
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_ITERATION_LIMIT,
                "solver ran out of memory"
            );
        } catch (const std::exception & error) {
            return failure(
                TEXSOLVE_STATUS_INTERNAL_ERROR,
                TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                std::string("solver failed: ") + error.what()
            );
        } catch (...) {
            return failure(
                TEXSOLVE_STATUS_INTERNAL_ERROR,
                TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                "solver failed with an unknown exception"
            );
        }
    }

} // namespace texsolve
