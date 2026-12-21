#define BOOST_TEST_MODULE TexSolveSolvers
#include <boost/test/included/unit_test.hpp>

#include <cmath>
#include <string>
#include <string_view>

#include "common/texsolve.h"

namespace {

    std::string text(texsolve_string_view view) {
        return view.data == nullptr ? std::string{}
                                    : std::string(view.data, view.size);
    }

    texsolve_result * run(
        texsolve_context * context,
        std::string_view latex,
        int operation,
        const texsolve_binding * bindings = nullptr,
        std::size_t count = 0
    ) {
        texsolve_request request{};
        request.struct_size = sizeof(request);
        request.abi_version = TEXSOLVE_ABI_VERSION;
        request.operation = operation;
        request.latex = {latex.data(), latex.size()};
        request.bindings = bindings;
        request.binding_count = count;
        request.binding_stride = count == 0 ? 0 : sizeof(texsolve_binding);
        texsolve_result * result = nullptr;
        BOOST_REQUIRE_EQUAL(
            texsolve_execute(context, &request, &result),
            TEXSOLVE_STATUS_OK
        );
        BOOST_REQUIRE(result != nullptr);
        return result;
    }

    texsolve_binding binding(std::string_view name, std::string_view value) {
        texsolve_binding result{};
        result.struct_size = sizeof(result);
        result.name = {name.data(), name.size()};
        result.value_latex = {value.data(), value.size()};
        return result;
    }

    texsolve_status status_for(
        texsolve_context * context,
        texsolve_request & request,
        texsolve_result ** result
    ) {
        return texsolve_execute(context, &request, result);
    }

    const texsolve_result * named_child(
        const texsolve_result * result,
        std::string_view name
    ) {
        for (std::size_t index = 0; index < texsolve_result_child_count(result);
             ++index) {
            const auto * child = texsolve_result_child(result, index);
            if (text(texsolve_result_name(child)) == name)
                return child;
        }
        return nullptr;
    }

} // namespace

