#pragma once

#include <Eigen/Dense>

#include <chrono>
#include <cstdint>
#include <exception>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/texsolve.h"
#include "texsolve/evaluator/api.hpp"
#include "texsolve/solver/api.hpp"
#include "texsolve/solver/symbolic.hpp"

namespace texsolve::solver {

    using SymEngine::Basic;
    using SymEngine::RCP;

    inline constexpr double kFallbackEvaluationValue = 1.0;
    inline constexpr uint32_t kMaxSolverIterations = 1000000;
    inline constexpr double kMillisecondsPerSecond = 1000.0;
    inline constexpr double kDecimalBase = 10.0;

    struct MatrixDimensionError : std::invalid_argument {
            using std::invalid_argument::invalid_argument;
    };

    struct MatrixSingularError : std::invalid_argument {
            using std::invalid_argument::invalid_argument;
    };

    std::string strip_latex_spaces(std::string text);
    SolverNode scalar(std::string name, double value, uint32_t precision);
    SolverNode complex_scalar(
        std::string name,
        double real,
        double imag,
        uint32_t precision
    );
    SolverNode basic_scalar(
        std::string name,
        const Basic & value,
        uint32_t precision
    );
    RCP<const Basic> normalize_integer_radicals(const RCP<const Basic> & value);
    SolverNode exact_scalar(std::string name, std::string exact);
    std::string normalized_set_latex(const Basic & value);
    SolverNode integer_node(std::string name, long value);
    SolverOutput failure(int status, int code, std::string message);

    /**
     * Execute operation and map matrix/backend exceptions to SolverOutput.
     *
     * MatrixDimensionError maps to DIMENSION_MISMATCH, MatrixSingularError to
     * SINGULAR_MATRIX, and other std::exception failures to
     * BACKEND_UNSUPPORTED.
     */
    template <typename Operation>
    SolverOutput handle_matrix_errors(Operation && operation) {
        try {
            return operation();
        } catch (const MatrixDimensionError & error) {
            return failure(
                TEXSOLVE_STATUS_SEMANTIC_ERROR,
                TEXSOLVE_DIAGNOSTIC_DIMENSION_MISMATCH,
                error.what()
            );
        } catch (const MatrixSingularError & error) {
            return failure(
                TEXSOLVE_STATUS_SEMANTIC_ERROR,
                TEXSOLVE_DIAGNOSTIC_SINGULAR_MATRIX,
                error.what()
            );
        } catch (const std::exception & error) {
            return failure(
                TEXSOLVE_STATUS_BACKEND_UNSUPPORTED,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                error.what()
            );
        }
    }

    /**
     * Execute operation and map any std::exception to NO_ANALYTIC_SOLUTION
     * with BACKEND_CAPABILITY.
     */
    template <typename Operation>
    SolverOutput handle_analytic_errors(Operation && operation) {
        try {
            return operation();
        } catch (const std::exception & error) {
            return failure(
                TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION,
                TEXSOLVE_DIAGNOSTIC_BACKEND_CAPABILITY,
                error.what()
            );
        }
    }

    bool is_deadline_exceeded(std::chrono::steady_clock::time_point deadline);

    /** Construct a DEADLINE_EXCEEDED output for a cooperative check. */
    SolverOutput deadline_failure(std::string message);
    void append_precision_metadata(SolverNode & node, uint32_t precision);
    void append_precision_metadata_if_empty(
        SolverNode & node,
        uint32_t precision
    );
    SolverOutput make_root_set_output(std::string backend, uint32_t precision);
    SolverNode make_root_node(
        SolverNode value,
        long multiplicity,
        std::string search_kind
    );
    void append_converged_metadata(
        SolverNode & root,
        long iterations,
        uint32_t precision
    );
    SolverNode build_variable_mapping(
        const Node & root,
        const std::vector<double> & values,
        uint32_t precision
    );
    bool is_objective_node(const Node & node);
    std::vector<Node>::const_iterator find_objective_position(
        const Node & root
    );
    RCP<const Basic> parse_expression_difference(
        const Node & left,
        const Node & right
    );
    double scalar_value(const Node & node);

} // namespace texsolve::solver
