#include "texsolve/solver/equation.hpp"
#include "texsolve/solver/common.hpp"
#include "texsolve/solver/inequality.hpp"
#include "texsolve/solver/polynomial.hpp"
#include "texsolve/solver/radical.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace texsolve::solver {

    namespace {
        constexpr uint32_t kMaxNewtonIterations = 1000;
        constexpr double kNewtonResidualTolerance = 1e-12;
        constexpr double kNewtonSlopeTolerance = 1e-14;
        constexpr double kRootOrderImaginaryTolerance = 1e-12;

        std::string backend_symbol_name(const std::string & name) {
            Node symbol;
            symbol.kind = NodeKind::Symbol;
            symbol.text = name;
            return to_backend_syntax(symbol);
        }

        struct OrderedRoot {
                RCP<const Basic> value;
                std::complex<double> approximate;
        };

        SolverOutput build_linear_system_output(
            const std::vector<std::string> & symbols,
            const SymEngine::DenseMatrix & solution,
            uint32_t precision
        ) {
            SolverOutput output;
            output.root.kind = TEXSOLVE_RESULT_MAPPING;
            output.root.backend = "symengine";
            for (std::size_t index = 0; index < symbols.size(); ++index) {
                output.root.children.push_back(basic_scalar(
                    symbols[index],
                    *solution.get(static_cast<unsigned>(index), 0),
                    precision
                ));
            }
            append_precision_metadata(output.root, precision);
            return output;
        }

        bool is_linear_in_unknowns(
            const std::vector<RCP<const Basic>> & expressions,
            const std::vector<RCP<const SymEngine::Symbol>> & unknowns
        ) {
            for (const auto & expression : expressions) {
                for (const auto & unknown : unknowns) {
                    const auto derivative = expression->diff(unknown);
                    for (const auto & symbol :
                         SymEngine::free_symbols(*derivative)) {
                        for (const auto & candidate : unknowns) {
                            if (SymEngine::eq(*symbol, *candidate))
                                return false;
                        }
                    }
                }
            }
            return true;
        }

        SolverOutput solve_equation_cases(
            const SolveRequest & request,
            std::chrono::steady_clock::time_point deadline
        ) {
            const auto & root = request.root;
            if (root.children.empty()) {
                return failure(
                    TEXSOLVE_STATUS_INVALID_ARGUMENT,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "equation system is empty"
                );
            }
            for (const auto & equation : root.children) {
                if (equation.kind != NodeKind::Relation ||
                    equation.text != "=" || equation.children.size() != 2) {
                    return failure(
                        TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                        TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                        "equation systems must contain equality relations"
                    );
                }
            }
            std::vector<std::string> all_symbols;
            for (const auto & equation : root.children)
                collect_symbols(equation, all_symbols);
            std::vector<std::string> unbound_symbols;
            for (const auto & name : all_symbols) {
                if (!request.bindings.contains(name))
                    unbound_symbols.push_back(name);
            }
            std::vector<std::string> symbols;
            bool substitute_bindings = false;
            if (!unbound_symbols.empty() &&
                unbound_symbols.size() == root.children.size()) {
                symbols = unbound_symbols;
                substitute_bindings = true;
            } else if (all_symbols.size() == root.children.size()) {
                symbols = all_symbols;
            } else {
                return failure(
                    TEXSOLVE_STATUS_INVALID_ARGUMENT,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "linear system must have one equation per unknown"
                );
            }
            std::sort(symbols.begin(), symbols.end());
            SymEngine::map_basic_basic substitutions;
            if (substitute_bindings) {
                for (const auto & name : all_symbols) {
                    if (!request.bindings.contains(name))
                        continue;
                    substitutions[SymEngine::symbol(
                        backend_symbol_name(name)
                    )] =
                        SymEngine::parse(
                            to_backend_syntax(request.bindings.at(name))
                        );
                }
            }
            std::vector<RCP<const Basic>> expressions;
            expressions.reserve(root.children.size());
            for (const auto & equation : root.children) {
                if (is_deadline_exceeded(deadline))
                    return deadline_failure("equation solve deadline exceeded");
                auto expression = parse_expression_difference(
                    equation.children[0],
                    equation.children[1]
                );
                if (!substitutions.empty())
                    expression = expression->subs(substitutions);
                expressions.push_back(std::move(expression));
            }
            std::vector<RCP<const SymEngine::Symbol>> unknowns;
            SymEngine::map_basic_basic zeros;
            for (const auto & name : symbols) {
                const auto unknown =
                    SymEngine::symbol(backend_symbol_name(name));
                unknowns.push_back(unknown);
                zeros[unknown] = SymEngine::zero;
            }
            if (!is_linear_in_unknowns(expressions, unknowns)) {
                return failure(
                    TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "nonlinear equation systems are not supported by the "
                    "analytic solver"
                );
            }
            const auto size = static_cast<unsigned>(symbols.size());
            SymEngine::DenseMatrix coefficients(size, size);
            SymEngine::DenseMatrix constants(size, 1);
            for (unsigned row = 0; row < size; ++row) {
                const auto & expression = expressions[row];
                constants.set(row, 0, SymEngine::neg(expression->subs(zeros)));
                for (unsigned col = 0; col < size; ++col) {
                    coefficients.set(row, col, expression->diff(unknowns[col]));
                }
            }
            try {
                if (SymEngine::is_number_and_zero(
                        *SymEngine::simplify(coefficients.det())
                    )) {
                    return failure(
                        TEXSOLVE_STATUS_SEMANTIC_ERROR,
                        TEXSOLVE_DIAGNOSTIC_SINGULAR_MATRIX,
                        "linear system is singular or underdetermined"
                    );
                }
                SymEngine::DenseMatrix solution(size, 1);
                SymEngine::LU_solve(coefficients, constants, solution);
                return build_linear_system_output(
                    symbols,
                    solution,
                    request.precision_digits
                );
            } catch (const std::exception & error) {
                return failure(
                    TEXSOLVE_STATUS_INTERNAL_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                    std::string("linear system solve failed: ") + error.what()
                );
            }
        }

        struct NewtonOutcome {
                bool converged = false;
                bool deadline_exceeded = false;
        };

        NewtonOutcome newton_iterate(
            const EquationContext & context,
            const EquationState & state,
            const RCP<const Basic> & derivative,
            double & value
        ) {
            const uint32_t iteration_limit = std::min<uint32_t>(
                context.max_iterations,
                kMaxNewtonIterations
            );
            bool converged = false;
            for (uint32_t iteration = 0; iteration < iteration_limit;
                 ++iteration) {
                if (is_deadline_exceeded(context.deadline))
                    return {false, true};
                const auto substitution = SymEngine::map_basic_basic{
                    {state.variable, SymEngine::real_double(value)}
                };
                const double residual = SymEngine::eval_double(
                    *state.expression->subs(substitution)
                );
                const double slope =
                    SymEngine::eval_double(*derivative->subs(substitution));
                if (std::abs(residual) < kNewtonResidualTolerance) {
                    converged = true;
                    break;
                }
                if (std::abs(slope) < kNewtonSlopeTolerance)
                    break;
                value -= residual / slope;
            }
            return {converged, false};
        }

        std::optional<SolverOutput> solve_fallback_numeric_roots(
            const EquationContext & context,
            EquationState & state
        ) {
            if (const auto numeric_roots =
                    numeric_polynomial_roots(state.expression, state.variable);
                numeric_roots && !numeric_roots->empty()) {
                return numeric_polynomial_root_set(
                    *numeric_roots,
                    context.precision
                );
            }
            const auto initial = context.bindings.find(state.symbols.front());
            if (initial == context.bindings.end()) {
                return failure(
                    TEXSOLVE_STATUS_INVALID_ARGUMENT,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "no analytic solution is available for this equation; "
                    "provide a numeric initial value or interval"
                );
            }
            double value = scalar_value(initial->second);
            const auto derivative = state.expression->diff(state.variable);
            const auto outcome =
                newton_iterate(context, state, derivative, value);
            if (outcome.deadline_exceeded) {
                return deadline_failure("equation solve deadline exceeded");
            }
            if (!outcome.converged) {
                return failure(
                    TEXSOLVE_STATUS_NOT_CONVERGED,
                    TEXSOLVE_DIAGNOSTIC_NOT_CONVERGED,
                    "numeric root search did not converge"
                );
            }
            state.values.push_back(SymEngine::real_double(value));
            return std::nullopt;
        }

        std::optional<long> compute_root_multiplicity(
            const EquationContext & context,
            const EquationState & state,
            const RCP<const Basic> & value
        ) {
            long multiplicity = 0;
            auto derivative = state.expression;
            while (!SymEngine::is_number_and_zero(*derivative)) {
                if (is_deadline_exceeded(context.deadline))
                    return std::nullopt;
                const auto at_root = derivative->subs({
                    {state.variable, value}
                });
                if (!SymEngine::is_number_and_zero(*at_root))
                    break;
                ++multiplicity;
                derivative = derivative->diff(state.variable);
            }
            return std::max<long>(1, multiplicity);
        }

        std::optional<SolverNode> build_ordered_root_node(
            const EquationContext & context,
            const EquationState & state,
            const RCP<const Basic> & value
        ) {
            const bool local = SymEngine::is_a<SymEngine::RealDouble>(*value);
            long multiplicity = 1;
            if (!local) {
                const auto computed =
                    compute_root_multiplicity(context, state, value);
                if (!computed)
                    return std::nullopt;
                multiplicity = *computed;
            }
            auto value_node = basic_scalar("value", *value, context.precision);
            return make_root_node(
                std::move(value_node),
                multiplicity,
                local ? "local" : "analytic"
            );
        }

        bool ordered_root_less(
            const OrderedRoot & left,
            const OrderedRoot & right
        ) {
            const bool left_real = std::abs(left.approximate.imag()) <
                                   kRootOrderImaginaryTolerance;
            const bool right_real = std::abs(right.approximate.imag()) <
                                    kRootOrderImaginaryTolerance;
            if (left_real != right_real)
                return left_real;
            if (left.approximate.real() != right.approximate.real()) {
                return left.approximate.real() < right.approximate.real();
            }
            if (left.approximate.imag() != right.approximate.imag()) {
                return left.approximate.imag() < right.approximate.imag();
            }
            return SymEngine::str(*left.value) < SymEngine::str(*right.value);
        }

        SolverOutput build_ordered_root_set(
            const EquationContext & context,
            EquationState & state
        ) {
            for (auto & value : state.values) {
                value = normalize_integer_radicals(SymEngine::simplify(value));
            }
            std::vector<OrderedRoot> ordered;
            ordered.reserve(state.values.size());
            for (const auto & value : state.values) {
                ordered.push_back(
                    {value, SymEngine::eval_complex_double(*value)}
                );
            }
            std::sort(ordered.begin(), ordered.end(), ordered_root_less);
            SolverOutput output =
                make_root_set_output("symengine", context.precision);
            for (const auto & ordered_root : ordered) {
                const auto root_node =
                    build_ordered_root_node(context, state, ordered_root.value);
                if (!root_node) {
                    return deadline_failure(
                        "root multiplicity deadline exceeded"
                    );
                }
                output.root.children.push_back(std::move(*root_node));
            }
            return output;
        }

        std::optional<SolverOutput> solve_symbolic_shortcuts(
            const EquationContext & context,
            EquationState & state
        ) {
            if (state.values.empty() &&
                (SymEngine::is_a<SymEngine::ImageSet>(*state.solutions) ||
                 SymEngine::is_a<SymEngine::Union>(*state.solutions))) {
                return solve_image_set_solution(context, state.solutions);
            }
            if (state.values.empty() && state.radical_solution_set_is_finite) {
                return make_root_set_output("symengine", context.precision);
            }
            if (state.values.empty()) {
                if (auto outcome =
                        solve_fallback_numeric_roots(context, state)) {
                    return std::move(*outcome);
                }
            }
            return std::nullopt;
        }

        SolverOutput solve_symbolic_equation(
            const EquationContext & context,
            EquationState & state
        ) {
            if (state.expression.is_null()) {
                state.expression = parse_expression_difference(
                    context.root.children[0],
                    context.root.children[1]
                );
            }
            const auto solutions = compute_symbolic_solutions(context, state);
            if (!solutions) {
                return deadline_failure("equation solve deadline exceeded");
            }
            if (is_deadline_exceeded(context.deadline)) {
                return deadline_failure("equation solve deadline exceeded");
            }
            state.solutions = *solutions;
            state.values = state.precomputed_root_values;
            if (state.values.empty() &&
                SymEngine::is_a<SymEngine::FiniteSet>(*state.solutions)) {
                state.values = state.solutions->get_args();
            }
            if (auto outcome = search_radical_solutions(context, state)) {
                return std::move(*outcome);
            }
            if (auto outcome = solve_symbolic_shortcuts(context, state)) {
                return std::move(*outcome);
            }
            return build_ordered_root_set(context, state);
        }

        void try_precompute_cube_roots(
            const EquationContext & context,
            EquationState & state
        ) {
            if (state.fold != nullptr)
                return;
            match_cube_equation(
                context.root.children[0],
                context.root.children[1],
                state.symbols.front(),
                state.precomputed_root_values
            ) ||
                match_cube_equation(
                    context.root.children[1],
                    context.root.children[0],
                    state.symbols.front(),
                    state.precomputed_root_values
                );
        }

        std::optional<SolverOutput> solve_fold_equation_shortcut(
            const EquationContext & context,
            EquationState & state
        ) {
            const Node * target = finite_product_target(
                context.root,
                state.fold,
                state.symbols.front()
            );
            if (target != nullptr) {
                return solve_finite_product_equation(
                    context,
                    *target,
                    state.symbols.front()
                );
            }
            if (!context.bindings.contains(state.symbols.front()) &&
                is_sine_equation(context.root, state.symbols.front())) {
                return solve_sine_equation(context, state.symbols.front());
            }
            return std::nullopt;
        }

        SolverOutput solve_equation_expression(
            const EquationContext & context,
            std::vector<std::string> symbols
        ) {
            EquationState state;
            state.symbols = std::move(symbols);
            state.fold = find_fold_node(context.root);
            if (state.fold == nullptr) {
                if (auto outcome = prepare_non_fold_equation(context, state)) {
                    return std::move(*outcome);
                }
            }
            if (state.symbols.size() != 1) {
                return failure(
                    TEXSOLVE_STATUS_INVALID_ARGUMENT,
                    TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                    "one-variable solve requires exactly one unknown"
                );
            }
            state.variable = SymEngine::symbol(state.symbols.front());
            try_precompute_cube_roots(context, state);
            if (auto outcome = solve_fold_equation_shortcut(context, state)) {
                return std::move(*outcome);
            }
            return solve_symbolic_equation(context, state);
        }

        SolverOutput unsupported_equation_request() {
            return failure(
                TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                "solve requires an equation or inequality"
            );
        }
    } // namespace

    SolverOutput solve_equation(const SolveRequest & request) {
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(request.deadline_ms);
        if (request.root.kind == NodeKind::Relation &&
            request.root.text == "cases") {
            return solve_equation_cases(request, deadline);
        }
        if (request.root.kind != NodeKind::Relation ||
            request.root.children.size() != 2) {
            return unsupported_equation_request();
        }
        if (request.root.text != "=") {
            if (is_inequality_relation(request.root.text)) {
                return solve_inequality(
                    request.root,
                    request.precision_digits,
                    deadline
                );
            }
            return unsupported_equation_request();
        }
        std::vector<std::string> symbols;
        collect_symbols(request.root, symbols);
        const EquationContext context{
            request.root,
            request.bindings,
            request.max_iterations,
            request.precision_digits,
            deadline
        };
        return handle_analytic_errors([&] {
            return solve_equation_expression(context, std::move(symbols));
        });
    }

} // namespace texsolve::solver