BOOST_AUTO_TEST_CASE(linear_algebra_returns_structured_results) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);
    auto * determinant =
        run(context,
            R"(\det\begin{pmatrix}1&2\\3&4\end{pmatrix})",
            TEXSOLVE_OPERATION_LINEAR_ALGEBRA);
    BOOST_TEST(text(texsolve_result_exact_latex(determinant)) == "-2");
    BOOST_TEST(text(texsolve_result_backend(determinant)) == "symengine");
    texsolve_result_destroy(determinant);
    auto * inverse =
        run(context,
            R"(\operatorname{inv}(\begin{pmatrix}1&2\\3&4\end{pmatrix}))",
            TEXSOLVE_OPERATION_LINEAR_ALGEBRA);
    BOOST_TEST(texsolve_result_kind(inverse) == TEXSOLVE_RESULT_MATRIX);
    BOOST_TEST(texsolve_result_child_count(inverse) == 2u);
    const auto * inverse_element =
        texsolve_result_child(texsolve_result_child(inverse, 0), 0);
    BOOST_TEST(text(texsolve_result_backend(inverse_element)) == "symengine");
    BOOST_TEST(
        texsolve_result_metadata(inverse_element) ==
        texsolve_result_metadata(inverse)
    );
    texsolve_result_destroy(inverse);
    auto * eigenvectors = run(
        context,
        R"(\operatorname{eigenvectors}(\begin{pmatrix}2&0\\0&3\end{pmatrix}))",
        TEXSOLVE_OPERATION_LINEAR_ALGEBRA
    );
    BOOST_TEST(texsolve_result_kind(eigenvectors) == TEXSOLVE_RESULT_MATRIX);
    texsolve_result_destroy(eigenvectors);

    const std::string armadillo_input =
        R"(\det\begin{pmatrix}1&2\\3&4\end{pmatrix})";
    texsolve_request armadillo{};
    armadillo.struct_size = sizeof(armadillo);
    armadillo.abi_version = TEXSOLVE_ABI_VERSION;
    armadillo.operation = TEXSOLVE_OPERATION_LINEAR_ALGEBRA;
    armadillo.linear_algebra_backend = TEXSOLVE_LINEAR_ALGEBRA_ARMADILLO;
    armadillo.latex = {armadillo_input.data(), armadillo_input.size()};
    texsolve_result * armadillo_result = nullptr;
    BOOST_REQUIRE_EQUAL(
        texsolve_execute(context, &armadillo, &armadillo_result),
        TEXSOLVE_STATUS_OK
    );
    BOOST_TEST(text(texsolve_result_backend(armadillo_result)) == "armadillo");
    texsolve_result_destroy(armadillo_result);

    auto * transpose =
        run(context,
            R"(\begin{pmatrix}1&2\\3&4\end{pmatrix}^{T})",
            TEXSOLVE_OPERATION_LINEAR_ALGEBRA);
    BOOST_TEST(texsolve_result_kind(transpose) == TEXSOLVE_RESULT_MATRIX);
    BOOST_TEST(
        text(texsolve_result_exact_latex(
            texsolve_result_child(texsolve_result_child(transpose, 0), 1)
        )) == "3"
    );
    texsolve_result_destroy(transpose);

    auto * symbolic =
        run(context,
            R"(\det\begin{pmatrix}x&0\\0&1\end{pmatrix})",
            TEXSOLVE_OPERATION_LINEAR_ALGEBRA);
    BOOST_TEST(texsolve_result_kind(symbolic) == TEXSOLVE_RESULT_SYMBOLIC);
    BOOST_TEST(text(texsolve_result_exact_latex(symbolic)) == "x");
    texsolve_result_destroy(symbolic);

    auto * symbolic_eigenvalues =
        run(context,
            R"(\operatorname{eigenvalues}\begin{pmatrix}a&b\\b&c\end{pmatrix})",
            TEXSOLVE_OPERATION_LINEAR_ALGEBRA);
    BOOST_TEST(
        texsolve_result_kind(symbolic_eigenvalues) == TEXSOLVE_RESULT_LIST
    );
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(symbolic_eigenvalues), 2u);
    for (std::size_t index = 0; index < 2; ++index) {
        const auto exact = text(texsolve_result_exact_latex(
            texsolve_result_child(symbolic_eigenvalues, index)
        ));
        BOOST_TEST(exact.find("a") != std::string::npos);
        BOOST_TEST(exact.find("c") != std::string::npos);
        BOOST_TEST(exact.find(R"(\sqrt)") != std::string::npos);
    }
    texsolve_result_destroy(symbolic_eigenvalues);

    auto * repeated_symbolic_eigenvalue =
        run(context,
            R"(\operatorname{eigenvalues}\begin{pmatrix}a&0\\0&a\end{pmatrix})",
            TEXSOLVE_OPERATION_LINEAR_ALGEBRA);
    BOOST_TEST(
        text(texsolve_result_backend(repeated_symbolic_eigenvalue)) ==
        "symengine"
    );
    BOOST_REQUIRE_EQUAL(
        texsolve_result_child_count(repeated_symbolic_eigenvalue),
        2u
    );
    BOOST_TEST(
        text(texsolve_result_exact_latex(
            texsolve_result_child(repeated_symbolic_eigenvalue, 0)
        )) == "a"
    );
    BOOST_TEST(
        text(texsolve_result_exact_latex(
            texsolve_result_child(repeated_symbolic_eigenvalue, 1)
        )) == "a"
    );
    texsolve_result_destroy(repeated_symbolic_eigenvalue);

    auto * triple_symbolic_eigenvalue = run(
        context,
        R"(\operatorname{eigenvalues}\begin{pmatrix}a&0&0\\0&a&0\\0&0&a\end{pmatrix})",
        TEXSOLVE_OPERATION_LINEAR_ALGEBRA
    );
    BOOST_REQUIRE_EQUAL(
        texsolve_result_child_count(triple_symbolic_eigenvalue),
        3u
    );
    for (std::size_t index = 0; index < 3; ++index) {
        BOOST_TEST(
            text(texsolve_result_exact_latex(
                texsolve_result_child(triple_symbolic_eigenvalue, index)
            )) == "a"
        );
    }
    texsolve_result_destroy(triple_symbolic_eigenvalue);

    const std::string precision_input =
        R"(\det\begin{pmatrix}1&2\\3&4\end{pmatrix})";
    texsolve_request precision_request{};
    precision_request.struct_size = sizeof(precision_request);
    precision_request.abi_version = TEXSOLVE_ABI_VERSION;
    precision_request.operation = TEXSOLVE_OPERATION_LINEAR_ALGEBRA;
    precision_request.precision_digits = 10000;
    precision_request.latex = {precision_input.data(), precision_input.size()};
    texsolve_result * precision_result = nullptr;
    BOOST_REQUIRE_EQUAL(
        texsolve_execute(context, &precision_request, &precision_result),
        TEXSOLVE_STATUS_OK
    );
    const auto * precision = named_child(
        texsolve_result_metadata(precision_result),
        "precision_digits"
    );
    BOOST_REQUIRE(precision != nullptr);
    BOOST_TEST(text(texsolve_result_exact_latex(precision)) == "10000");
    texsolve_result_destroy(precision_result);

    auto * complex_vectors = run(
        context,
        R"(\operatorname{eigenvectors}(\begin{pmatrix}0&-1\\1&0\end{pmatrix}))",
        TEXSOLVE_OPERATION_LINEAR_ALGEBRA
    );
    bool found_complex = false;
    for (std::size_t row = 0;
         row < texsolve_result_child_count(complex_vectors);
         ++row) {
        const auto * row_node = texsolve_result_child(complex_vectors, row);
        for (std::size_t col = 0; col < texsolve_result_child_count(row_node);
             ++col) {
            const auto * value_node = texsolve_result_child(row_node, col);
            if (texsolve_result_kind(value_node) == TEXSOLVE_RESULT_COMPLEX) {
                found_complex = texsolve_result_child_count(value_node) == 2;
            }
        }
    }
    BOOST_TEST(found_complex);
    texsolve_result_destroy(complex_vectors);
    texsolve_context_destroy(context);
}

