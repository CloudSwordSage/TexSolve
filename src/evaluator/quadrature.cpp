#include "texsolve/evaluator/quadrature.hpp"
#include "texsolve/evaluator/common.hpp"
#include <boost/math/quadrature/gauss_kronrod.hpp>
#include <gsl/gsl_errno.h>
#include <gsl/gsl_integration.h>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>

namespace texsolve::evaluator {

    namespace {
        constexpr double kMinimumQuadratureTolerance = 1e-12;
        constexpr uint32_t kMaxQuadraturePrecisionDigits = 12;
        constexpr unsigned kGaussKronrodNodes = 61;
        constexpr unsigned kBoostQuadratureMaxDepth = 15;
        constexpr std::size_t kGslWorkspaceSize = 1000;
        constexpr std::size_t kGslSubintervalLimit = 1000;

        struct NumericIntegrand {
                RCP<const Basic> expression;
                RCP<const SymEngine::Symbol> variable;
                std::chrono::steady_clock::time_point deadline{};
                bool failed = false;
                bool deadline_hit = false;
        };

        double numeric_integrand(double value, void * raw) noexcept {
            auto & data = *static_cast<NumericIntegrand *>(raw);
            try {
                if (std::chrono::steady_clock::now() >= data.deadline) {
                    data.deadline_hit = true;
                    data.failed = true;
                    return std::numeric_limits<double>::quiet_NaN();
                }
                return SymEngine::eval_double(*data.expression->subs({
                    {data.variable, SymEngine::real_double(value)}
                }));
            } catch (...) {
                data.failed = true;
                return std::numeric_limits<double>::quiet_NaN();
            }
        }

        struct QuadratureResult {
                double value = 0.0;
                double error = 0.0;
                std::string backend_name;
                std::optional<Evaluation> error_result;
        };

        struct QuadratureSettings {
                double lower = 0.0;
                double upper = 0.0;
                double tolerance = 0.0;
        };

        Evaluation gsl_failure(
            int32_t status,
            int32_t code,
            std::string message
        ) {
            return failure(status, code, std::move(message), "gsl");
        }

        std::unique_ptr<
            gsl_integration_workspace,
            decltype(&gsl_integration_workspace_free)>
        allocate_gsl_workspace() {
            return std::unique_ptr<
                gsl_integration_workspace,
                decltype(&gsl_integration_workspace_free)>(
                gsl_integration_workspace_alloc(kGslWorkspaceSize),
                gsl_integration_workspace_free
            );
        }

        bool has_gsl_failure(
            const NumericIntegrand & data,
            int status,
            QuadratureResult & result
        ) {
            if (data.failed) {
                result.error_result = gsl_failure(
                    TEXSOLVE_STATUS_NOT_CONVERGED,
                    TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE,
                    "numeric integrand evaluation failed"
                );
                return true;
            }
            if (status != GSL_SUCCESS) {
                result.error_result = gsl_failure(
                    TEXSOLVE_STATUS_NOT_CONVERGED,
                    TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE,
                    gsl_strerror(status)
                );
                return true;
            }
            return false;
        }

        QuadratureResult integrate_boost_quadrature(
            NumericIntegrand & data,
            const QuadratureSettings & settings
        ) {
            QuadratureResult result;
            result.value = boost::math::quadrature::
                gauss_kronrod<double, kGaussKronrodNodes>::integrate(
                    [&](double x) { return numeric_integrand(x, &data); },
                    settings.lower,
                    settings.upper,
                    kBoostQuadratureMaxDepth,
                    settings.tolerance,
                    &result.error
                );
            result.backend_name = "boost_math";
            return result;
        }

        QuadratureResult integrate_gsl_quadrature(
            NumericIntegrand & data,
            const QuadratureSettings & settings
        ) {
            QuadratureResult result;
            const auto workspace = allocate_gsl_workspace();
            if (!workspace) {
                result.error_result = gsl_failure(
                    TEXSOLVE_STATUS_INTERNAL_ERROR,
                    TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
                    "GSL workspace allocation failed"
                );
                return result;
            }
            gsl_function function{numeric_integrand, &data};
            int status = GSL_SUCCESS;
            // ponytail: GSL only exposes a process-wide error handler. Keep
            // the override scoped and restore the previous handler so library
            // callers do not observe a permanently changed GSL state.
            static std::mutex gsl_handler_mutex;
            {
                const std::lock_guard<std::mutex> lock(gsl_handler_mutex);
                gsl_error_handler_t * previous = gsl_set_error_handler_off();
                status = gsl_integration_qag(
                    &function,
                    settings.lower,
                    settings.upper,
                    settings.tolerance,
                    settings.tolerance,
                    kGslSubintervalLimit,
                    GSL_INTEG_GAUSS61,
                    workspace.get(),
                    &result.value,
                    &result.error
                );
                gsl_set_error_handler(previous);
            }
            if (has_gsl_failure(data, status, result))
                return result;
            result.backend_name = "gsl";
            return result;
        }

