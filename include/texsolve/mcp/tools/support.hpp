#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "common/texsolve.h"

namespace texsolve::mcp::tools {

    struct ResultDeleter {
            void operator()(texsolve_result * result) const noexcept {
                texsolve_result_destroy(result);
            }
    };
    using ResultHandle = std::unique_ptr<texsolve_result, ResultDeleter>;

    inline constexpr std::size_t kMaxExpressionBytes = 65536;
    inline constexpr std::size_t kMaxBindingValueBytes = 8192;
    inline constexpr std::size_t kMaxBindings = 32;
    inline constexpr std::size_t kMaxResiduals = 32;
    inline constexpr std::size_t kMaxTextBytes = 262144;
    inline constexpr std::size_t kMaxResultNodes = 20000;
    inline constexpr std::size_t kMaxResultDepth = 32;
    inline constexpr std::size_t kMaxIdentifierLength = 64;
    inline constexpr std::size_t kIndentSpaces = 2;
    inline constexpr std::uint32_t kMinPrecision = 1;
    inline constexpr std::uint32_t kMaxPrecision = 1000;
    inline constexpr std::uint32_t kMinIterations = 1;
    inline constexpr std::uint32_t kMaxIterations = 1000000;
    inline constexpr std::uint32_t kMinDeadlineMs = 1;
    inline constexpr std::uint32_t kMaxDeadlineMs = 600000;

    std::string string_of(texsolve_string_view view);

    struct NameEntry {
            std::int32_t value;
            std::string_view name;
    };

    inline constexpr std::array<NameEntry, 16> kResultKindNames{
        {
         {TEXSOLVE_RESULT_NONE, "none"},
         {TEXSOLVE_RESULT_INTEGER, "integer"},
         {TEXSOLVE_RESULT_RATIONAL, "rational"},
         {TEXSOLVE_RESULT_REAL, "real"},
         {TEXSOLVE_RESULT_COMPLEX, "complex"},
         {TEXSOLVE_RESULT_SYMBOLIC, "symbolic"},
         {TEXSOLVE_RESULT_BOOLEAN, "boolean"},
         {TEXSOLVE_RESULT_LIST, "list"},
         {TEXSOLVE_RESULT_MAPPING, "mapping"},
         {TEXSOLVE_RESULT_MATRIX, "matrix"},
         {TEXSOLVE_RESULT_ROOT_SET, "root_set"},
         {TEXSOLVE_RESULT_ROOT, "root"},
         {TEXSOLVE_RESULT_OPTIMUM, "optimum"},
         {TEXSOLVE_RESULT_TRAJECTORY, "trajectory"},
         {TEXSOLVE_RESULT_SAMPLE, "sample"},
         {TEXSOLVE_RESULT_METADATA, "metadata"},
         }
    };

    std::string_view result_kind_name(std::int32_t kind);
    std::string_view status_name(texsolve_status status);
    std::string_view severity_name(std::int32_t severity);
    std::string_view diagnostic_code_name(std::int32_t code);

} // namespace texsolve::mcp::tools