BOOST_AUTO_TEST_CASE(polynomial_solver_returns_all_roots) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);
    auto * roots = run(context, "x^4-1=0", TEXSOLVE_OPERATION_SOLVE);
    BOOST_TEST(texsolve_result_kind(roots) == TEXSOLVE_RESULT_ROOT_SET);
    BOOST_TEST(texsolve_result_child_count(roots) == 4u);
    for (std::size_t index = 0; index < 4; ++index) {
        const auto * root = texsolve_result_child(roots, index);
        BOOST_TEST(texsolve_result_kind(root) == TEXSOLVE_RESULT_ROOT);
        BOOST_TEST(texsolve_result_child_count(root) == 3u);
    }
    texsolve_result_destroy(roots);

    auto * repeated = run(context, "x^2=0", TEXSOLVE_OPERATION_SOLVE);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(repeated), 1u);
    const auto * multiplicity =
        texsolve_result_child(texsolve_result_child(repeated, 0), 1);
    BOOST_TEST(text(texsolve_result_exact_latex(multiplicity)) == "2");
    texsolve_result_destroy(repeated);

    const std::string high_multiplicity_input = "(x-1)^4=0";
    texsolve_request high_multiplicity{};
    high_multiplicity.struct_size = sizeof(high_multiplicity);
    high_multiplicity.abi_version = TEXSOLVE_ABI_VERSION;
    high_multiplicity.operation = TEXSOLVE_OPERATION_SOLVE;
    high_multiplicity.max_iterations = 1;
    high_multiplicity.latex = {
        high_multiplicity_input.data(),
        high_multiplicity_input.size()
    };
    texsolve_result * high_multiplicity_result = nullptr;
    BOOST_REQUIRE_EQUAL(
        texsolve_execute(
            context,
            &high_multiplicity,
            &high_multiplicity_result
        ),
        TEXSOLVE_STATUS_OK
    );
    multiplicity = texsolve_result_child(
        texsolve_result_child(high_multiplicity_result, 0),
        1
    );
    BOOST_TEST(text(texsolve_result_exact_latex(multiplicity)) == "4");
    texsolve_result_destroy(high_multiplicity_result);

    auto * ordered = run(context, "x^2-12x+20=0", TEXSOLVE_OPERATION_SOLVE);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(ordered), 2u);
    const auto * first_value =
        texsolve_result_child(texsolve_result_child(ordered, 0), 0);
    BOOST_TEST(text(texsolve_result_exact_latex(first_value)) == "2");
    texsolve_result_destroy(ordered);
    texsolve_context_destroy(context);
}

BOOST_AUTO_TEST_CASE(linear_system_is_supported) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);
    auto * system =
        run(context,
            R"(\begin{cases}x+y=2\\x-y=0\end{cases})",
            TEXSOLVE_OPERATION_SOLVE);
    BOOST_TEST(texsolve_result_kind(system) == TEXSOLVE_RESULT_MAPPING);
    BOOST_TEST(texsolve_result_child_count(system) == 2u);
    texsolve_result_destroy(system);
    texsolve_context_destroy(context);
}

BOOST_AUTO_TEST_CASE(local_transcendental_root_is_supported) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);
    const auto start = binding("x", "3");
    auto * local =
        run(context, R"(\cos{x}=x)", TEXSOLVE_OPERATION_SOLVE, &start, 1);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(local), 1u);
    const auto * search_kind =
        texsolve_result_child(texsolve_result_child(local, 0), 2);
    BOOST_TEST(text(texsolve_result_exact_latex(search_kind)) == "local");
    texsolve_result_destroy(local);
    texsolve_context_destroy(context);
}

