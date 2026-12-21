#include "texsolve/solver/ceres.hpp"
#include "texsolve/solver/common.hpp"

#if defined(_WIN32)
#define j0 _j0
#define j1 _j1
#define jn _jn
#endif
#include <ceres/ceres.h>
#if defined(_WIN32)
#undef j0
#undef j1
#undef jn
#endif

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace texsolve::solver {

    namespace {
        constexpr uint32_t kMaxLeastSquaresPrecisionDigits = 14;
        constexpr double kMinLeastSquaresTolerance = 1e-14;
        constexpr double kCeresStepTolerance = 1e-6;
        constexpr double kCeresStepScaleFloor = 1.0;
        constexpr double kCentralDifferenceDivisor = 2.0;

        struct CeresResidualData final : ceres::FirstOrderFunction {
                std::vector<RCP<const Basic>> residuals;
                std::vector<RCP<const SymEngine::Symbol>> symbols;

                double cost_at(const double * parameters) const {
                    SymEngine::map_basic_basic substitutions;
                    for (std::size_t index = 0; index < symbols.size();
                         ++index) {
                        substitutions[symbols[index]] =
                            SymEngine::real_double(parameters[index]);
                    }
                    double cost = 0.0;
                    for (std::size_t index = 0; index < residuals.size();
                         ++index) {
                        const double value = SymEngine::eval_double(
                            *residuals[index]->subs(substitutions)
                        );
                        cost += value * value;
                    }
                    return cost;
                }

                bool Evaluate(
                    const double * parameters,
                    double * cost,
                    double * gradient
                ) const override {
                    try {
                        *cost = cost_at(parameters);
                        if (gradient == nullptr)
                            return true;
                        std::vector<double> perturbed(
                            parameters,
                            parameters + symbols.size()
                        );
                        for (std::size_t index = 0; index < symbols.size();
                             ++index) {
                            const double step = kCeresStepTolerance *
                                                std::max(
                                                    kCeresStepScaleFloor,
                                                    std::abs(parameters[index])
                                                );
                            perturbed[index] = parameters[index] + step;
                            const double upper = cost_at(perturbed.data());
                            perturbed[index] = parameters[index] - step;
                            const double lower = cost_at(perturbed.data());
                            perturbed[index] = parameters[index];
                            gradient[index] =
                                (upper - lower) /
                                (kCentralDifferenceDivisor * step);
                        }
                        return true;
                    } catch (const std::exception &) {
                        return false;
                    }
                }

                int NumParameters() const override {
                    return static_cast<int>(symbols.size());
                }
        };

        struct LeastSquaresState {
                std::unique_ptr<CeresResidualData> data;
                std::vector<double> values;
                std::size_t variable_count = 0;
        };

        std::optional<SolverOutput> initialize_least_squares(
            const LeastSquaresRequest & request,
            LeastSquaresState & state
        ) {
            state.values.resize(state.variable_count);
            auto data = std::make_unique<CeresResidualData>();
            for (std::size_t index = 0; index < state.variable_count; ++index) {
                const auto & name = request.root.children[index].text;
                const auto initial = request.bindings.find(name);
                if (initial == request.bindings.end()) {
                    return failure(
                        TEXSOLVE_STATUS_INVALID_ARGUMENT,
                        TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                        "least squares requires an initial value for every "
                        "variable"
                    );
                }
                data->symbols.push_back(SymEngine::symbol(name));
                state.values[index] = scalar_value(initial->second);
            }
            state.data = std::move(data);
            return std::nullopt;
        }

        std::optional<SolverOutput> solve_ceres_problem(
            const LeastSquaresRequest & request,
            ceres::GradientProblem & problem,
            std::vector<double> & values,
            ceres::GradientProblemSolver::Summary & summary
        ) {
            ceres::GradientProblemSolver::Options options;
            options.max_num_iterations = static_cast<int>(
                std::min<uint32_t>(request.max_iterations, kMaxSolverIterations)
            );
            options.max_solver_time_in_seconds =
                static_cast<double>(request.deadline_ms) /
                kMillisecondsPerSecond;
            const double tolerance = std::max(
                kMinLeastSquaresTolerance,
                std::pow(
                    kDecimalBase,
                    -static_cast<double>(std::min<uint32_t>(
                        request.precision,
                        kMaxLeastSquaresPrecisionDigits
                    ))
                )
            );
            options.function_tolerance = tolerance;
            options.gradient_tolerance = tolerance;
            options.parameter_tolerance = tolerance;
            options.logging_type = ceres::SILENT;
            ceres::Solve(options, problem, values.data(), &summary);
            if (!summary.IsSolutionUsable() ||
                summary.termination_type != ceres::CONVERGENCE) {
                return failure(
                    TEXSOLVE_STATUS_NOT_CONVERGED,
                    TEXSOLVE_DIAGNOSTIC_NOT_CONVERGED,
                    "Ceres least-squares solve did not converge"
                );
            }
            return std::nullopt;
        }

        SolverOutput build_least_squares_output(
            const Node & root,
            const std::vector<double> & values,
            const ceres::GradientProblemSolver::Summary & summary,
            uint32_t precision
        ) {
            SolverOutput output;
            output.root.kind = TEXSOLVE_RESULT_OPTIMUM;
            output.root.backend = "ceres";
            output.root.children.push_back(
                build_variable_mapping(root, values, precision)
            );
            output.root.children.push_back(
                scalar("objective", summary.final_cost, precision)
            );
            append_converged_metadata(
                output.root,
                static_cast<long>(summary.iterations.size()),
                precision
            );
            return output;
        }

        void append_ceres_residuals(
            const std::vector<Node> & residuals,
            CeresResidualData & data
        ) {
            for (const auto & residual : residuals) {
                data.residuals.push_back(
                    SymEngine::parse(to_backend_syntax(residual))
                );
            }
        }
    } // namespace

    SolverOutput solve_least_squares(const LeastSquaresRequest & request) {
        const auto objective_position = find_objective_position(request.root);
        const std::size_t variable_count = static_cast<std::size_t>(
            objective_position - request.root.children.begin()
        );
        if (variable_count == 0 || request.residuals.empty()) {
            return failure(
                TEXSOLVE_STATUS_INVALID_ARGUMENT,
                TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                "least squares requires variables and residuals"
            );
        }
        LeastSquaresState state;
        state.variable_count = variable_count;
        if (auto outcome = initialize_least_squares(request, state)) {
            return *outcome;
        }
        auto data = std::move(state.data);
        append_ceres_residuals(request.residuals, *data);
        // GradientProblem takes ownership of the function; transfer only after
        // every operation that can throw has completed.
        ceres::GradientProblem problem(data.release());
        ceres::GradientProblemSolver::Summary summary;
        if (auto outcome =
                solve_ceres_problem(request, problem, state.values, summary)) {
            return *outcome;
        }
        return build_least_squares_output(
            request.root,
            state.values,
            summary,
            request.precision
        );
    }

} // namespace texsolve::solver