        Evaluation build_numeric_integral_result(
            const QuadratureResult & quadrature,
            uint32_t precision
        ) {
            Evaluation result;
            result.kind = TEXSOLVE_RESULT_REAL;
            result.name = "value";
            result.precision_digits =
                std::min<uint32_t>(precision, kMaxQuadraturePrecisionDigits);
            result.converged = true;
            result.termination_reason = "converged";
            const auto digits = std::min<uint32_t>(
                precision,
                std::numeric_limits<double>::max_digits10
            );
            std::ostringstream rendered;
            rendered << std::setprecision(digits) << quadrature.value;
            result.approximation = rendered.str();
            result.backend = quadrature.backend_name;
            std::ostringstream error_text;
            error_text << std::setprecision(digits) << quadrature.error;
            result.error_estimate = error_text.str();
            return result;
        }

        NumericIntegrand make_numeric_integrand(
            const Node & root,
            const std::map<std::string, Node> & bindings,
            std::chrono::steady_clock::time_point deadline
        ) {
            const auto separator = root.text.find(':');
            return NumericIntegrand{
                symengine_expression(root.children[2], bindings),
                SymEngine::symbol(symbol_name(root.text.substr(separator + 1))),
                deadline,
                false,
                false
            };
        }

        double numeric_integral_tolerance(uint32_t precision) {
            // Double-precision quadrature cannot resolve more than max_digits10
            // digits; clamp the tolerance before it falls below the
            // representable precision. A 1e-12 floor is the practical limit for
            // the fixed GSL/Boost workspaces.
            return std::max(
                kMinimumQuadratureTolerance,
                std::pow(
                    10.0,
                    -static_cast<double>(std::min<uint32_t>(
                        precision,
                        kMaxQuadraturePrecisionDigits
                    ))
                )
            );
        }

        QuadratureSettings numeric_integral_settings(
            const Node & root,
            const std::map<std::string, Node> & bindings,
            uint32_t precision
        ) {
            return QuadratureSettings{
                SymEngine::eval_double(
                    *symengine_expression(root.children[0], bindings)
                ),
                SymEngine::eval_double(
                    *symengine_expression(root.children[1], bindings)
                ),
                numeric_integral_tolerance(precision)
            };
        }

        QuadratureResult run_quadrature(
            NumericIntegrand & data,
            int32_t backend,
            const QuadratureSettings & settings
        ) {
            if (backend == TEXSOLVE_INTEGRATION_BOOST_MATH) {
                return integrate_boost_quadrature(data, settings);
            }
            return integrate_gsl_quadrature(data, settings);
        }
    } // namespace

    Evaluation numeric_integral(
        const Node & root,
        const std::map<std::string, Node> & bindings,
        int32_t backend,
        uint32_t precision,
        std::chrono::steady_clock::time_point deadline
    ) {
        if (root.children.size() != 3 || root.text.starts_with("iint")) {
            return failure(
                TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                "numeric integration requires one finite interval"
            );
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            return failure(
                TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                TEXSOLVE_DIAGNOSTIC_DEADLINE,
                "numeric integration deadline exceeded",
                backend == TEXSOLVE_INTEGRATION_BOOST_MATH ? "boost_math"
                                                           : "gsl"
            );
        }
        NumericIntegrand data =
            make_numeric_integrand(root, bindings, deadline);
        const QuadratureSettings settings =
            numeric_integral_settings(root, bindings, precision);
        const QuadratureResult quadrature =
            run_quadrature(data, backend, settings);
        if (quadrature.error_result)
            return *quadrature.error_result;
        if (data.deadline_hit) {
            return failure(
                TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                TEXSOLVE_DIAGNOSTIC_DEADLINE,
                "numeric integration deadline exceeded",
                quadrature.backend_name
            );
        }
        if (data.failed || !std::isfinite(quadrature.value)) {
            return failure(
                TEXSOLVE_STATUS_NOT_CONVERGED,
                TEXSOLVE_DIAGNOSTIC_NUMERICAL_FAILURE,
                "numeric integrand evaluation failed",
                quadrature.backend_name
            );
        }
        const double acceptance =
            settings.tolerance * (1.0 + std::abs(quadrature.value));
        if (!std::isfinite(quadrature.error) || quadrature.error > acceptance) {
            return failure(
                TEXSOLVE_STATUS_NOT_CONVERGED,
                TEXSOLVE_DIAGNOSTIC_NOT_CONVERGED,
                "numeric integration did not converge within tolerance",
                quadrature.backend_name
            );
        }
        return build_numeric_integral_result(quadrature, precision);
    }

} // namespace texsolve::evaluator