BOOST_AUTO_TEST_CASE(
    symbolic_equations_use_general_solver_before_numeric_fallback
) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);
    auto * polynomial =
        run(context, "(x+1)*(x-1)-2=0", TEXSOLVE_OPERATION_SOLVE);
    BOOST_TEST(texsolve_result_child_count(polynomial) == 2u);
    texsolve_result_destroy(polynomial);
    auto * radical =
        run(context, R"(\sqrt{x-1}=\sqrt{3})", TEXSOLVE_OPERATION_SOLVE);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(radical), 1u);
    BOOST_TEST(
        text(texsolve_result_exact_latex(
            texsolve_result_child(texsolve_result_child(radical, 0), 0)
        )) == "4"
    );
    texsolve_result_destroy(radical);
    auto * single_radical =
        run(context, R"(\sqrt{x}=2)", TEXSOLVE_OPERATION_SOLVE);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(single_radical), 1u);
    BOOST_TEST(
        text(texsolve_result_exact_latex(
            texsolve_result_child(texsolve_result_child(single_radical, 0), 0)
        )) == "4"
    );
    texsolve_result_destroy(single_radical);
    for (const std::string_view no_solution :
         {std::string_view{R"(\sqrt{x}=-2)"},
          std::string_view{R"(\sqrt{x}=\sqrt{x+1})"}}) {
        auto * empty = run(context, no_solution, TEXSOLVE_OPERATION_SOLVE);
        BOOST_TEST(texsolve_result_kind(empty) == TEXSOLVE_RESULT_ROOT_SET);
        BOOST_TEST(texsolve_result_child_count(empty) == 0u);
        texsolve_result_destroy(empty);
    }
    auto * trigonometric =
        run(context, R"(\sin{x}=0)", TEXSOLVE_OPERATION_SOLVE);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(trigonometric), 1u);
    const auto * family =
        texsolve_result_child(texsolve_result_child(trigonometric, 0), 0);
    BOOST_TEST(text(texsolve_result_exact_latex(family)) == R"(n \pi)");
    const auto * trig_domain =
        named_child(texsolve_result_metadata(trigonometric), "domain");
    BOOST_REQUIRE(trig_domain != nullptr);
    BOOST_TEST(
        text(texsolve_result_exact_latex(trig_domain)) == R"(n \in \mathbb{Z})"
    );
    BOOST_TEST(
        text(texsolve_result_exact_latex(
            texsolve_result_child(texsolve_result_child(trigonometric, 0), 2)
        )) == "analytic"
    );
    texsolve_result_destroy(trigonometric);

    auto * cosine = run(context, R"(\cos{x}=0)", TEXSOLVE_OPERATION_SOLVE);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(cosine), 1u);
    const auto cosine_family = text(texsolve_result_exact_latex(
        texsolve_result_child(texsolve_result_child(cosine, 0), 0)
    ));
    BOOST_TEST(cosine_family.find("oo") == std::string::npos);
    BOOST_TEST(cosine_family.find(R"(\mathbb{Z})") != std::string::npos);
    texsolve_result_destroy(cosine);

    auto * decimal_polynomial =
        run(context, "(x+1)^2+3*x-0.5*(x-2)^2=0", TEXSOLVE_OPERATION_SOLVE);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(decimal_polynomial), 2u);
    for (std::size_t index = 0; index < 2; ++index) {
        const auto * value = texsolve_result_child(
            texsolve_result_child(decimal_polynomial, index),
            0
        );
        BOOST_TEST(
            text(texsolve_result_exact_latex(value)).find(R"(\sqrt{51})") !=
            std::string::npos
        );
        BOOST_TEST(texsolve_result_kind(value) == TEXSOLVE_RESULT_SYMBOLIC);
    }
    texsolve_result_destroy(decimal_polynomial);

    auto * factorial =
        run(context, R"(\prod_{i=1}^{x}i=6)", TEXSOLVE_OPERATION_SOLVE);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(factorial), 1u);
    BOOST_TEST(
        text(texsolve_result_exact_latex(
            texsolve_result_child(texsolve_result_child(factorial, 0), 0)
        )) == "3"
    );
    const auto * product_domain =
        named_child(texsolve_result_metadata(factorial), "domain");
    BOOST_REQUIRE(product_domain != nullptr);
    BOOST_TEST(
        text(texsolve_result_exact_latex(product_domain)) ==
        R"(x \in \mathbb{Z}_{>0})"
    );
    texsolve_result_destroy(factorial);

    auto * not_factorial =
        run(context,
            R"(\prod_{i=1}^{x}i=121645100408832001)",
            TEXSOLVE_OPERATION_SOLVE);
    BOOST_TEST(texsolve_result_kind(not_factorial) == TEXSOLVE_RESULT_ROOT_SET);
    BOOST_TEST(texsolve_result_child_count(not_factorial) == 0u);
    product_domain =
        named_child(texsolve_result_metadata(not_factorial), "domain");
    BOOST_REQUIRE(product_domain != nullptr);
    BOOST_TEST(
        text(texsolve_result_exact_latex(product_domain)) ==
        R"(x \in \mathbb{Z}_{>0})"
    );
    texsolve_result_destroy(not_factorial);
    texsolve_context_destroy(context);
}

BOOST_AUTO_TEST_CASE(explicit_optimization_backend_capabilities_are_enforced) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);
    const auto start = binding("x", "0");
    const std::string objective = R"(\min_{x}{x^2},\;x\ge 1)";
    texsolve_request request{};
    request.struct_size = sizeof(request);
    request.abi_version = TEXSOLVE_ABI_VERSION;
    request.operation = TEXSOLVE_OPERATION_OPTIMIZE;
    request.optimization_kind = TEXSOLVE_OPTIMIZATION_KIND_GENERAL;
    request.latex = {objective.data(), objective.size()};
    request.bindings = &start;
    request.binding_count = 1;
    request.binding_stride = sizeof(start);
    request.optimization_backend = TEXSOLVE_OPTIMIZATION_CERES;
    texsolve_result * result = nullptr;
    BOOST_TEST(
        status_for(context, request, &result) ==
        TEXSOLVE_STATUS_BACKEND_UNSUPPORTED
    );
    texsolve_result_destroy(result);

    request.optimization_backend = TEXSOLVE_OPTIMIZATION_NLOPT;
    BOOST_REQUIRE_EQUAL(
        status_for(context, request, &result),
        TEXSOLVE_STATUS_OK
    );
    const auto * variables = texsolve_result_child(result, 0);
    BOOST_TEST(
        std::stod(text(
            texsolve_result_approximation(texsolve_result_child(variables, 0))
        )) >= 0.999
    );
    texsolve_result_destroy(result);

    const std::string bounded_objective = R"(\min_{x}{x^2})";
    const std::string lower = "1";
    auto bounded_start = start;
    bounded_start.lower_latex = {lower.data(), lower.size()};
    request.latex = {bounded_objective.data(), bounded_objective.size()};
    request.bindings = &bounded_start;
    request.optimization_backend = TEXSOLVE_OPTIMIZATION_NLOPT;
    BOOST_REQUIRE_EQUAL(
        status_for(context, request, &result),
        TEXSOLVE_STATUS_OK
    );
    variables = texsolve_result_child(result, 0);
    BOOST_TEST(
        std::stod(text(
            texsolve_result_approximation(texsolve_result_child(variables, 0))
        )) >= 0.999
    );
    texsolve_result_destroy(result);

    const std::string residual_text = "x-2";
    const texsolve_string_view residual{
        residual_text.data(),
        residual_text.size()
    };
    request.latex = {nullptr, 0};
    request.bindings = &start;
    request.optimization_kind = TEXSOLVE_OPTIMIZATION_KIND_LEAST_SQUARES;
    request.optimization_backend = TEXSOLVE_OPTIMIZATION_CERES;
    request.residuals = &residual;
    request.residual_count = 1;
    BOOST_REQUIRE_EQUAL(
        status_for(context, request, &result),
        TEXSOLVE_STATUS_OK
    );
    BOOST_TEST(text(texsolve_result_backend(result)) == "ceres");
    variables = texsolve_result_child(result, 0);
    BOOST_TEST(
        std::stod(text(
            texsolve_result_approximation(texsolve_result_child(variables, 0))
        )) == 2.0,
        boost::test_tools::tolerance(1e-8)
    );
    texsolve_result_destroy(result);

    request.optimization_backend = TEXSOLVE_OPTIMIZATION_NLOPT;
    BOOST_REQUIRE_EQUAL(
        status_for(context, request, &result),
        TEXSOLVE_STATUS_OK
    );
    BOOST_TEST(text(texsolve_result_backend(result)) == "nlopt");
    texsolve_result_destroy(result);

    const std::string invalid_objective = R"(\min_{x}{\sqrt{-1}})";
    request.latex = {invalid_objective.data(), invalid_objective.size()};
    request.optimization_kind = TEXSOLVE_OPTIMIZATION_KIND_GENERAL;
    request.residuals = nullptr;
    request.residual_count = 0;
    BOOST_TEST(
        status_for(context, request, &result) == TEXSOLVE_STATUS_NOT_CONVERGED
    );
    texsolve_result_destroy(result);
    texsolve_context_destroy(context);
}

