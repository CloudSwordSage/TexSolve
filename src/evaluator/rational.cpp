#include "texsolve/evaluator/rational.hpp"
#include "texsolve/evaluator/common.hpp"
#include "texsolve/model/limits.hpp"
#include "texsolve/parser/api.hpp"
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace texsolve::evaluator {

    bool is_zero_basic(const RCP<const Basic> & value) {
        return SymEngine::is_number_and_zero(*value);
    }

    namespace {
        std::vector<RCP<const Basic>> trim_polynomial(
            std::vector<RCP<const Basic>> coefficients
        ) {
            while (!coefficients.empty() && is_zero_basic(coefficients.back()))
                coefficients.pop_back();
            return coefficients;
        }

        std::vector<RCP<const Basic>> polynomial_remainder(
            std::vector<RCP<const Basic>> dividend,
            const std::vector<RCP<const Basic>> & divisor
        ) {
            auto result = trim_polynomial(std::move(dividend));
            const auto divisor_trimmed = trim_polynomial(divisor);
            if (divisor_trimmed.empty())
                return result;
            while (result.size() >= divisor_trimmed.size()) {
                const auto factor =
                    SymEngine::div(result.back(), divisor_trimmed.back());
                const std::size_t shift =
                    result.size() - divisor_trimmed.size();
                for (std::size_t index = 0; index < divisor_trimmed.size();
                     ++index) {
                    result[index + shift] = SymEngine::sub(
                        result[index + shift],
                        SymEngine::mul(factor, divisor_trimmed[index])
                    );
                }
                result = trim_polynomial(std::move(result));
            }
            return result;
        }

        std::vector<RCP<const Basic>> polynomial_gcd(
            std::vector<RCP<const Basic>> left,
            std::vector<RCP<const Basic>> right
        ) {
            left = trim_polynomial(std::move(left));
            right = trim_polynomial(std::move(right));
            while (!right.empty()) {
                auto remainder = polynomial_remainder(left, right);
                left = std::move(right);
                right = std::move(remainder);
            }
            if (!left.empty() && !is_zero_basic(left.back())) {
                const auto leading = left.back();
                for (auto & coefficient : left)
                    coefficient = SymEngine::div(coefficient, leading);
            }
            return left;
        }

        std::vector<RCP<const Basic>> polynomial_quotient(
            const std::vector<RCP<const Basic>> & dividend,
            const std::vector<RCP<const Basic>> & divisor
        ) {
            auto remaining = trim_polynomial(dividend);
            const auto divisor_trimmed = trim_polynomial(divisor);
            if (divisor_trimmed.empty() ||
                remaining.size() < divisor_trimmed.size())
                return {};
            std::vector<RCP<const Basic>> quotient(
                remaining.size() - divisor_trimmed.size() + 1,
                SymEngine::zero
            );
            while (remaining.size() >= divisor_trimmed.size()) {
                const auto factor =
                    SymEngine::div(remaining.back(), divisor_trimmed.back());
                const std::size_t shift =
                    remaining.size() - divisor_trimmed.size();
                quotient[shift] = SymEngine::add(quotient[shift], factor);
                for (std::size_t index = 0; index < divisor_trimmed.size();
                     ++index) {
                    remaining[index + shift] = SymEngine::sub(
                        remaining[index + shift],
                        SymEngine::mul(factor, divisor_trimmed[index])
                    );
                }
                remaining = trim_polynomial(std::move(remaining));
            }
            return remaining.empty() ? quotient
                                     : std::vector<RCP<const Basic>>{};
        }

        std::vector<RCP<const Basic>> polynomial_coefficients(
            const RCP<const Basic> & expression,
            const RCP<const Basic> & generator
        ) {
            const auto poly = SymEngine::from_basic<SymEngine::UExprPoly>(
                expression,
                generator,
                true
            );
            std::vector<RCP<const Basic>> coefficients(
                static_cast<std::size_t>(poly->get_degree()) + 1,
                SymEngine::zero
            );
            for (auto it = poly->begin(); it != poly->end(); ++it) {
                const auto degree = static_cast<std::size_t>(it->first);
                if (degree < coefficients.size())
                    coefficients[degree] = it->second.get_basic();
            }
            return trim_polynomial(std::move(coefficients));
        }

        RCP<const Basic> polynomial_expression(
            const std::vector<RCP<const Basic>> & coefficients,
            const RCP<const Basic> & generator
        ) {
            RCP<const Basic> result = SymEngine::zero;
            for (std::size_t degree = 0; degree < coefficients.size();
                 ++degree) {
                if (is_zero_basic(coefficients[degree]))
                    continue;
                result = SymEngine::add(
                    result,
                    SymEngine::mul(
                        coefficients[degree],
                        SymEngine::pow(
                            generator,
                            SymEngine::integer(static_cast<long>(degree))
                        )
                    )
                );
            }
            return result;
        }

        std::optional<RCP<const Basic>> cancel_polynomial_ratio(
            const RCP<const Basic> & numerator,
            const RCP<const Basic> & denominator,
            const RCP<const Basic> & generator
        ) {
            auto numerator_coefficients =
                polynomial_coefficients(numerator, generator);
            auto denominator_coefficients =
                polynomial_coefficients(denominator, generator);
            if (denominator_coefficients.empty())
                return std::nullopt;
            const auto divisor = polynomial_gcd(
                numerator_coefficients,
                denominator_coefficients
            );
            if (divisor.size() <= 1)
                return std::nullopt;
            const auto reduced_numerator =
                polynomial_quotient(numerator_coefficients, divisor);
            const auto reduced_denominator =
                polynomial_quotient(denominator_coefficients, divisor);
            if (reduced_numerator.empty() || reduced_denominator.empty())
                return std::nullopt;
            return std::optional<RCP<const Basic>>(SymEngine::div(
                polynomial_expression(reduced_numerator, generator),
                polynomial_expression(reduced_denominator, generator)
            ));
        }
    } // namespace

    RCP<const Basic> cancel_rational_expression(
        const RCP<const Basic> & expression
    ) {
        RCP<const Basic> numerator;
        RCP<const Basic> denominator;
        SymEngine::as_numer_denom(
            expression,
            SymEngine::outArg(numerator),
            SymEngine::outArg(denominator)
        );
        if (SymEngine::eq(*denominator, *SymEngine::one))
            return expression;
        const auto symbols = SymEngine::free_symbols(*expression);
        if (symbols.size() != 1)
            return expression;
        const auto generator = *symbols.begin();
        try {
            if (auto reduced =
                    cancel_polynomial_ratio(numerator, denominator, generator))
                return *reduced;
        } catch (const std::exception &) {
            return expression;
        }
        return expression;
    }

    namespace {
        void collect_sine_square_substitutions(
            const RCP<const Basic> & expression,
            SymEngine::map_basic_basic & replacements
        ) {
            if (SymEngine::is_a<SymEngine::Pow>(*expression)) {
                const auto & power =
                    SymEngine::down_cast<const SymEngine::Pow &>(*expression);
                if (SymEngine::is_a<SymEngine::Sin>(*power.get_base()) &&
                    SymEngine::eq(*power.get_exp(), *SymEngine::integer(2))) {
                    const auto & sine =
                        SymEngine::down_cast<const SymEngine::Sin &>(
                            *power.get_base()
                        );
                    const auto cosine_square = SymEngine::pow(
                        SymEngine::cos(sine.get_arg()),
                        SymEngine::integer(2)
                    );
                    replacements[expression] =
                        SymEngine::sub(SymEngine::one, cosine_square);
                    return;
                }
            }
            for (const auto & argument : expression->get_args()) {
                collect_sine_square_substitutions(argument, replacements);
            }
        }
    } // namespace

    RCP<const Basic> reduce_sine_square_identity(
        const RCP<const Basic> & expression
    ) {
        SymEngine::map_basic_basic replacements;
        collect_sine_square_substitutions(expression, replacements);
        if (replacements.empty())
            return expression;
        return SymEngine::expand(expression->subs(replacements));
    }

    ParseOutput parse_with_default_limits(std::string_view input) {
        return parse(input, kDefaultMaxNestingDepth, kDefaultMaxAstNodes);
    }

    std::optional<std::string> normalize_latex_expression(
        const std::string & latex
    ) {
        const auto parsed = parse_with_default_limits(latex);
        if (!parsed.ok)
            return std::nullopt;
        try {
            const auto expression =
                SymEngine::parse(to_backend_syntax(parsed.root));
            return strip_latex_spaces(symengine_latex(*expression));
        } catch (...) {
            return std::nullopt;
        }
    }

} // namespace texsolve::evaluator
