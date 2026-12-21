#include "texsolve/solver/inequality.hpp"
#include "texsolve/solver/common.hpp"
#include "texsolve/solver/polynomial.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace texsolve::solver {

    constexpr double kInequalityImaginaryTolerance = 1e-10;
    constexpr double kInequalityDuplicateTolerance = 1e-9;
    constexpr double kInequalityInclusionTolerance = 1e-8;
    constexpr double kIntervalSampleOffset = 1.0;

    namespace {
        using ApproximateRoot = std::pair<RCP<const Basic>, double>;

        struct InequalityInterval {
                bool has_lower = false;
                bool lower_closed = false;
                std::string lower;
                bool has_upper = false;
                bool upper_closed = false;
                std::string upper;
        };
    } // namespace

    bool is_inequality_relation(std::string_view relation) {
        return relation == "<" || relation == ">" || relation == "\\le" ||
               relation == "\\ge";
    }

    namespace {
        bool inequality_holds(std::string_view relation, double value) {
            if (relation == "\\le")
                return value <= 0.0;
            if (relation == "<")
                return value < 0.0;
            if (relation == "\\ge")
                return value >= 0.0;
            return value > 0.0;
        }

        double evaluate_inequality_expression(
            const RCP<const Basic> & expression,
            const RCP<const SymEngine::Symbol> & unknown,
            double value
        ) {
            return SymEngine::eval_double(*expression->subs({
                {unknown, SymEngine::real_double(value)}
            }));
        }

        std::optional<std::vector<ApproximateRoot>> solve_inequality_roots(
            const RCP<const Basic> & expression,
            const RCP<const SymEngine::Symbol> & unknown
        ) {
            std::vector<ApproximateRoot> roots;
            const auto solutions = SymEngine::solve(expression, unknown);
            if (SymEngine::is_a<SymEngine::FiniteSet>(*solutions)) {
                for (const auto & candidate : solutions->get_args()) {
                    const auto approximate =
                        SymEngine::eval_complex_double(*candidate);
                    if (std::abs(approximate.imag()) >
                        kInequalityImaginaryTolerance)
                        continue;
                    roots.emplace_back(candidate, approximate.real());
                }
            } else if (!SymEngine::is_a<SymEngine::EmptySet>(*solutions)) {
                return std::nullopt;
            }
            return roots;
        }

        void sort_unique_inequality_roots(
            std::vector<ApproximateRoot> & roots
        ) {
            std::sort(
                roots.begin(),
                roots.end(),
                [](const auto & left, const auto & right) {
                    return left.second < right.second;
                }
            );
            std::vector<ApproximateRoot> unique_roots;
            for (const auto & entry : roots) {
                if (unique_roots.empty() ||
                    std::abs(unique_roots.back().second - entry.second) >
                        kInequalityDuplicateTolerance) {
                    unique_roots.push_back(entry);
                }
            }
            roots = std::move(unique_roots);
        }

        double inequality_segment_sample(
            const std::vector<ApproximateRoot> & roots,
            std::size_t index
        ) {
            const std::size_t count = roots.size();
            if (count == 0)
                return 0.0;
            if (index == 0)
                return roots.front().second - kIntervalSampleOffset;
            if (index == count)
                return roots.back().second + kIntervalSampleOffset;
            return (roots[index - 1].second + roots[index].second) / 2.0;
        }

        std::vector<bool> evaluate_inequality_segments(
            const RCP<const Basic> & expression,
            const RCP<const SymEngine::Symbol> & unknown,
            const std::vector<ApproximateRoot> & roots,
            std::string_view relation
        ) {
            std::vector<bool> segments(roots.size() + 1, false);
            for (std::size_t index = 0; index < segments.size(); ++index) {
                const double sample = inequality_segment_sample(roots, index);
                segments[index] = inequality_holds(
                    relation,
                    evaluate_inequality_expression(expression, unknown, sample)
                );
            }
            return segments;
        }

        std::vector<bool> evaluate_included_roots(
            const RCP<const Basic> & expression,
            const RCP<const SymEngine::Symbol> & unknown,
            const std::vector<ApproximateRoot> & roots,
            bool inclusive
        ) {
            std::vector<bool> included(roots.size(), false);
            if (!inclusive)
                return included;
            for (std::size_t index = 0; index < roots.size(); ++index) {
                double value = 0.0;
                try {
                    value = evaluate_inequality_expression(
                        expression,
                        unknown,
                        roots[index].second
                    );
                } catch (...) {
                    value = kFallbackEvaluationValue;
                }
                included[index] =
                    std::abs(value) <= kInequalityInclusionTolerance;
            }
            return included;
        }

        std::string inequality_root_text(const ApproximateRoot & root) {
            return strip_latex_spaces(symengine_latex(*root.first));
        }

        void append_inequality_interval(
            std::vector<InequalityInterval> & intervals,
            InequalityInterval interval,
            std::size_t index,
            const std::vector<bool> & included
        ) {
            if (!intervals.empty() && index > 0 && included[index - 1] &&
                intervals.back().has_upper && !interval.has_lower) {
                intervals.back() = std::move(interval);
            } else if (
                !intervals.empty() && index > 0 && included[index - 1] &&
                intervals.back().has_upper && interval.has_lower &&
                intervals.back().upper == interval.lower
            ) {
                intervals.back().has_upper = interval.has_upper;
                intervals.back().upper = interval.upper;
                intervals.back().upper_closed = interval.upper_closed;
            } else {
                intervals.push_back(std::move(interval));
            }
        }

        void append_inequality_point_intervals(
            std::vector<InequalityInterval> & intervals,
            const std::vector<ApproximateRoot> & roots,
            const std::vector<bool> & segments,
            const std::vector<bool> & included
        ) {
            for (std::size_t index = 0; index < roots.size(); ++index) {
                if (!included[index] || segments[index] || segments[index + 1])
                    continue;
                InequalityInterval point;
                point.has_lower = true;
                point.lower_closed = true;
                point.lower = inequality_root_text(roots[index]);
                point.has_upper = true;
                point.upper_closed = true;
                point.upper = point.lower;
                intervals.push_back(std::move(point));
            }
        }

        std::vector<InequalityInterval> build_inequality_intervals(
            const std::vector<ApproximateRoot> & roots,
            const std::vector<bool> & segments,
            const std::vector<bool> & included
        ) {
            const std::size_t count = roots.size();
            std::vector<InequalityInterval> intervals;
            for (std::size_t index = 0; index <= count; ++index) {
                if (!segments[index])
                    continue;
                InequalityInterval interval;
                if (index > 0) {
                    interval.has_lower = true;
                    interval.lower = inequality_root_text(roots[index - 1]);
                    interval.lower_closed = included[index - 1];
                }
                if (index < count) {
                    interval.has_upper = true;
                    interval.upper = inequality_root_text(roots[index]);
                    interval.upper_closed = included[index];
                }
                append_inequality_interval(
                    intervals,
                    std::move(interval),
                    index,
                    included
                );
            }
            append_inequality_point_intervals(
                intervals,
                roots,
                segments,
                included
            );
            return intervals;
        }

        std::string format_inequality_interval(
            const std::string & variable,
            const InequalityInterval & interval
        ) {
            if (!interval.has_lower && !interval.has_upper) {
                return variable + " \\in \\mathbb{R}";
            }
            if (interval.has_lower && interval.has_upper &&
                interval.lower == interval.upper && interval.lower_closed &&
                interval.upper_closed) {
                return variable + " = " + interval.lower;
            }
            if (!interval.has_lower) {
                return variable + (interval.upper_closed ? " \\le " : " < ") +
                       interval.upper;
            }
            if (!interval.has_upper) {
                return interval.lower +
                       (interval.lower_closed ? " \\le " : " < ") + variable;
            }
            return interval.lower + (interval.lower_closed ? " \\le " : " < ") +
                   variable + (interval.upper_closed ? " \\le " : " < ") +
                   interval.upper;
        }

        SolverOutput build_inequality_solution(
            const std::vector<InequalityInterval> & intervals,
            const std::string & variable,
            uint32_t precision
        ) {
            std::vector<std::string> components;
            for (const auto & interval : intervals) {
                components.push_back(
                    format_inequality_interval(variable, interval)
                );
            }
            if (components.empty())
                return symbolic_solution("\\emptyset", precision);
            std::string exact;
            for (const auto & component : components) {
                if (!exact.empty())
                    exact += " \\cup ";
                exact += component;
            }
            return symbolic_solution(std::move(exact), precision);
        }

        SolverOutput solve_inequality_expression(
            const Node & root,
            const std::string & symbol,
            uint32_t precision
        ) {
            const auto unknown = SymEngine::symbol(symbol);
            auto expression =
                parse_expression_difference(root.children[0], root.children[1]);
            const bool inclusive = root.text == "\\le" || root.text == "\\ge";
            auto roots = solve_inequality_roots(expression, unknown);
            if (!roots) {
                return failure(
                    TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION,
                    TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                    "inequality solution is not a finite real set"
                );
            }
            sort_unique_inequality_roots(*roots);
            const auto segments = evaluate_inequality_segments(
                expression,
                unknown,
                *roots,
                root.text
            );
            const auto included =
                evaluate_included_roots(expression, unknown, *roots, inclusive);
            if (roots->empty()) {
                const std::string exact = segments.front()
                                              ? symbol + " \\in \\mathbb{R}"
                                              : std::string{"\\emptyset"};
                return symbolic_solution(exact, precision);
            }
            const auto intervals =
                build_inequality_intervals(*roots, segments, included);
            return build_inequality_solution(intervals, symbol, precision);
        }
    } // namespace

    SolverOutput solve_inequality(
        const Node & root,
        uint32_t precision,
        std::chrono::steady_clock::time_point deadline
    ) {
        if (is_deadline_exceeded(deadline)) {
            return deadline_failure("inequality solve deadline exceeded");
        }
        if (root.children.size() != 2) {
            return failure(
                TEXSOLVE_STATUS_SEMANTIC_ERROR,
                TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                "inequality is incomplete"
            );
        }
        std::vector<std::string> symbols;
        collect_symbols(root, symbols);
        if (symbols.size() != 1) {
            return failure(
                TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                "inequality requires exactly one unknown"
            );
        }
        if (is_deadline_exceeded(deadline)) {
            return deadline_failure("inequality solve deadline exceeded");
        }
        auto outcome = handle_analytic_errors([&] {
            return solve_inequality_expression(
                root,
                symbols.front(),
                precision
            );
        });
        if (is_deadline_exceeded(deadline)) {
            return deadline_failure("inequality solve deadline exceeded");
        }
        return outcome;
    }

} // namespace texsolve::solver
