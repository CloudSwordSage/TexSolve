#include "texsolve/evaluator/common.hpp"
#include <mpfr.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace texsolve::evaluator {

    constexpr std::string_view kPartialPrefix = "\\partial";
    constexpr double kLog2OfTen = 3.3219280948873626;
    constexpr int kMpfrGuardBits = 8;
    constexpr std::size_t kMpfrBufferExtraDigits = 32;
    constexpr double kUnitCircleBound = 1.0;

    namespace {
        std::string normalize_derivative_variable(std::string text) {
            if (text.starts_with(kPartialPrefix))
                text.erase(0, kPartialPrefix.size());
            else if (!text.empty() && text.front() == 'd')
                text.erase(0, 1);
            text.erase(
                std::remove_if(
                    text.begin(),
                    text.end(),
                    [](char ch) {
                        return ch == ' ' || ch == '^' ||
                               std::isdigit(static_cast<unsigned char>(ch));
                    }
                ),
                text.end()
            );
            return symbol_name(text);
        }
    } // namespace

    std::vector<std::string> variables_from_derivative(std::string_view text) {
        std::vector<std::string> variables;
        for (std::size_t begin = 0; begin <= text.size();) {
            const auto end = text.find(',', begin);
            variables.push_back(normalize_derivative_variable(
                std::string(text.substr(
                    begin,
                    end == std::string_view::npos ? text.size() - begin
                                                  : end - begin
                ))
            ));
            if (end == std::string_view::npos)
                break;
            begin = end + 1;
        }
        return variables;
    }

    namespace {
        std::string mpfr_approximation(
            const Basic & expression,
            uint32_t digits
        ) {
            const auto bits =
                static_cast<mpfr_prec_t>(
                    std::ceil(static_cast<double>(digits) * kLog2OfTen)
                ) +
                kMpfrGuardBits;
            mpfr_t value;
            mpfr_init2(value, bits);
            try {
                SymEngine::eval_mpfr(value, expression, MPFR_RNDN);
                std::string buffer(
                    static_cast<std::size_t>(digits) + kMpfrBufferExtraDigits,
                    '\0'
                );
                const int written = mpfr_snprintf(
                    buffer.data(),
                    buffer.size(),
                    "%.*Rg",
                    static_cast<int>(digits),
                    value
                );
                mpfr_clear(value);
                if (written < 0)
                    return {};
                buffer.resize(static_cast<std::size_t>(written));
                return buffer;
            } catch (const std::exception &) {
                mpfr_clear(value);
                return {};
            }
        }
    } // namespace

    void assign_symengine_scalar(
        Evaluation & result,
        const Basic & expression,
        uint32_t precision
    ) {
        result.exact = symengine_latex(expression);
        result.kind = classify_symengine_scalar(expression);
        result.approximation = mpfr_approximation(expression, precision);
        if (result.approximation == "nan" || result.approximation == "NaN") {
            result.approximation.clear();
        }
        if (result.kind != TEXSOLVE_RESULT_COMPLEX)
            return;
        const auto & complex =
            SymEngine::down_cast<const SymEngine::ComplexBase &>(expression);
        const auto real = complex.real_part();
        const auto imag = complex.imaginary_part();
        result.real_kind = classify_symengine_scalar(*real);
        result.imag_kind = classify_symengine_scalar(*imag);
        result.real = symengine_latex(*real);
        result.imag = symengine_latex(*imag);
    }

    namespace {
        RCP<const Basic> complex_inverse_trig_log(
            const RCP<const Basic> & argument,
            double numeric
        ) {
            const RCP<const Basic> magnitude =
                numeric < 0 ? SymEngine::neg(argument) : argument;
            const RCP<const Basic> logarithm = SymEngine::log(
                SymEngine::add(
                    magnitude,
                    SymEngine::sqrt(
                        SymEngine::sub(
                            SymEngine::mul(magnitude, magnitude),
                            SymEngine::one
                        )
                    )
                )
            );
            return SymEngine::mul(
                SymEngine::rcp_static_cast<const Basic>(SymEngine::I),
                logarithm
            );
        }

        RCP<const Basic> arcsine_inverse_identity(
            const RCP<const Basic> & imaginary_log,
            double numeric
        ) {
            const auto half_pi =
                SymEngine::div(SymEngine::pi, SymEngine::integer(2));
            return numeric > 0
                       ? SymEngine::sub(half_pi, imaginary_log)
                       : SymEngine::add(SymEngine::neg(half_pi), imaginary_log);
        }
    } // namespace

    RCP<const Basic> complex_inverse_trig_identity(
        const RCP<const Basic> & expression
    ) {
        try {
            RCP<const Basic> argument;
            bool is_arcsine = false;
            if (SymEngine::is_a<SymEngine::ASin>(*expression)) {
                argument =
                    SymEngine::down_cast<const SymEngine::ASin &>(*expression)
                        .get_arg();
                is_arcsine = true;
            } else if (SymEngine::is_a<SymEngine::ACos>(*expression)) {
                argument =
                    SymEngine::down_cast<const SymEngine::ACos &>(*expression)
                        .get_arg();
            } else {
                return expression;
            }
            if (!SymEngine::is_a<SymEngine::Integer>(*argument) &&
                !SymEngine::is_a<SymEngine::Rational>(*argument)) {
                return expression;
            }
            const double numeric = SymEngine::eval_double(*argument);
            if (std::abs(numeric) <= kUnitCircleBound)
                return expression;
            const RCP<const Basic> imaginary_log =
                complex_inverse_trig_log(argument, numeric);
            if (is_arcsine)
                return arcsine_inverse_identity(imaginary_log, numeric);
            if (numeric > 0)
                return imaginary_log;
            return SymEngine::sub(SymEngine::pi, imaginary_log);
        } catch (const std::exception &) {
            return expression;
        }
    }

    RCP<const Basic> symengine_expression(
        const Node & node,
        const std::map<std::string, Node> & bindings
    ) {
        auto expression = SymEngine::parse(to_backend_syntax(node, &bindings));
        SymEngine::map_basic_basic substitutions;
        for (const auto & [name, value] : bindings) {
            substitutions[SymEngine::symbol(symbol_name(name))] =
                SymEngine::parse(to_backend_syntax(value));
        }
        return substitutions.empty() ? expression
                                     : expression->subs(substitutions);
    }

    Evaluation failure(
        int32_t status,
        int32_t code,
        std::string message,
        std::string backend
    ) {
        Evaluation result;
        result.status = status;
        result.diagnostic_code = code;
        result.message = std::move(message);
        result.backend = std::move(backend);
        return result;
    }

} // namespace texsolve::evaluator
