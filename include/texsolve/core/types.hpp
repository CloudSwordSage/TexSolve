#pragma once

#include "common/texsolve.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "texsolve/model/limits.hpp"

namespace texsolve::core {

    struct Config {
            uint32_t precision_digits = texsolve::kDefaultPrecisionDigits;
            uint32_t max_iterations = texsolve::kDefaultMaxIterations;
            uint32_t deadline_ms = texsolve::kDefaultDeadlineMs;
            uint32_t max_input_bytes = texsolve::kDefaultMaxInputBytes;
            uint32_t max_nesting_depth = texsolve::kDefaultMaxNestingDepth;
            uint32_t max_ast_nodes = texsolve::kDefaultMaxAstNodes;
            int32_t symbolic_backend = TEXSOLVE_SYMBOLIC_AUTO;
            int32_t linear_algebra_backend = TEXSOLVE_LINEAR_ALGEBRA_AUTO;
            int32_t integration_backend = TEXSOLVE_INTEGRATION_AUTO;
            int32_t optimization_backend = TEXSOLVE_OPTIMIZATION_AUTO;
    };

    struct DiagnosticStorage {
            int32_t severity = TEXSOLVE_SEVERITY_ERROR;
            int32_t code = TEXSOLVE_DIAGNOSTIC_NONE;
            size_t begin_byte = 0;
            size_t end_byte = 0;
            std::string message;
    };

    struct Definition {
            std::vector<std::string> parameters;
            std::string body;
    };

    struct DeadlineBudget {
            std::chrono::steady_clock::time_point started;
            uint32_t deadline_ms = 0;

            bool exceeded() const {
                const auto elapsed =
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - started
                    );
                return elapsed.count() >= deadline_ms;
            }

            uint32_t remaining_ms() const {
                const auto elapsed =
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - started
                    );
                return static_cast<uint32_t>(
                    deadline_ms -
                    std::min<int64_t>(deadline_ms, elapsed.count())
                );
            }

            std::chrono::steady_clock::time_point at() const {
                return started + std::chrono::milliseconds(deadline_ms);
            }
    };

    constexpr bool in_range(uint32_t value, uint32_t maximum) {
        return value == 0 || value <= maximum;
    }

    constexpr bool in_enum_range(int32_t value, int32_t maximum) {
        return value >= 0 && value <= maximum;
    }

    constexpr bool valid_config(const Config & config) {
        return in_range(
                   config.precision_digits,
                   texsolve::kPrecisionHardLimit
               ) &&
               in_range(config.max_iterations, texsolve::kIterationHardLimit) &&
               in_range(config.deadline_ms, texsolve::kDeadlineHardLimit) &&
               in_range(
                   config.max_input_bytes,
                   texsolve::kInputBytesHardLimit
               ) &&
               in_range(
                   config.max_nesting_depth,
                   texsolve::kNestingDepthHardLimit
               ) &&
               in_range(config.max_ast_nodes, texsolve::kAstNodeHardLimit) &&
               in_enum_range(
                   config.symbolic_backend,
                   TEXSOLVE_SYMBOLIC_GINAC
               ) &&
               in_enum_range(
                   config.linear_algebra_backend,
                   TEXSOLVE_LINEAR_ALGEBRA_ARMADILLO
               ) &&
               in_enum_range(
                   config.integration_backend,
                   TEXSOLVE_INTEGRATION_BOOST_MATH
               ) &&
               in_enum_range(
                   config.optimization_backend,
                   TEXSOLVE_OPTIMIZATION_NLOPT
               );
    }

    inline texsolve_string_view view_of(const std::string & value) {
        return {value.data(), value.size()};
    }

} // namespace texsolve::core

struct texsolve_result {
        texsolve_status status = TEXSOLVE_STATUS_OK;
        int32_t kind = TEXSOLVE_RESULT_NONE;
        std::string name;
        std::string exact;
        std::string approximation;
        std::string backend;
        std::vector<std::unique_ptr<texsolve_result>> children;
        std::unique_ptr<texsolve_result> metadata;
        std::vector<texsolve::core::DiagnosticStorage> diagnostics;
        const texsolve_result * parent = nullptr;
};

struct texsolve_context {
        texsolve::core::Config config;
        std::map<std::string, std::string> variables;
        std::map<std::string, texsolve::core::Definition> functions;
};