BOOST_AUTO_TEST_CASE(
    optimization_does_not_report_ceres_iteration_limit_as_success
) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);
    const auto x = binding("x", "-1.2");
    const auto y = binding("y", "1");
    const texsolve_binding bindings[] = {x, y};
    const std::string first = "10(y-x^2)";
    const std::string second = "1-x";
    const texsolve_string_view residuals[] = {
        { first.data(),  first.size()},
        {second.data(), second.size()}
    };
    texsolve_request request{};
    request.struct_size = sizeof(request);
    request.abi_version = TEXSOLVE_ABI_VERSION;
    request.operation = TEXSOLVE_OPERATION_OPTIMIZE;
    request.optimization_kind = TEXSOLVE_OPTIMIZATION_KIND_LEAST_SQUARES;
    request.optimization_backend = TEXSOLVE_OPTIMIZATION_CERES;
    request.max_iterations = 1;
    request.bindings = bindings;
    request.binding_count = 2;
    request.binding_stride = sizeof(texsolve_binding);
    request.residuals = residuals;
    request.residual_count = 2;
    texsolve_result * result = nullptr;
    BOOST_TEST(
        texsolve_execute(context, &request, &result) ==
        TEXSOLVE_STATUS_NOT_CONVERGED
    );
    BOOST_REQUIRE(result != nullptr);
    BOOST_TEST(texsolve_result_status(result) == TEXSOLVE_STATUS_NOT_CONVERGED);
    texsolve_result_destroy(result);
    texsolve_context_destroy(context);
}

BOOST_AUTO_TEST_CASE(high_order_and_system_ode_are_normalized) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);
    auto * second_order =
        run(context,
            R"(\frac{d^2y}{dt^2}=-y,\;y(0)=0,\;y'(0)=1,\;t\in[0,1])",
            TEXSOLVE_OPERATION_ODE_IVP);
    const auto * last = texsolve_result_child(
        second_order,
        texsolve_result_child_count(second_order) - 1
    );
    BOOST_TEST(
        std::stod(
            text(texsolve_result_approximation(texsolve_result_child(last, 1)))
        ) == std::sin(1.0),
        boost::test_tools::tolerance(1e-4)
    );
    texsolve_result_destroy(second_order);

    auto * system = run(
        context,
        R"(\begin{cases}\frac{dx}{dt}=y\\\frac{dy}{dt}=-x\\x(0)=0\\y(0)=1\end{cases},\;t\in[0,1])",
        TEXSOLVE_OPERATION_ODE_IVP
    );
    last =
        texsolve_result_child(system, texsolve_result_child_count(system) - 1);
    BOOST_TEST(texsolve_result_child_count(last) == 3u);
    texsolve_result_destroy(system);

    const std::string invalid_ode =
        R"(\frac{dy}{dt}=\sqrt{-1},\;y(0)=1,\;t\in[0,1])";
    texsolve_request invalid_request{};
    invalid_request.struct_size = sizeof(invalid_request);
    invalid_request.abi_version = TEXSOLVE_ABI_VERSION;
    invalid_request.operation = TEXSOLVE_OPERATION_ODE_IVP;
    invalid_request.latex = {invalid_ode.data(), invalid_ode.size()};
    texsolve_result * invalid_result = nullptr;
    BOOST_TEST(
        texsolve_execute(context, &invalid_request, &invalid_result) ==
        TEXSOLVE_STATUS_NOT_CONVERGED
    );
    texsolve_result_destroy(invalid_result);
    texsolve_context_destroy(context);
}

