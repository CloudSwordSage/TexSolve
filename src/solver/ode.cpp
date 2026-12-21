#include "texsolve/solver/ode.hpp"
#include "texsolve/solver/common.hpp"
#include <cvode/cvode.h>
#include <nvector/nvector_serial.h>
#include <sundials/sundials_context.h>
#include <sunnonlinsol/sunnonlinsol_fixedpoint.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace texsolve::solver {

    namespace {
        constexpr int kOdeSampleCount = 10;
        constexpr double kOdeTimeTolerance = 1e-12;
        constexpr uint32_t kMaxOdePrecisionDigits = 15;
        constexpr double kMinOdeAbsoluteTolerance = 1e-16;
        constexpr double kOdeAbsoluteToleranceScale = 1e-2;
        constexpr int kFixedPointIterations = 3;

        std::string ode_backend_symbol_name(const std::string & name) {
            Node symbol;
            symbol.kind = NodeKind::Symbol;
            symbol.text = name;
            return to_backend_syntax(symbol);
        }

        SymEngine::map_basic_basic ode_binding_substitutions(
            const std::map<std::string, Node> & bindings
        ) {
            SymEngine::map_basic_basic substitutions;
            for (const auto & [name, value] : bindings) {
                substitutions[SymEngine::symbol(
                    ode_backend_symbol_name(name)
                )] = SymEngine::parse(to_backend_syntax(value));
            }
            return substitutions;
        }

        RCP<const Basic> ode_expression(
            const Node & node,
            const std::map<std::string, Node> & bindings
        ) {
            auto expression = SymEngine::parse(to_backend_syntax(node));
            if (!bindings.empty()) {
                const auto substitutions = ode_binding_substitutions(bindings);
                expression = expression->subs(substitutions);
            }
            return expression;
        }

        double ode_scalar_value(
            const Node & node,
            const std::map<std::string, Node> & bindings
        ) {
            return SymEngine::eval_double(*ode_expression(node, bindings));
        }

        struct OdeData {
                std::vector<RCP<const Basic>> expressions;
                std::vector<RCP<const SymEngine::Symbol>> states;
                RCP<const SymEngine::Symbol> time;
                bool failed = false;
        };

        int ode_rhs(
            sunrealtype t,
            N_Vector y,
            N_Vector derivative,
            void * raw
        ) noexcept {
            auto & data = *static_cast<OdeData *>(raw);
            try {
                SymEngine::map_basic_basic substitutions{
                    {data.time, SymEngine::real_double(t)}
                };
                for (std::size_t index = 0; index < data.states.size();
                     ++index) {
                    substitutions[data.states[index]] =
                        SymEngine::real_double(NV_Ith_S(y, index));
                }
                for (std::size_t index = 0; index < data.expressions.size();
                     ++index) {
                    NV_Ith_S(derivative, index) = SymEngine::eval_double(
                        *data.expressions[index]->subs(substitutions)
                    );
                }
                return 0;
            } catch (...) {
                data.failed = true;
                return -1;
            }
        }

        struct OdeProblem {
                std::vector<std::string> state_names;
                std::vector<RCP<const Basic>> expressions;
                std::vector<const Node *> right_hand_sides;
                std::map<std::string, double> initial_values;
                std::optional<double> initial_time;
                std::string time;
        };

        std::optional<SolverOutput> parse_ode_initial_value_clause(
            const Node & clause,
            const Node & left,
            const std::map<std::string, Node> & bindings,
            OdeProblem & problem
        ) {
            std::string name = left.text;
            const auto primes = static_cast<unsigned>(
                std::count(name.begin(), name.end(), '\'')
            );
            name.erase(std::remove(name.begin(), name.end(), '\''), name.end());
            if (primes != 0)
                name += "_d" + std::to_string(primes);
            const double at = ode_scalar_value(left.children.front(), bindings);
            if (problem.initial_time &&
                std::abs(*problem.initial_time - at) > kOdeTimeTolerance) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "ODE initial values must use one initial time"
                );
            }
            problem.initial_time = at;
            problem.initial_values[name] =
                ode_scalar_value(clause.children[1], bindings);
            return std::nullopt;
        }

        void append_ode_derivative_states(
            const Node & clause,
            const std::string & state,
            unsigned order,
            const std::map<std::string, Node> & bindings,
            OdeProblem & problem
        ) {
            for (unsigned derivative = 0; derivative < order; ++derivative) {
                const std::string name =
                    derivative == 0 ? state
                                    : state + "_d" + std::to_string(derivative);
                problem.state_names.push_back(name);
                problem.expressions.push_back(
                    derivative + 1 < order
                        ? RCP<const Basic>(SymEngine::symbol(
                              state + "_d" + std::to_string(derivative + 1)
                          ))
                        : ode_expression(clause.children[1], bindings)
                );
            }
        }

        std::optional<SolverOutput> parse_ode_derivative_time(
            const std::string & denominator,
            OdeProblem & problem
        ) {
            const auto time_position =
                denominator.find_first_not_of("d^0123456789");
            if (time_position == std::string::npos) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "ODE independent variable is missing"
                );
            }
            const std::string current_time(1, denominator[time_position]);
            if (!problem.time.empty() && problem.time != current_time) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "ODE system must use one independent variable"
                );
            }
            problem.time = current_time;
            return std::nullopt;
        }

        std::optional<SolverOutput> parse_ode_derivative_clause(
            const Node & clause,
            const Node & left,
            const std::map<std::string, Node> & bindings,
            OdeProblem & problem
        ) {
            const auto separator = left.text.find('|');
            if (separator == std::string::npos) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "ODE derivative state is missing"
                );
            }
            const auto numerator = left.text.substr(0, separator);
            const auto denominator = left.text.substr(separator + 1);
            unsigned order = 1;
            std::size_t state_begin = 1;
            if (numerator.starts_with("d^")) {
                const auto position =
                    numerator.find_first_not_of("0123456789", 2);
                const auto digits = position == std::string::npos
                                        ? numerator.substr(2)
                                        : numerator.substr(2, position - 2);
                unsigned parsed_order = 0;
                const auto [end, error] = std::from_chars(
                    digits.data(),
                    digits.data() + digits.size(),
                    parsed_order
                );
                if (digits.empty() || error != std::errc{} ||
                    end != digits.data() + digits.size() || parsed_order == 0) {
                    return failure(
                        TEXSOLVE_STATUS_SEMANTIC_ERROR,
                        TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                        "ODE derivative order is invalid"
                    );
                }
                order = parsed_order;
                state_begin =
                    position == std::string::npos ? numerator.size() : position;
            }
            while (state_begin < numerator.size() &&
                   std::isspace(
                       static_cast<unsigned char>(numerator[state_begin])
                   )) {
                ++state_begin;
            }
            auto state_end = numerator.find_last_not_of(" \t\r\n");
            const std::string state = state_begin >= numerator.size() ||
                                              state_end == std::string::npos ||
                                              state_end < state_begin
                                          ? std::string{}
                                          : numerator.substr(
                                                state_begin,
                                                state_end - state_begin + 1
                                            );
            if (state.empty()) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "ODE derivative state is missing"
                );
            }
            if (auto outcome =
                    parse_ode_derivative_time(denominator, problem)) {
                return outcome;
            }
            append_ode_derivative_states(
                clause,
                state,
                order,
                bindings,
                problem
            );
            problem.right_hand_sides.push_back(&clause.children[1]);
            return std::nullopt;
        }

        std::optional<SolverOutput> parse_ode_clauses(
            const Node & root,
            const std::map<std::string, Node> & bindings,
            OdeProblem & problem
        ) {
            for (std::size_t index = 0; index + 2 < root.children.size();
                 ++index) {
                const Node & clause = root.children[index];
                if (clause.kind != NodeKind::Relation ||
                    clause.children.size() != 2) {
                    return failure(
                        TEXSOLVE_STATUS_UNSUPPORTED,
                        TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                        "DAE and BVP are unsupported"
                    );
                }
                const Node & left = clause.children.front();
                if (left.kind == NodeKind::Call && left.children.size() == 1) {
                    if (auto outcome = parse_ode_initial_value_clause(
                            clause,
                            left,
                            bindings,
                            problem
                        )) {
                        return outcome;
                    }
                    continue;
                }
                if (left.kind != NodeKind::Derivative) {
                    return failure(
                        TEXSOLVE_STATUS_UNSUPPORTED,
                        TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                        "DAE and BVP are unsupported"
                    );
                }
                if (auto outcome = parse_ode_derivative_clause(
                        clause,
                        left,
                        bindings,
                        problem
                    )) {
                    return outcome;
                }
            }
            return std::nullopt;
        }

        bool contains_unsupported_ode_state(
            const Node & node,
            const OdeProblem & problem,
            const std::map<std::string, Node> & bindings
        ) {
            if (node.kind == NodeKind::Symbol) {
                if (node.text == problem.time || node.text == "\\pi" ||
                    node.text == "e" || node.text == "i" ||
                    bindings.contains(node.text)) {
                    return false;
                }
                return std::find(
                           problem.state_names.begin(),
                           problem.state_names.end(),
                           node.text
                       ) == problem.state_names.end();
            }
            return std::any_of(
                node.children.begin(),
                node.children.end(),
                [&](const Node & child) {
                    return contains_unsupported_ode_state(
                        child,
                        problem,
                        bindings
                    );
                }
            );
        }

        std::optional<SolverOutput> validate_ode_problem(
            const OdeProblem & problem,
            const std::map<std::string, Node> & bindings
        ) {
            if (problem.state_names.empty() || !problem.initial_time ||
                problem.initial_values.size() != problem.state_names.size()) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "ODE requires a complete initial value for every "
                    "normalized state"
                );
            }
            // An algebraic constraint (a right-hand side referencing a
            // non-state variable) is a DAE rather than an ODE initial value
            // problem.
            for (const Node * right_hand_side : problem.right_hand_sides) {
                if (contains_unsupported_ode_state(
                        *right_hand_side,
                        problem,
                        bindings
                    )) {
                    return failure(
                        TEXSOLVE_STATUS_UNSUPPORTED,
                        TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                        "DAE and BVP are unsupported"
                    );
                }
            }
            return std::nullopt;
        }

        std::optional<SolverOutput> parse_ode_interval(
            const Node & root,
            const OdeProblem & problem,
            const std::map<std::string, Node> & bindings,
            double & t0,
            double & t1
        ) {
            t0 = ode_scalar_value(
                root.children[root.children.size() - 2],
                bindings
            );
            t1 = ode_scalar_value(root.children.back(), bindings);
            if (!(t1 > t0) ||
                std::abs(t0 - *problem.initial_time) > kOdeTimeTolerance) {
                return failure(
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "ODE interval must increase"
                );
            }
            return std::nullopt;
        }

        struct OdeResources {
                SUNContext context = nullptr;
                N_Vector vector = nullptr;
                void * memory = nullptr;
                SUNNonlinearSolver nonlinear_solver = nullptr;
        };

        struct OdeIntegration {
                const OdeRequest & request;
                OdeProblem & problem;
                OdeResources resources;
                OdeData data;
                std::chrono::steady_clock::time_point deadline{};
                double t0 = 0.0;
                double t1 = 0.0;
                int flag = 0;
                long steps = 0;
                bool deadline_hit = false;
                SolverOutput output;
        };

        void release_ode_resources_on_allocation_failure(
            OdeResources & resources
        ) {
            if (resources.vector != nullptr)
                N_VDestroy(resources.vector);
            if (resources.memory != nullptr)
                CVodeFree(&resources.memory);
            if (resources.nonlinear_solver != nullptr) {
                SUNNonlinSolFree(resources.nonlinear_solver);
            }
            SUNContext_Free(&resources.context);
        }

        void release_ode_resources(OdeResources & resources) {
            if (resources.memory != nullptr)
                CVodeFree(&resources.memory);
            if (resources.nonlinear_solver != nullptr) {
                SUNNonlinSolFree(resources.nonlinear_solver);
                resources.nonlinear_solver = nullptr;
            }
            if (resources.vector != nullptr) {
                N_VDestroy(resources.vector);
                resources.vector = nullptr;
            }
            if (resources.context != nullptr) {
                SUNContext_Free(&resources.context);
                resources.context = nullptr;
            }
        }

        std::optional<SolverOutput> create_ode_resources(
            OdeIntegration & integration
        ) {
            OdeResources & resources = integration.resources;
            if (SUNContext_Create(SUN_COMM_NULL, &resources.context) !=
                SUN_SUCCESS) {
                return failure(
                    TEXSOLVE_STATUS_INTERNAL_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                    "SUNDIALS context creation failed"
                );
            }
            resources.vector = N_VNew_Serial(
                static_cast<sunindextype>(
                    integration.problem.state_names.size()
                ),
                resources.context
            );
            resources.memory = CVodeCreate(CV_ADAMS, resources.context);
            resources.nonlinear_solver = resources.vector == nullptr
                                             ? nullptr
                                             : SUNNonlinSol_FixedPoint(
                                                   resources.vector,
                                                   kFixedPointIterations,
                                                   resources.context
                                               );
            if (resources.vector == nullptr || resources.memory == nullptr ||
                resources.nonlinear_solver == nullptr) {
                release_ode_resources_on_allocation_failure(resources);
                return failure(
                    TEXSOLVE_STATUS_INTERNAL_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                    "SUNDIALS allocation failed"
                );
            }
            return std::nullopt;
        }

        // Derive SUNDIALS tolerances from the requested precision, clamped to
        // the double-precision limit; the previous fixed 1e-9 dominated
        // high-precision requests.
        std::pair<double, double> ode_tolerances(uint32_t precision) {
            const uint32_t tolerance_digits =
                std::min<uint32_t>(precision, kMaxOdePrecisionDigits);
            const double relative =
                std::pow(kDecimalBase, -static_cast<double>(tolerance_digits));
            const double absolute = std::max(
                kMinOdeAbsoluteTolerance,
                relative * kOdeAbsoluteToleranceScale
            );
            return {relative, absolute};
        }

        void initialize_cvode_data_and_state(OdeIntegration & integration) {
            OdeData & data = integration.data;
            data.expressions = std::move(integration.problem.expressions);
            data.time = SymEngine::symbol(integration.problem.time);
            OdeResources & resources = integration.resources;
            for (std::size_t index = 0;
                 index < integration.problem.state_names.size();
                 ++index) {
                data.states.push_back(
                    SymEngine::symbol(integration.problem.state_names[index])
                );
                NV_Ith_S(resources.vector, index) =
                    integration.problem
                        .initial_values[integration.problem.state_names[index]];
            }
        }

        void initialize_ode_integration(OdeIntegration & integration) {
            initialize_cvode_data_and_state(integration);
            OdeData & data = integration.data;
            OdeResources & resources = integration.resources;
            int flag = CVodeInit(
                resources.memory,
                ode_rhs,
                integration.t0,
                resources.vector
            );
            const auto [relative_tolerance, absolute_tolerance] =
                ode_tolerances(integration.request.precision);
            flag = flag < 0 ? flag
                            : CVodeSStolerances(
                                  resources.memory,
                                  relative_tolerance,
                                  absolute_tolerance
                              );
            flag = flag < 0 ? flag : CVodeSetUserData(resources.memory, &data);
            flag = flag < 0 ? flag
                            : CVodeSetNonlinearSolver(
                                  resources.memory,
                                  resources.nonlinear_solver
                              );
            flag = flag < 0 ? flag
                            : CVodeSetMaxNumSteps(
                                  resources.memory,
                                  static_cast<long>(std::min<uint32_t>(
                                      integration.request.max_iterations,
                                      kMaxSolverIterations
                                  ))
                              );
            integration.flag = flag;
        }

        SolverNode make_ode_sample(
            const OdeProblem & problem,
            N_Vector vector,
            double time,
            uint32_t precision
        ) {
            SolverNode sample;
            sample.kind = TEXSOLVE_RESULT_SAMPLE;
            sample.children.push_back(scalar("t", time, precision));
            for (std::size_t index = 0; index < problem.state_names.size();
                 ++index) {
                sample.children.push_back(scalar(
                    problem.state_names[index],
                    NV_Ith_S(vector, index),
                    precision
                ));
            }
            return sample;
        }

        bool ode_integration_deadline_hit(const OdeIntegration & integration) {
            return std::chrono::steady_clock::now() >= integration.deadline;
        }

        double ode_sample_target(
            const OdeIntegration & integration,
            int index
        ) {
            return integration.t0 + (integration.t1 - integration.t0) *
                                        static_cast<double>(index) /
                                        static_cast<double>(kOdeSampleCount);
        }

        void run_ode_integration(OdeIntegration & integration) {
            SolverOutput & output = integration.output;
            output.root.kind = TEXSOLVE_RESULT_TRAJECTORY;
            output.root.backend = "sundials";
            output.root.children.push_back(make_ode_sample(
                integration.problem,
                integration.resources.vector,
                integration.t0,
                integration.request.precision
            ));
            double reached = integration.t0;
            for (int index = 1;
                 integration.flag >= 0 && index <= kOdeSampleCount;
                 ++index) {
                if (ode_integration_deadline_hit(integration)) {
                    integration.deadline_hit = true;
                    integration.flag = -1;
                    break;
                }
                const double target = ode_sample_target(integration, index);
                integration.flag = CVode(
                    integration.resources.memory,
                    target,
                    integration.resources.vector,
                    &reached,
                    CV_NORMAL
                );
                if (integration.flag >= 0) {
                    output.root.children.push_back(make_ode_sample(
                        integration.problem,
                        integration.resources.vector,
                        reached,
                        integration.request.precision
                    ));
                }
            }
        }

        SolverOutput finalize_ode_integration(OdeIntegration & integration) {
            CVodeGetNumSteps(integration.resources.memory, &integration.steps);
            const bool callback_failed = integration.data.failed;
            release_ode_resources(integration.resources);
            if (integration.deadline_hit) {
                return failure(
                    TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                    TEXSOLVE_DIAGNOSTIC_DEADLINE,
                    "SUNDIALS request deadline exceeded"
                );
            }
            if (callback_failed) {
                return failure(
                    TEXSOLVE_STATUS_NOT_CONVERGED,
                    TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE,
                    "SUNDIALS RHS evaluation failed"
                );
            }
            if (integration.flag < 0) {
                return failure(
                    TEXSOLVE_STATUS_NOT_CONVERGED,
                    TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE,
                    "SUNDIALS integration failed"
                );
            }
            integration.output.root.metadata.push_back(
                integer_node("steps", integration.steps)
            );
            integration.output.root.metadata.push_back(
                exact_scalar("termination_reason", "converged")
            );
            append_precision_metadata(
                integration.output.root,
                integration.request.precision
            );
            return std::move(integration.output);
        }

        SolverOutput integrate_ode(
            const OdeRequest & request,
            OdeProblem & problem,
            double t0,
            double t1,
            std::chrono::steady_clock::time_point deadline
        ) {
            OdeIntegration integration{
                request,
                problem,
                OdeResources{},
                OdeData{},
                deadline,
                0.0,
                0.0,
                0,
                0,
                false,
                SolverOutput{}
            };
            integration.t0 = t0;
            integration.t1 = t1;
            if (auto outcome = create_ode_resources(integration)) {
                return *outcome;
            }
            try {
                initialize_ode_integration(integration);
                run_ode_integration(integration);
            } catch (...) {
                release_ode_resources(integration.resources);
                throw;
            }
            return finalize_ode_integration(integration);
        }
    } // namespace

    SolverOutput solve_ode(const OdeRequest & request) {
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(request.deadline_ms);
        if (request.root.kind != NodeKind::Ode ||
            request.root.children.size() < 4) {
            return failure(
                TEXSOLVE_STATUS_SEMANTIC_ERROR,
                TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                "ODE IVP is incomplete"
            );
        }
        OdeProblem problem;
        if (auto outcome =
                parse_ode_clauses(request.root, request.bindings, problem)) {
            return *outcome;
        }
        if (auto outcome = validate_ode_problem(problem, request.bindings)) {
            return *outcome;
        }
        double t0 = 0.0;
        double t1 = 0.0;
        if (auto outcome = parse_ode_interval(
                request.root,
                problem,
                request.bindings,
                t0,
                t1
            )) {
            return *outcome;
        }
        return integrate_ode(request, problem, t0, t1, deadline);
    }

} // namespace texsolve::solver
