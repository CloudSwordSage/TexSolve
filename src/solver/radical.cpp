#include "texsolve/solver/radical.hpp"
#include "texsolve/solver/common.hpp"
#include "texsolve/solver/polynomial.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace texsolve::solver {

    constexpr std::string_view kSqrtCallPrefix = "sqrt:";

    const Node * find_fold_node(const Node & root) {
        if (root.children[0].kind == NodeKind::Fold)
            return &root.children[0];
        if (root.children[1].kind == NodeKind::Fold)
            return &root.children[1];
        return nullptr;
    }

    namespace {
        void substitute_bound_parameters(
            const EquationContext & context,
            EquationState & state
        ) {
            if (state.symbols.size() <= 1)
                return;
            std::vector<std::string> unbound;
            for (const auto & name : state.symbols) {
                if (!context.bindings.contains(name))
                    unbound.push_back(name);
            }
            if (unbound.size() == 1 && unbound.size() < state.symbols.size()) {
                SymEngine::map_basic_basic substitutions;
                for (const auto & name : state.symbols) {
                    if (name == unbound.front())
                        continue;
                    substitutions[SymEngine::symbol(name)] = SymEngine::parse(
                        to_backend_syntax(context.bindings.at(name))
                    );
                }
                state.expression = state.expression->subs(substitutions);
                state.symbols = unbound;
            }
        }

        std::optional<SolverOutput> zero_numerator_outcome(
            const RCP<const Basic> & expression,
            uint32_t precision
        ) {
            RCP<const Basic> numerator;
            RCP<const Basic> denominator;
            SymEngine::as_numer_denom(
                expression,
                SymEngine::outArg(numerator),
                SymEngine::outArg(denominator)
            );
            if (SymEngine::free_symbols(*numerator).empty() &&
                !SymEngine::is_number_and_zero(*numerator)) {
                return empty_root_set(precision);
            }
            return std::nullopt;
        }

        bool is_absolute_call(const Node & node) {
            return node.kind == NodeKind::Call && node.text == "abs" &&
                   node.children.size() == 1;
        }

        struct ExactRationalConstant {
                RCP<const Basic> expression;
                double numeric = 0.0;
        };

        std::optional<ExactRationalConstant> parse_exact_rational_constant(
            const Node & node
        ) {
            auto expression = SymEngine::parse(to_backend_syntax(node));
            const bool is_exact_rational =
                (SymEngine::is_a<SymEngine::Integer>(*expression) ||
                 SymEngine::is_a<SymEngine::Rational>(*expression)) &&
                SymEngine::free_symbols(*expression).empty();
            if (!is_exact_rational)
                return std::nullopt;
            double numeric = 0.0;
            try {
                numeric = SymEngine::eval_double(*expression);
            } catch (...) {
                numeric = kFallbackEvaluationValue;
            }
            return ExactRationalConstant{std::move(expression), numeric};
        }

        std::optional<SolverOutput> simplify_absolute_equation(
            const EquationContext & context,
            EquationState & state
        ) {
            if (state.symbols.size() != 1 ||
                is_absolute_call(context.root.children[0]) ==
                    is_absolute_call(context.root.children[1])) {
                return std::nullopt;
            }
            const bool left_is_absolute =
                is_absolute_call(context.root.children[0]);
            const Node & absolute_node = left_is_absolute
                                             ? context.root.children[0]
                                             : context.root.children[1];
            const Node & other_node = left_is_absolute
                                          ? context.root.children[1]
                                          : context.root.children[0];
            const auto constant = parse_exact_rational_constant(other_node);
            if (!constant)
                return std::nullopt;
            if (constant->numeric < 0)
                return empty_root_set(context.precision);
            const auto inner = SymEngine::parse(
                to_backend_syntax(absolute_node.children.front())
            );
            if (constant->numeric == 0) {
                state.expression = inner;
            } else {
                state.expression = SymEngine::mul(
                    SymEngine::sub(inner, constant->expression),
                    SymEngine::add(inner, constant->expression)
                );
            }
            return std::nullopt;
        }
    } // namespace

    std::optional<SolverOutput> prepare_non_fold_equation(
        const EquationContext & context,
        EquationState & state
    ) {
        state.expression = parse_expression_difference(
            context.root.children[0],
            context.root.children[1]
        );
        if (SymEngine::is_number_and_zero(*state.expression)) {
            const std::string unknown =
                state.symbols.empty() ? "x" : state.symbols.front();
            return symbolic_solution(
                unknown + " \\in \\mathbb{R}",
                context.precision
            );
        }
        substitute_bound_parameters(context, state);
        if (state.symbols.size() > 1) {
            return failure(
                TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                "equation with multiple unbound symbols is unsupported; "
                "bind parameters or use a relation set"
            );
        }
        if (state.symbols.size() == 1) {
            if (auto outcome = zero_numerator_outcome(
                    state.expression,
                    context.precision
                )) {
                return outcome;
            }
        }
        return simplify_absolute_equation(context, state);
    }

    namespace {
        bool is_cube_power_of(
            const Node & power_node,
            std::string_view variable
        ) {
            return power_node.kind == NodeKind::Binary &&
                   power_node.text == "^" && power_node.children.size() == 2 &&
                   power_node.children[0].kind == NodeKind::Symbol &&
                   power_node.children[0].text == variable &&
                   power_node.children[1].kind == NodeKind::Integer &&
                   power_node.children[1].text == "3";
        }

        std::vector<RCP<const Basic>> cube_root_branches(
            const RCP<const Basic> & value_expression,
            double numeric
        ) {
            const bool negative = numeric < 0;
            const auto magnitude =
                negative ? SymEngine::neg(value_expression) : value_expression;
            const auto exponent =
                SymEngine::div(SymEngine::one, SymEngine::integer(3));
            auto real_root = SymEngine::pow(magnitude, exponent);
            if (negative)
                real_root = SymEngine::neg(real_root);
            const auto omega = SymEngine::mul(
                SymEngine::div(
                    SymEngine::sqrt(SymEngine::integer(3)),
                    SymEngine::integer(2)
                ),
                SymEngine::rcp_static_cast<const Basic>(SymEngine::I)
            );
            const auto minus_half =
                SymEngine::div(SymEngine::integer(-1), SymEngine::integer(2));
            return {
                SymEngine::expand(real_root),
                SymEngine::expand(
                    SymEngine::mul(real_root, SymEngine::add(minus_half, omega))
                ),
                SymEngine::expand(
                    SymEngine::mul(real_root, SymEngine::sub(minus_half, omega))
                )
            };
        }
    } // namespace

    bool match_cube_equation(
        const Node & power_node,
        const Node & value_node,
        std::string_view variable,
        std::vector<RCP<const Basic>> & precomputed_root_values
    ) {
        if (!is_cube_power_of(power_node, variable))
            return false;
        auto value_expression = SymEngine::parse(to_backend_syntax(value_node));
        if (!SymEngine::free_symbols(*value_expression).empty())
            return false;
        if (!SymEngine::is_a<SymEngine::Integer>(*value_expression) &&
            !SymEngine::is_a<SymEngine::Rational>(*value_expression)) {
            return false;
        }
        double numeric = 0.0;
        try {
            numeric = SymEngine::eval_double(*value_expression);
        } catch (...) {
            return false;
        }
        precomputed_root_values = cube_root_branches(value_expression, numeric);
        return true;
    }

    const Node * finite_product_target(
        const Node & root,
        const Node * fold,
        const std::string & symbol
    ) {
        if (fold == nullptr)
            return nullptr;
        const Node * target = fold == &root.children[0]   ? &root.children[1]
                              : fold == &root.children[1] ? &root.children[0]
                                                          : nullptr;
        if (target == nullptr || !fold->text.starts_with("product:") ||
            fold->children.size() != 3 ||
            fold->children[0].kind != NodeKind::Integer ||
            fold->children[0].text != "1" ||
            fold->children[1].kind != NodeKind::Symbol ||
            fold->children[1].text != symbol ||
            fold->children[2].kind != NodeKind::Symbol ||
            fold->children[2].text !=
                fold->text.substr(fold->text.find(':') + 1)) {
            return nullptr;
        }
        return target;
    }

    namespace {
        SolverOutput positive_integer_product_result(
            const std::string & symbol,
            std::optional<uint32_t> value,
            uint32_t precision
        ) {
            SolverOutput output = make_root_set_output("symengine", precision);
            if (value) {
                output.root.children.push_back(
                    make_root_node(integer_node("value", *value), 1, "analytic")
                );
            }
            output.root.metadata.push_back(
                exact_scalar("domain", symbol + " \\in \\mathbb{Z}_{>0}")
            );
            return output;
        }

        SolverOutput solve_finite_product_loop(
            const EquationContext & context,
            const SymEngine::Integer & requested_integer,
            const std::string & symbol
        ) {
            RCP<const Basic> product = SymEngine::integer(1);
            for (uint32_t value = 1; value <= context.max_iterations; ++value) {
                if (is_deadline_exceeded(context.deadline)) {
                    return deadline_failure("equation solve deadline exceeded");
                }
                product = SymEngine::mul(product, SymEngine::integer(value));
                const auto & product_integer =
                    SymEngine::down_cast<const SymEngine::Integer &>(*product);
                if (SymEngine::eq(product_integer, requested_integer)) {
                    return positive_integer_product_result(
                        symbol,
                        value,
                        context.precision
                    );
                }
                if (product_integer.as_integer_class() >
                    requested_integer.as_integer_class()) {
                    return positive_integer_product_result(
                        symbol,
                        std::nullopt,
                        context.precision
                    );
                }
            }
            return failure(
                TEXSOLVE_STATUS_RESOURCE_LIMIT,
                TEXSOLVE_DIAGNOSTIC_ITERATION_LIMIT,
                "finite product equation iteration limit exceeded"
            );
        }
    } // namespace

    SolverOutput solve_finite_product_equation(
        const EquationContext & context,
        const Node & target,
        const std::string & symbol
    ) {
        const auto requested = SymEngine::parse(to_backend_syntax(target));
        if (!SymEngine::is_a<SymEngine::Integer>(*requested) ||
            !SymEngine::down_cast<const SymEngine::Integer &>(*requested)
                 .is_positive()) {
            return positive_integer_product_result(
                symbol,
                std::nullopt,
                context.precision
            );
        }
        return solve_finite_product_loop(
            context,
            SymEngine::down_cast<const SymEngine::Integer &>(*requested),
            symbol
        );
    }

    bool is_sine_equation(const Node & root, const std::string & symbol) {
        return (is_sine_of(root.children[0], symbol) &&
                is_zero(root.children[1])) ||
               (is_sine_of(root.children[1], symbol) &&
                is_zero(root.children[0]));
    }

    SolverOutput solve_sine_equation(
        const EquationContext & context,
        const std::string & symbol
    ) {
        const std::string parameter = symbol == "n" ? "k" : "n";
        SolverOutput output =
            make_root_set_output("symengine", context.precision);
        output.root.children.push_back(make_root_node(
            exact_scalar("value", parameter + " \\pi"),
            1,
            "analytic"
        ));
        output.root.metadata.push_back(
            exact_scalar("domain", parameter + " \\in \\mathbb{Z}")
        );
        return output;
    }

    namespace {
        RCP<const SymEngine::Set> empty_solution_set() {
            RCP<const SymEngine::Set> solutions;
            solutions = SymEngine::emptyset();
            return solutions;
        }
    } // namespace

    std::optional<RCP<const SymEngine::Set>> compute_symbolic_solutions(
        const EquationContext & context,
        const EquationState & state
    ) {
        if (!state.precomputed_root_values.empty()) {
            return empty_solution_set();
        }
        try {
            if (is_deadline_exceeded(context.deadline))
                return std::nullopt;
            RCP<const SymEngine::Set> solutions;
            if (context.bindings.contains(state.symbols.front())) {
                solutions = empty_solution_set();
            } else {
                solutions = SymEngine::solve(state.expression, state.variable);
            }
            if (is_deadline_exceeded(context.deadline))
                return std::nullopt;
            return solutions;
        } catch (...) {
            return empty_solution_set();
        }
    }

    namespace {
        std::optional<unsigned long> radical_root_degree(const Node & node) {
            if (node.kind != NodeKind::Call ||
                !node.text.starts_with(kSqrtCallPrefix) ||
                node.children.size() != 1) {
                return std::nullopt;
            }
            try {
                return std::stoul(node.text.substr(kSqrtCallPrefix.size()));
            } catch (...) {
                return std::nullopt;
            }
        }

        RCP<const Basic> transformed_radical_expression(
            const Node & root,
            const std::optional<unsigned long> & left_degree,
            const std::optional<unsigned long> & right_degree
        ) {
            if (left_degree && right_degree && left_degree == right_degree) {
                return SymEngine::sub(
                    SymEngine::parse(
                        to_backend_syntax(root.children[0].children[0])
                    ),
                    SymEngine::parse(
                        to_backend_syntax(root.children[1].children[0])
                    )
                );
            }
            if (left_degree) {
                return SymEngine::sub(
                    SymEngine::parse(
                        to_backend_syntax(root.children[0].children[0])
                    ),
                    SymEngine::pow(
                        SymEngine::parse(to_backend_syntax(root.children[1])),
                        SymEngine::integer(*left_degree)
                    )
                );
            }
            return SymEngine::sub(
                SymEngine::pow(
                    SymEngine::parse(to_backend_syntax(root.children[0])),
                    SymEngine::integer(*right_degree)
                ),
                SymEngine::parse(
                    to_backend_syntax(root.children[1].children[0])
                )
            );
        }

        void record_radical_solution_set(
            EquationState & state,
            const RCP<const SymEngine::Set> & radical_solutions
        ) {
            if (SymEngine::is_a<SymEngine::EmptySet>(*radical_solutions)) {
                state.radical_solution_set_is_finite = true;
                return;
            }
            if (!SymEngine::is_a<SymEngine::FiniteSet>(*radical_solutions)) {
                return;
            }
            state.radical_solution_set_is_finite = true;
            for (const auto & candidate : radical_solutions->get_args()) {
                const auto left = state.expression->subs({
                    {state.variable, candidate}
                });
                if (SymEngine::is_number_and_zero(*left)) {
                    state.values.push_back(candidate);
                }
            }
        }

        std::optional<SolverOutput> apply_radical_solutions(
            const EquationContext & context,
            EquationState & state,
            const std::optional<unsigned long> & left_degree,
            const std::optional<unsigned long> & right_degree
        ) {
            if (!state.values.empty() || (!left_degree && !right_degree)) {
                return std::nullopt;
            }
            try {
                const auto transformed = transformed_radical_expression(
                    context.root,
                    left_degree,
                    right_degree
                );
                if (is_deadline_exceeded(context.deadline)) {
                    return deadline_failure("equation solve deadline exceeded");
                }
                const auto radical_solutions =
                    SymEngine::solve(transformed, state.variable);
                if (is_deadline_exceeded(context.deadline)) {
                    return deadline_failure("equation solve deadline exceeded");
                }
                record_radical_solution_set(state, radical_solutions);
            } catch (...) {
            }
            return std::nullopt;
        }
    } // namespace

    std::optional<SolverOutput> search_radical_solutions(
        const EquationContext & context,
        EquationState & state
    ) {
        const auto left_degree = radical_root_degree(context.root.children[0]);
        const auto right_degree = radical_root_degree(context.root.children[1]);
        return apply_radical_solutions(
            context,
            state,
            left_degree,
            right_degree
        );
    }

    SolverOutput solve_image_set_solution(
        const EquationContext & context,
        const RCP<const SymEngine::Set> & solutions
    ) {
        SolverOutput output =
            make_root_set_output("symengine", context.precision);
        auto family = basic_scalar("value", *solutions, context.precision);
        family.exact = normalized_set_latex(*solutions);
        output.root.children.push_back(
            make_root_node(std::move(family), 1, "analytic")
        );
        output.root.metadata.push_back(
            exact_scalar("domain", R"(n \in \mathbb{Z})")
        );
        return output;
    }

} // namespace texsolve::solver