BOOST_AUTO_TEST_CASE(regression_findings_fixes) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);
    auto * rank =
        run(context,
            R"(\operatorname{rank}\begin{pmatrix}1&2\\2&4\end{pmatrix})",
            TEXSOLVE_OPERATION_LINEAR_ALGEBRA);
    BOOST_TEST(text(texsolve_result_exact_latex(rank)) == "1");
    texsolve_result_destroy(rank);

    const std::string rank_input =
        R"(\operatorname{rank}\begin{pmatrix}1&2\\2&4\end{pmatrix})";
    texsolve_request armadillo_request{};
    armadillo_request.struct_size = sizeof(armadillo_request);
    armadillo_request.abi_version = TEXSOLVE_ABI_VERSION;
    armadillo_request.operation = TEXSOLVE_OPERATION_LINEAR_ALGEBRA;
    armadillo_request.linear_algebra_backend =
        TEXSOLVE_LINEAR_ALGEBRA_ARMADILLO;
    armadillo_request.latex = {rank_input.data(), rank_input.size()};
    texsolve_result * armadillo_rank = nullptr;
    BOOST_REQUIRE_EQUAL(
        texsolve_execute(context, &armadillo_request, &armadillo_rank),
        TEXSOLVE_STATUS_OK
    );
    BOOST_TEST(text(texsolve_result_exact_latex(armadillo_rank)) == "1");
    texsolve_result_destroy(armadillo_rank);

    const std::string mismatch_input =
        R"(\begin{pmatrix}1&2\\3&4\end{pmatrix}\begin{pmatrix}1&2&3\end{pmatrix})";
    texsolve_request mismatch_request{};
    mismatch_request.struct_size = sizeof(mismatch_request);
    mismatch_request.abi_version = TEXSOLVE_ABI_VERSION;
    mismatch_request.operation = TEXSOLVE_OPERATION_LINEAR_ALGEBRA;
    mismatch_request.latex = {mismatch_input.data(), mismatch_input.size()};
    texsolve_result * mismatch_result = nullptr;
    BOOST_TEST(
        texsolve_execute(context, &mismatch_request, &mismatch_result) ==
        TEXSOLVE_STATUS_SEMANTIC_ERROR
    );
    BOOST_REQUIRE(mismatch_result != nullptr);
    BOOST_TEST(text(texsolve_result_name(mismatch_result)).empty());
    BOOST_TEST(texsolve_result_diagnostic_count(mismatch_result) == 1u);
    texsolve_diagnostic diagnostic{};
    diagnostic.struct_size = sizeof(diagnostic);
    BOOST_REQUIRE_EQUAL(
        texsolve_result_diagnostic(mismatch_result, 0, &diagnostic),
        TEXSOLVE_STATUS_OK
    );
    BOOST_TEST(diagnostic.code == TEXSOLVE_DIAGNOSTIC_DIMENSION_MISMATCH);
    texsolve_result_destroy(mismatch_result);

    auto * product_inverse = run(
        context,
        R"(\begin{pmatrix}1&2\\3&4\end{pmatrix}\operatorname{inv}\begin{pmatrix}1&2\\3&4\end{pmatrix})",
        TEXSOLVE_OPERATION_LINEAR_ALGEBRA
    );
    BOOST_TEST(texsolve_result_kind(product_inverse) == TEXSOLVE_RESULT_MATRIX);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(product_inverse), 2u);
    const auto * first_row = texsolve_result_child(product_inverse, 0);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(first_row), 2u);
    BOOST_TEST(
        text(
            texsolve_result_exact_latex(texsolve_result_child(first_row, 0))
        ) == "1"
    );
    BOOST_TEST(
        text(
            texsolve_result_exact_latex(texsolve_result_child(first_row, 1))
        ) == "0"
    );
    texsolve_result_destroy(product_inverse);

    auto * inequality = run(context, R"(x^2\le 4)", TEXSOLVE_OPERATION_SOLVE);
    BOOST_TEST(texsolve_result_kind(inequality) == TEXSOLVE_RESULT_SYMBOLIC);
    BOOST_TEST(
        text(texsolve_result_exact_latex(inequality)) == R"(-2 \le x \le 2)"
    );
    texsolve_result_destroy(inequality);
    auto * relation_set = run(context, "x+y=2,x-y=0", TEXSOLVE_OPERATION_SOLVE);
    BOOST_TEST(texsolve_result_kind(relation_set) == TEXSOLVE_RESULT_MAPPING);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(relation_set), 2u);
    texsolve_result_destroy(relation_set);

    auto * cubic = run(context, "x^3=8", TEXSOLVE_OPERATION_SOLVE);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(cubic), 3u);
    for (std::size_t index = 0; index < 3; ++index) {
        const auto exact = text(texsolve_result_exact_latex(
            texsolve_result_child(texsolve_result_child(cubic, index), 0)
        ));
        BOOST_TEST(exact.find(R"(\sqrt[3]{-1})") == std::string::npos);
        BOOST_TEST(exact.find("j") == std::string::npos);
    }
    texsolve_result_destroy(cubic);

    auto * quintic = run(context, "x^5-1=0", TEXSOLVE_OPERATION_SOLVE);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(quintic), 5u);
    texsolve_result_destroy(quintic);
    const auto start_at_one = binding("x", "1");
    auto * quintic_local =
        run(context, "x^5-1=0", TEXSOLVE_OPERATION_SOLVE, &start_at_one, 1);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(quintic_local), 5u);
    texsolve_result_destroy(quintic_local);

    auto * absolute =
        run(context, R"(\left|x\right|=2)", TEXSOLVE_OPERATION_SOLVE);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(absolute), 2u);
    BOOST_TEST(
        text(texsolve_result_exact_latex(
            texsolve_result_child(texsolve_result_child(absolute, 0), 0)
        )) == "-2"
    );
    BOOST_TEST(
        text(texsolve_result_exact_latex(
            texsolve_result_child(texsolve_result_child(absolute, 1), 0)
        )) == "2"
    );
    texsolve_result_destroy(absolute);

    auto * no_solution =
        run(context, R"(\frac{1}{x}=0)", TEXSOLVE_OPERATION_SOLVE);
    BOOST_TEST(texsolve_result_kind(no_solution) == TEXSOLVE_RESULT_ROOT_SET);
    BOOST_TEST(texsolve_result_child_count(no_solution) == 0u);
    texsolve_result_destroy(no_solution);
    auto * contradiction = run(context, "x+1=x", TEXSOLVE_OPERATION_SOLVE);
    BOOST_TEST(texsolve_result_kind(contradiction) == TEXSOLVE_RESULT_ROOT_SET);
    BOOST_TEST(texsolve_result_child_count(contradiction) == 0u);
    texsolve_result_destroy(contradiction);
    auto * identity = run(context, "0=0", TEXSOLVE_OPERATION_SOLVE);
    BOOST_TEST(texsolve_result_kind(identity) == TEXSOLVE_RESULT_SYMBOLIC);
    texsolve_result_destroy(identity);

    auto * symbolic_product =
        run(context, R"(\prod_{i=1}^{x}i)", TEXSOLVE_OPERATION_PRODUCT);
    const auto * product_domain =
        named_child(texsolve_result_metadata(symbolic_product), "domain");
    BOOST_REQUIRE(product_domain != nullptr);
    BOOST_TEST(
        text(texsolve_result_exact_latex(product_domain)) ==
        R"(x \in \mathbb{Z}_{>0})"
    );
    texsolve_result_destroy(symbolic_product);

    const auto infeasible_start = binding("x", "1");
    const std::string infeasible = R"(\min_{x}{x^2},\;x\ge 1,\;x\le 0)";
    texsolve_request optimize_request{};
    optimize_request.struct_size = sizeof(optimize_request);
    optimize_request.abi_version = TEXSOLVE_ABI_VERSION;
    optimize_request.operation = TEXSOLVE_OPERATION_OPTIMIZE;
    optimize_request.latex = {infeasible.data(), infeasible.size()};
    optimize_request.bindings = &infeasible_start;
    optimize_request.binding_count = 1;
    optimize_request.binding_stride = sizeof(infeasible_start);
    texsolve_result * infeasible_result = nullptr;
    BOOST_TEST(
        status_for(context, optimize_request, &infeasible_result) ==
        TEXSOLVE_STATUS_NOT_CONVERGED
    );
    texsolve_result_destroy(infeasible_result);

    auto * logistic =
        run(context,
            R"(\frac{dy}{dt}=y(1-y),\;y(0)=0.5,\;t\in[0,2])",
            TEXSOLVE_OPERATION_ODE_IVP);
    const auto * logistic_last = texsolve_result_child(
        logistic,
        texsolve_result_child_count(logistic) - 1
    );
    BOOST_TEST(
        std::stod(text(texsolve_result_approximation(
            texsolve_result_child(logistic_last, 1)
        ))) == 0.880797077977882,
        boost::test_tools::tolerance(1e-6)
    );
    texsolve_result_destroy(logistic);

    const std::string dae = R"(\frac{dx}{dt}=y,\;x(0)=0,\;t\in[0,1])";
    texsolve_request ode_request{};
    ode_request.struct_size = sizeof(ode_request);
    ode_request.abi_version = TEXSOLVE_ABI_VERSION;
    ode_request.operation = TEXSOLVE_OPERATION_ODE_IVP;
    ode_request.latex = {dae.data(), dae.size()};
    texsolve_result * dae_result = nullptr;
    BOOST_TEST(
        texsolve_execute(context, &ode_request, &dae_result) ==
        TEXSOLVE_STATUS_UNSUPPORTED
    );
    texsolve_result_destroy(dae_result);
    const std::string missing_initial = R"(\frac{dy}{dt}=y,\;t\in[0,1])";
    ode_request.latex = {missing_initial.data(), missing_initial.size()};
    BOOST_TEST(
        texsolve_execute(context, &ode_request, &dae_result) ==
        TEXSOLVE_STATUS_SEMANTIC_ERROR
    );
    texsolve_result_destroy(dae_result);
    texsolve_context_destroy(context);
}

