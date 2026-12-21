#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "texsolve/mcp/json/codec.hpp"
#include "texsolve/mcp/tools/support.hpp"
#include "texsolve/mcp/tools/api.hpp"

namespace texsolve::mcp::tools {

    struct BindingStorage {
            std::string name;
            std::string value;
            std::string lower;
            std::string upper;
    };

    struct RequestStorage {
            std::int32_t operation = TEXSOLVE_OPERATION_AUTO;
            std::string latex;
            std::uint32_t precision = 0;
            std::uint32_t max_iterations = 0;
            std::uint32_t deadline_ms = 0;
            std::int32_t symbolic_backend = TEXSOLVE_SYMBOLIC_AUTO;
            std::int32_t linear_algebra_backend = TEXSOLVE_LINEAR_ALGEBRA_AUTO;
            std::int32_t integration_backend = TEXSOLVE_INTEGRATION_AUTO;
            std::int32_t optimization_backend = TEXSOLVE_OPTIMIZATION_AUTO;
            std::int32_t optimization_kind = TEXSOLVE_OPTIMIZATION_KIND_AUTO;
            std::vector<BindingStorage> bindings;
            std::vector<std::string> residuals;
    };

    struct EnumChoice {
            std::string_view name;
            std::int32_t value;
    };

    inline constexpr std::array<EnumChoice, 3> kSymbolicBackendChoices{
        {
         {"auto", TEXSOLVE_SYMBOLIC_AUTO},
         {"symengine", TEXSOLVE_SYMBOLIC_SYMENGINE},
         {"ginac", TEXSOLVE_SYMBOLIC_GINAC},
         }
    };

    inline constexpr std::array<EnumChoice, 3> kLinearAlgebraBackendChoices{
        {
         {"auto", TEXSOLVE_LINEAR_ALGEBRA_AUTO},
         {"eigen", TEXSOLVE_LINEAR_ALGEBRA_EIGEN},
         {"armadillo", TEXSOLVE_LINEAR_ALGEBRA_ARMADILLO},
         }
    };

    inline constexpr std::array<EnumChoice, 3> kIntegrationBackendChoices{
        {
         {"auto", TEXSOLVE_INTEGRATION_AUTO},
         {"gsl", TEXSOLVE_INTEGRATION_GSL},
         {"boost", TEXSOLVE_INTEGRATION_BOOST_MATH},
         }
    };

    inline constexpr std::array<EnumChoice, 3> kOptimizationBackendChoices{
        {
         {"auto", TEXSOLVE_OPTIMIZATION_AUTO},
         {"ceres", TEXSOLVE_OPTIMIZATION_CERES},
         {"nlopt", TEXSOLVE_OPTIMIZATION_NLOPT},
         }
    };

    inline constexpr std::array<EnumChoice, 3> kOptimizationKindChoices{
        {
         {"auto", TEXSOLVE_OPTIMIZATION_KIND_AUTO},
         {"general", TEXSOLVE_OPTIMIZATION_KIND_GENERAL},
         {"least_squares", TEXSOLVE_OPTIMIZATION_KIND_LEAST_SQUARES},
         }
    };

    inline constexpr std::int32_t kActionCreate = 0;
    inline constexpr std::int32_t kActionReset = 1;
    inline constexpr std::int32_t kActionDestroy = 2;
    inline constexpr std::int32_t kActionList = 3;
    inline constexpr std::int32_t kActionDescribe = 4;
    inline constexpr std::int32_t kActionUnset = -1;

    inline constexpr std::array<EnumChoice, 5> kContextActionChoices{
        {
         {"create", kActionCreate},
         {"reset", kActionReset},
         {"destroy", kActionDestroy},
         {"list", kActionList},
         {"describe", kActionDescribe},
         }
    };

    struct NumericRange {
            std::uint32_t minimum;
            std::uint32_t maximum;
    };

    inline constexpr NumericRange kPrecisionRange{kMinPrecision, kMaxPrecision};
    inline constexpr NumericRange kIterationRange{
        kMinIterations,
        kMaxIterations
    };
    inline constexpr NumericRange kDeadlineRange{
        kMinDeadlineMs,
        kMaxDeadlineMs
    };

    /**
     * Typed argument reader that records the first failure in an error
     * string.
     *
     * The referenced argument object and error string must outlive the
     * reader; methods never clear a previously recorded error.
     */
    class ArgumentReader {
        public:
            ArgumentReader(const Json & arguments, std::string & error)
                : arguments_(arguments), error_(error) {
            }

            bool read_string(
                std::string_view key,
                bool required,
                std::string & out
            );
            bool read_uint(
                std::string_view key,
                NumericRange range,
                std::uint32_t & out
            );

            template <std::size_t N>
            bool read_enum(
                std::string_view key,
                const std::array<EnumChoice, N> & choices,
                std::int32_t & out
            ) {
                const Json * value = arguments_.find(key);
                if (value == nullptr)
                    return true;
                if (!value->is_string()) {
                    error_ =
                        "argument '" + std::string(key) + "' must be a string";
                    return false;
                }
                for (const auto & choice : choices) {
                    if (choice.name == value->as_string()) {
                        out = choice.value;
                        return true;
                    }
                }
                error_ = "argument '" + std::string(key) +
                         "' has an unsupported value: " + value->as_string();
                return false;
            }

            bool read_bindings(
                std::vector<BindingStorage> & out,
                bool required = false
            );
            bool read_residuals(std::vector<std::string> & out);
            bool read_backend_options(
                const ToolDefinition & tool,
                RequestStorage & storage
            );

        private:
            bool read_binding_value(
                const Json & value,
                std::string_view key,
                std::string & out
            );
            bool read_binding_entry(
                const Json & value,
                const std::string & name,
                BindingStorage & binding
            );
            bool read_binding_object(
                const Json & value,
                const std::string & name,
                BindingStorage & binding
            );
            bool read_advanced_backend_options(
                const ToolDefinition & tool,
                RequestStorage & storage
            );
            bool read_optimization_options(RequestStorage & storage);

            const Json & arguments_;
            std::string & error_;
    };

    bool check_unknown_arguments(
        const Json & arguments,
        const Json & schema,
        std::string & error
    );

} // namespace texsolve::mcp::tools
