#include "texsolve/solver/optimization.hpp"
#include "texsolve/solver/common.hpp"
#include <nlopt.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace texsolve::solver {

    namespace {
        constexpr double kOptimizationConstraintTolerance = 1e-10;
        constexpr uint32_t kMaxOptimizerPrecisionDigits = 12;
        constexpr double kMinOptimizerParameterTolerance = 1e-12;
        // Solution verification stays independent of display precision so a
        // low precision request cannot silently accept large violations.
        constexpr double kFeasibilityTolerance = 1e-6;

        struct NloptDeleter {
                void operator()(nlopt_opt_s * optimizer) const noexcept {
                    if (optimizer != nullptr)
                        nlopt_destroy(optimizer);
                }
        };
        using NloptPtr = std::unique_ptr<nlopt_opt_s, NloptDeleter>;

        struct ObjectiveData {
                RCP<const Basic> expression;
                std::vector<RCP<const SymEngine::Symbol>> symbols;
                long evaluations = 0;
                nlopt_opt optimizer = nullptr;
                bool failed = false;
                bool is_equality = false;
        };

        double objective_callback(
            unsigned n,
            const double * values,
            double *,
            void * raw
        ) noexcept {
            auto & data = *static_cast<ObjectiveData *>(raw);
            try {
                ++data.evaluations;
                SymEngine::map_basic_basic substitutions;
                for (unsigned index = 0; index < n; ++index) {
                    substitutions[data.symbols[index]] =
                        SymEngine::real_double(values[index]);
                }
                return SymEngine::eval_double(
                    *data.expression->subs(substitutions)
                );
            } catch (...) {
                data.failed = true;
                if (data.optimizer != nullptr)
                    nlopt_force_stop(data.optimizer);
                return HUGE_VAL;
            }
        }

        struct OptimizationState {
                ObjectiveData data;
                NloptPtr optimizer;
                std::vector<double> values;
                std::vector<double> lower;
                std::vector<double> upper;
                std::vector<ObjectiveData> constraints;
                double xtol = 0.0;
                double optimum_value = 0.0;
        };

        std::optional<SolverOutput> configure_optimization_bounds(
            const OptimizationRequest & request,
            OptimizationState & state
        ) {
            const std::size_t variable_count = state.values.size();
            state.lower.assign(variable_count, -HUGE_VAL);
            state.upper.assign(variable_count, HUGE_VAL);
            for (std::size_t index = 0; index < variable_count; ++index) {
                const auto & name = request.root.children[index].text;
                if (const auto found = request.lower_bounds.find(name);
                    found != request.lower_bounds.end()) {
                    state.lower[index] = scalar_value(found->second);
                }
                if (const auto found = request.upper_bounds.find(name);
                    found != request.upper_bounds.end()) {
                    state.upper[index] = scalar_value(found->second);
                }
                if (state.lower[index] > state.upper[index]) {
                    return failure(
                        TEXSOLVE_STATUS_SEMANTIC_ERROR,
                        TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR,
                        "optimization lower bound exceeds upper bound"
                    );
                }
                state.values[index] = std::clamp(
                    state.values[index],
                    state.lower[index],
                    state.upper[index]
                );
            }
            if (nlopt_set_lower_bounds(
                    state.data.optimizer,
                    state.lower.data()
                ) < 0 ||
                nlopt_set_upper_bounds(
                    state.data.optimizer,
                    state.upper.data()
                ) < 0) {
                return failure(
                    TEXSOLVE_STATUS_INTERNAL_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                    "NLopt rejected variable bounds"
                );
            }
            return std::nullopt;
        }

        std::optional<SolverOutput> configure_optimization_objective(
            const OptimizationRequest & request,
            OptimizationState & state
        ) {
            const nlopt_result status = request.root.text == "max"
                                            ? nlopt_set_max_objective(
                                                  state.data.optimizer,
                                                  objective_callback,
                                                  &state.data
                                              )
                                            : nlopt_set_min_objective(
                                                  state.data.optimizer,
                                                  objective_callback,
                                                  &state.data
                                              );
            if (status < 0) {
                return failure(
                    TEXSOLVE_STATUS_INTERNAL_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                    "NLopt rejected the objective callback"
                );
            }
            return std::nullopt;
        }

        std::optional<SolverOutput> initialize_optimization(
            const OptimizationRequest & request,
            std::size_t variable_count,
            OptimizationState & state
        ) {
            state.values.resize(variable_count);
            for (std::size_t index = 0; index < variable_count; ++index) {
                const auto & name = request.root.children[index].text;
                const auto binding = request.bindings.find(name);
                if (binding == request.bindings.end()) {
                    return failure(
                        TEXSOLVE_STATUS_INVALID_ARGUMENT,
                        TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                        "optimization requires an initial value for every "
                        "variable"
                    );
                }
                state.data.symbols.push_back(SymEngine::symbol(name));
                state.values[index] = scalar_value(binding->second);
            }
            state.data.expression = SymEngine::parse(
                to_backend_syntax(request.root.children[variable_count])
            );
            nlopt_opt optimizer = nlopt_create(
                NLOPT_LN_COBYLA,
                static_cast<unsigned>(variable_count)
            );
            if (optimizer == nullptr) {
                return failure(
                    TEXSOLVE_STATUS_INTERNAL_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                    "failed to create NLopt optimizer"
                );
            }
            state.optimizer.reset(optimizer);
            state.data.optimizer = state.optimizer.get();
            if (auto outcome =
                    configure_optimization_objective(request, state)) {
                return outcome;
            }
            return configure_optimization_bounds(request, state);
        }

        ObjectiveData make_optimization_constraint(
            const Node & constraint,
            const OptimizationState & state
        ) {
            ObjectiveData constraint_data;
            constraint_data.symbols = state.data.symbols;
            constraint_data.optimizer = state.data.optimizer;
            auto left =
                SymEngine::parse(to_backend_syntax(constraint.children[0]));
            auto right =
                SymEngine::parse(to_backend_syntax(constraint.children[1]));
            constraint_data.expression =
                constraint.text == "\\ge" || constraint.text == ">"
                    ? SymEngine::sub(right, left)
                    : SymEngine::sub(left, right);
            return constraint_data;
        }

        std::optional<SolverOutput> configure_optimization_constraints(
            const OptimizationRequest & request,
            std::size_t variable_count,
            OptimizationState & state
        ) {
            state.constraints.reserve(
                request.root.children.size() - variable_count - 1
            );
            for (std::size_t index = variable_count + 1;
                 index < request.root.children.size();
                 ++index) {
                const Node & constraint = request.root.children[index];
                state.constraints.push_back(
                    make_optimization_constraint(constraint, state)
                );
                const bool is_equality = constraint.text == "=";
                if (is_equality)
                    state.constraints.back().is_equality = true;
                const int status = is_equality
                                       ? nlopt_add_equality_constraint(
                                             state.data.optimizer,
                                             objective_callback,
                                             &state.constraints.back(),
                                             kOptimizationConstraintTolerance
                                         )
                                       : nlopt_add_inequality_constraint(
                                             state.data.optimizer,
                                             objective_callback,
                                             &state.constraints.back(),
                                             kOptimizationConstraintTolerance
                                         );
                if (status < 0) {
                    return failure(
                        TEXSOLVE_STATUS_INTERNAL_ERROR,
                        TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                        "NLopt rejected an optimization constraint"
                    );
                }
            }
            return std::nullopt;
        }

        std::optional<SolverOutput> optimization_status_failure(
            nlopt_result status
        ) {
            if (status == NLOPT_MAXTIME_REACHED) {
                return failure(
                    TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                    TEXSOLVE_DIAGNOSTIC_DEADLINE,
                    "NLopt deadline exceeded"
                );
            }
            if (status == NLOPT_MAXEVAL_REACHED) {
                return failure(
                    TEXSOLVE_STATUS_RESOURCE_LIMIT,
                    TEXSOLVE_DIAGNOSTIC_ITERATION_LIMIT,
                    "NLopt iteration limit exceeded"
                );
            }
            if (status < 0) {
                return failure(
                    TEXSOLVE_STATUS_NOT_CONVERGED,
                    TEXSOLVE_DIAGNOSTIC_NOT_CONVERGED,
                    "NLopt did not converge"
                );
            }
            return std::nullopt;
        }

        std::optional<SolverOutput> configure_optimization_solver(
            const OptimizationRequest & request,
            OptimizationState & state
        ) {
            nlopt_opt optimizer = state.data.optimizer;
            // Double-precision optimizers cannot resolve more than ~12
            // significant digits; keep the relative tolerance inside that range
            // instead of a fixed 1e-10 that ignored the requested precision.
            state.xtol = std::max(
                kMinOptimizerParameterTolerance,
                std::pow(
                    kDecimalBase,
                    -static_cast<double>(std::min<uint32_t>(
                        request.precision,
                        kMaxOptimizerPrecisionDigits
                    ))
                )
            );
            if (nlopt_set_maxeval(
                    optimizer,
                    static_cast<int>(std::min<uint32_t>(
                        request.max_iterations,
                        kMaxSolverIterations
                    ))
                ) < 0 ||
                nlopt_set_maxtime(
                    optimizer,
                    static_cast<double>(request.deadline_ms) /
                        kMillisecondsPerSecond
                ) < 0 ||
                nlopt_set_xtol_rel(optimizer, state.xtol) < 0) {
                return failure(
                    TEXSOLVE_STATUS_INTERNAL_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                    "NLopt rejected solver limits"
                );
            }
            return std::nullopt;
        }

        std::optional<SolverOutput> run_optimization_solver(
            const OptimizationRequest & request,
            OptimizationState & state
        ) {
            if (auto outcome = configure_optimization_solver(request, state))
                return outcome;
            const nlopt_result status = nlopt_optimize(
                state.data.optimizer,
                state.values.data(),
                &state.optimum_value
            );
            const bool callback_failed =
                state.data.failed ||
                std::any_of(
                    state.constraints.begin(),
                    state.constraints.end(),
                    [](const auto & item) { return item.failed; }
                );
            state.data.optimizer = nullptr;
            state.optimizer.reset();
            if (callback_failed) {
                return failure(
                    TEXSOLVE_STATUS_NOT_CONVERGED,
                    TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE,
                    "NLopt callback evaluation failed"
                );
            }
            return optimization_status_failure(status);
        }

        std::optional<SolverOutput> verify_optimization_bounds(
            const OptimizationState & state,
            double tolerance
        ) {
            for (std::size_t index = 0; index < state.values.size(); ++index) {
                if (!std::isfinite(state.values[index]) ||
                    state.values[index] < state.lower[index] - tolerance ||
                    state.values[index] > state.upper[index] + tolerance) {
                    return failure(
                        TEXSOLVE_STATUS_NOT_CONVERGED,
                        TEXSOLVE_DIAGNOSTIC_NOT_CONVERGED,
                        "optimization solution violates variable bounds"
                    );
                }
            }
            return std::nullopt;
        }

        std::optional<SolverOutput> verify_optimization_constraints(
            const OptimizationState & state,
            double tolerance
        ) {
            for (const auto & constraint : state.constraints) {
                SymEngine::map_basic_basic substitutions;
                for (std::size_t index = 0; index < state.data.symbols.size();
                     ++index) {
                    substitutions[state.data.symbols[index]] =
                        SymEngine::real_double(state.values[index]);
                }
                double residual = 0.0;
                try {
                    residual = SymEngine::eval_double(
                        *constraint.expression->subs(substitutions)
                    );
                } catch (...) {
                    return failure(
                        TEXSOLVE_STATUS_NOT_CONVERGED,
                        TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE,
                        "optimization constraint verification failed"
                    );
                }
                const bool satisfied = constraint.is_equality
                                           ? std::abs(residual) <= tolerance
                                           : residual <= tolerance;
                if (!std::isfinite(residual) || !satisfied) {
                    return failure(
                        TEXSOLVE_STATUS_NOT_CONVERGED,
                        TEXSOLVE_DIAGNOSTIC_NOT_CONVERGED,
                        "optimization constraints are not satisfied; the "
                        "problem may be infeasible"
                    );
                }
            }
            return std::nullopt;
        }

        std::optional<SolverOutput> verify_optimization_solution(
            const OptimizationState & state
        ) {
            // COBYLA can report success for infeasible constraints, so verify
            // the returned point against the bounds and constraint residuals
            // explicitly using a fixed tolerance independent of display
            // precision.
            if (auto outcome =
                    verify_optimization_bounds(state, kFeasibilityTolerance)) {
                return outcome;
            }
            return verify_optimization_constraints(
                state,
                kFeasibilityTolerance
            );
        }

        SolverOutput build_optimization_output(
            const OptimizationRequest & request,
            const OptimizationState & state
        ) {
            SolverOutput output;
            output.root.kind = TEXSOLVE_RESULT_OPTIMUM;
            output.root.backend = "nlopt";
            output.root.children.push_back(build_variable_mapping(
                request.root,
                state.values,
                request.precision
            ));
            output.root.children.push_back(
                scalar("objective", state.optimum_value, request.precision)
            );
            append_converged_metadata(
                output.root,
                state.data.evaluations,
                request.precision
            );
            return output;
        }
    } // namespace

    SolverOutput solve_optimization(const OptimizationRequest & request) {
        if (request.root.kind != NodeKind::Optimization ||
            request.root.children.size() < 2) {
            return failure(
                TEXSOLVE_STATUS_SEMANTIC_ERROR,
                TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                "optimization problem is incomplete"
            );
        }
        const auto objective_position = find_objective_position(request.root);
        const std::size_t variable_count = static_cast<std::size_t>(
            objective_position - request.root.children.begin()
        );
        if (variable_count == 0 ||
            objective_position == request.root.children.end()) {
            return failure(
                TEXSOLVE_STATUS_SEMANTIC_ERROR,
                TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                "optimization objective is missing"
            );
        }
        OptimizationState state;
        if (auto outcome =
                initialize_optimization(request, variable_count, state)) {
            return *outcome;
        }
        if (auto outcome = configure_optimization_constraints(
                request,
                variable_count,
                state
            )) {
            return *outcome;
        }
        if (auto outcome = run_optimization_solver(request, state)) {
            return *outcome;
        }
        if (auto outcome = verify_optimization_solution(state)) {
            return *outcome;
        }
        return build_optimization_output(request, state);
    }

} // namespace texsolve::solver