BOOST_AUTO_TEST_CASE(nlopt_and_sundials_paths_report_structured_metadata) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);
    const std::string_view name = "x";
    const std::string_view initial = "0";
    const auto start = binding(name, initial);
    auto * optimum =
        run(context,
            R"(\min_{x}{(x-1)^2})",
            TEXSOLVE_OPERATION_OPTIMIZE,
            &start,
            1);
    BOOST_TEST(texsolve_result_kind(optimum) == TEXSOLVE_RESULT_OPTIMUM);
    BOOST_TEST(text(texsolve_result_backend(optimum)) == "nlopt");
    BOOST_REQUIRE(texsolve_result_metadata(optimum) != nullptr);
    texsolve_result_destroy(optimum);

    auto * trajectory =
        run(context,
            R"(\frac{dy}{dt}=y,\;y(0)=1,\;t\in[0,1])",
            TEXSOLVE_OPERATION_ODE_IVP);
    BOOST_TEST(texsolve_result_kind(trajectory) == TEXSOLVE_RESULT_TRAJECTORY);
    BOOST_TEST(text(texsolve_result_backend(trajectory)) == "sundials");
    BOOST_REQUIRE(texsolve_result_child_count(trajectory) >= 2u);
    const auto * last = texsolve_result_child(
        trajectory,
        texsolve_result_child_count(trajectory) - 1
    );
    const auto * y = texsolve_result_child(last, 1);
    BOOST_TEST(
        std::stod(text(texsolve_result_approximation(y))) == std::exp(1.0),
        boost::test_tools::tolerance(1e-4)
    );
    texsolve_result_destroy(trajectory);
    texsolve_context_destroy(context);
}

BOOST_AUTO_TEST_CASE(audit_solver_regressions_are_fixed) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);

    const auto initial = binding("x", "1");
    auto * with_binding =
        run(context, "x^2-2=0", TEXSOLVE_OPERATION_SOLVE, &initial, 1);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(with_binding), 2u);
    for (std::size_t index = 0; index < 2; ++index) {
        const auto * root = texsolve_result_child(with_binding, index);
        const auto * search_kind = texsolve_result_child(root, 2);
        BOOST_TEST(
            text(texsolve_result_exact_latex(search_kind)) == "analytic"
        );
    }
    texsolve_result_destroy(with_binding);

    const auto trig_initial = binding("x", "3");
    auto * trig_with_binding =
        run(context,
            R"(\sin{x}=0)",
            TEXSOLVE_OPERATION_SOLVE,
            &trig_initial,
            1);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(trig_with_binding), 1u);
    const auto * trig_search_kind =
        texsolve_result_child(texsolve_result_child(trig_with_binding, 0), 2);
    BOOST_TEST(
        text(texsolve_result_exact_latex(trig_search_kind)) == "analytic"
    );
    texsolve_result_destroy(trig_with_binding);

    auto * linear =
        run(context,
            R"(\begin{cases}2x+3y=1\\x-y=0\end{cases})",
            TEXSOLVE_OPERATION_SOLVE);
    BOOST_TEST(texsolve_result_kind(linear) == TEXSOLVE_RESULT_MAPPING);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(linear), 2u);
    for (std::size_t index = 0; index < 2; ++index) {
        BOOST_TEST(
            text(texsolve_result_exact_latex(
                texsolve_result_child(linear, index)
            )) == R"(\frac{1}{5})"
        );
    }
    texsolve_result_destroy(linear);

    const auto parameter = binding("a", "1");
    auto * parameterized =
        run(context,
            R"(\begin{cases}x+a y=2\\x-y=0\end{cases})",
            TEXSOLVE_OPERATION_SOLVE,
            &parameter,
            1);
    BOOST_TEST(texsolve_result_kind(parameterized) == TEXSOLVE_RESULT_MAPPING);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(parameterized), 2u);
    for (std::size_t index = 0; index < 2; ++index) {
        BOOST_TEST(
            text(texsolve_result_exact_latex(
                texsolve_result_child(parameterized, index)
            )) == "1"
        );
    }
    texsolve_result_destroy(parameterized);

    const std::string nonlinear_input =
        R"(\begin{cases}xy=6\\x+y=5\end{cases})";
    texsolve_request nonlinear_request{};
    nonlinear_request.struct_size = sizeof(nonlinear_request);
    nonlinear_request.abi_version = TEXSOLVE_ABI_VERSION;
    nonlinear_request.operation = TEXSOLVE_OPERATION_SOLVE;
    nonlinear_request.latex = {nonlinear_input.data(), nonlinear_input.size()};
    texsolve_result * nonlinear_result = nullptr;
    BOOST_TEST(
        texsolve_execute(context, &nonlinear_request, &nonlinear_result) ==
        TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION
    );
    texsolve_result_destroy(nonlinear_result);

    const std::string armadillo_eigen_input =
        R"(\operatorname{eigenvalues}\begin{pmatrix}2&0\\0&3\end{pmatrix})";
    texsolve_request armadillo_request{};
    armadillo_request.struct_size = sizeof(armadillo_request);
    armadillo_request.abi_version = TEXSOLVE_ABI_VERSION;
    armadillo_request.operation = TEXSOLVE_OPERATION_LINEAR_ALGEBRA;
    armadillo_request.linear_algebra_backend =
        TEXSOLVE_LINEAR_ALGEBRA_ARMADILLO;
    armadillo_request.latex = {
        armadillo_eigen_input.data(),
        armadillo_eigen_input.size()
    };
    texsolve_result * armadillo_result = nullptr;
    BOOST_TEST(
        texsolve_execute(context, &armadillo_request, &armadillo_result) ==
        TEXSOLVE_STATUS_BACKEND_UNSUPPORTED
    );
    texsolve_result_destroy(armadillo_result);

    texsolve_context_destroy(context);
}
