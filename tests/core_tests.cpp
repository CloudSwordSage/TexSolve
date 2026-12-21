#define BOOST_TEST_MODULE TexSolveCore
#include <boost/test/included/unit_test.hpp>

#include <string>
#include <string_view>
#include <cmath>
#include <utility>

#include "common/texsolve.h"

namespace {

    std::string text(texsolve_string_view value) {
        return value.data == nullptr ? std::string{}
                                     : std::string(value.data, value.size);
    }

    texsolve_result * execute(
        texsolve_context * context,
        std::string_view latex,
        int32_t operation = TEXSOLVE_OPERATION_AUTO,
        int32_t backend = TEXSOLVE_SYMBOLIC_AUTO,
        int32_t integration_backend = TEXSOLVE_INTEGRATION_AUTO,
        uint32_t precision_digits = 0
    ) {
        texsolve_request request{};
        request.struct_size = sizeof(request);
        request.abi_version = TEXSOLVE_ABI_VERSION;
        request.operation = operation;
        request.symbolic_backend = backend;
        request.integration_backend = integration_backend;
        request.precision_digits = precision_digits;
        request.latex = {latex.data(), latex.size()};
        texsolve_result * result = nullptr;
        const auto status = texsolve_execute(context, &request, &result);
        BOOST_REQUIRE_EQUAL(status, TEXSOLVE_STATUS_OK);
        BOOST_REQUIRE(result != nullptr);
        return result;
    }

    texsolve_status status_of(
        texsolve_context * context,
        std::string_view latex
    ) {
        texsolve_request request{};
        request.struct_size = sizeof(request);
        request.abi_version = TEXSOLVE_ABI_VERSION;
        request.latex = {latex.data(), latex.size()};
        texsolve_result * result = nullptr;
        const auto status = texsolve_execute(context, &request, &result);
        texsolve_result_destroy(result);
        return status;
    }

    BOOST_AUTO_TEST_CASE(
        limits_and_integrals_follow_analytic_then_numeric_policy
    ) {
        texsolve_context * context = nullptr;
        BOOST_REQUIRE_EQUAL(
            texsolve_context_create(&context),
            TEXSOLVE_STATUS_OK
        );
        auto * limit = execute(context, R"(\lim_{x\to 0}\frac{\sin{x}}{x})");
        BOOST_TEST(text(texsolve_result_exact_latex(limit)) == "1");
        texsolve_result_destroy(limit);
        auto * right_limit = execute(context, R"(\lim_{x\to 0^+}\frac{1}{x})");
        BOOST_TEST(
            text(texsolve_result_exact_latex(right_limit)) == R"(\infty)"
        );
        texsolve_result_destroy(right_limit);
        auto * left_limit = execute(context, R"(\lim_{x\to 0^-}\frac{1}{x})");
        BOOST_TEST(
            text(texsolve_result_exact_latex(left_limit)) == R"(-\infty)"
        );
        texsolve_result_destroy(left_limit);
        auto * infinite_limit =
            execute(context, R"(\lim_{x \to \infty} \frac{1}{x})");
        BOOST_TEST(text(texsolve_result_exact_latex(infinite_limit)) == "0");
        texsolve_result_destroy(infinite_limit);
        auto * infinite_ratio =
            execute(context, R"(\lim_{x \to \infty}\frac{x+1}{x})");
        BOOST_TEST(text(texsolve_result_exact_latex(infinite_ratio)) == "1");
        texsolve_result_destroy(infinite_ratio);
        auto * higher_order_pole =
            execute(context, R"(\lim_{x\to 0}\frac{1}{x^2})");
        BOOST_TEST(
            text(texsolve_result_exact_latex(higher_order_pole)) == R"(\infty)"
        );
        texsolve_result_destroy(higher_order_pole);
        auto * higher_order_lhopital =
            execute(context, R"(\lim_{x\to 0}\frac{1-\cos{x}}{x^2})");
        BOOST_TEST(
            text(texsolve_result_exact_latex(higher_order_lhopital)) ==
            R"(\frac{1}{2})"
        );
        texsolve_result_destroy(higher_order_lhopital);

        auto * double_integral = execute(context, R"(\iint_{0}^{1}xy\,dx\,dy)");
        BOOST_TEST(
            text(texsolve_result_exact_latex(double_integral)) ==
            R"(\frac{1}{4})"
        );
        texsolve_result_destroy(double_integral);

        for (const int backend :
             {TEXSOLVE_INTEGRATION_GSL, TEXSOLVE_INTEGRATION_BOOST_MATH}) {
            auto * integral = execute(
                context,
                R"(\int_{0}^{1}\exp{-x^2}\,dx)",
                TEXSOLVE_OPERATION_INTEGRATE,
                TEXSOLVE_SYMBOLIC_AUTO,
                backend,
                10000
            );
            BOOST_TEST(
                std::stod(text(texsolve_result_approximation(integral))) ==
                    0.746824132812427,
                boost::test_tools::tolerance(1e-9)
            );
            BOOST_TEST(
                text(texsolve_result_backend(integral)) ==
                (backend == 1 ? "gsl" : "boost_math")
            );
            BOOST_TEST(text(texsolve_result_name(integral)) == "value");
            const auto * metadata = texsolve_result_metadata(integral);
            BOOST_REQUIRE(metadata != nullptr);
            const auto * reported_precision =
                texsolve_result_child(metadata, 0);
            BOOST_TEST(
                text(texsolve_result_name(reported_precision)) ==
                "precision_digits"
            );
            BOOST_TEST(
                text(texsolve_result_exact_latex(reported_precision)) == "12"
            );
            texsolve_result_destroy(integral);
        }

        const std::string invalid_integral = R"(\int_{0}^{1}\sqrt{-1}\,dx)";
        texsolve_request invalid_request{};
        invalid_request.struct_size = sizeof(invalid_request);
        invalid_request.abi_version = TEXSOLVE_ABI_VERSION;
        invalid_request.operation = TEXSOLVE_OPERATION_INTEGRATE;
        invalid_request.integration_backend = TEXSOLVE_INTEGRATION_GSL;
        invalid_request.latex = {
            invalid_integral.data(),
            invalid_integral.size()
        };
        texsolve_result * invalid_result = nullptr;
        BOOST_TEST(
            texsolve_execute(context, &invalid_request, &invalid_result) ==
            TEXSOLVE_STATUS_NOT_CONVERGED
        );
        texsolve_result_destroy(invalid_result);
        texsolve_context_destroy(context);
    }

    BOOST_AUTO_TEST_CASE(regression_limits_integrals_and_evaluation_fixes) {
        texsolve_context * context = nullptr;
        BOOST_REQUIRE_EQUAL(
            texsolve_context_create(&context),
            TEXSOLVE_STATUS_OK
        );

        auto * abs_right =
            execute(context, R"(\lim_{x\to 0^+}\frac{x}{\left|x\right|})");
        BOOST_TEST(text(texsolve_result_exact_latex(abs_right)) == "1");
        texsolve_result_destroy(abs_right);
        auto * abs_left =
            execute(context, R"(\lim_{x\to 0^-}\frac{x}{\left|x\right|})");
        BOOST_TEST(text(texsolve_result_exact_latex(abs_left)) == "-1");
        texsolve_result_destroy(abs_left);
        auto * squeeze = execute(context, R"(\lim_{x\to 0}x\sin{\frac{1}{x}})");
        BOOST_TEST(text(texsolve_result_exact_latex(squeeze)) == "0");
        texsolve_result_destroy(squeeze);
        auto * euler =
            execute(context, R"(\lim_{x\to\infty}(1+\frac{1}{x})^x)");
        BOOST_TEST(text(texsolve_result_exact_latex(euler)) == "e");
        texsolve_result_destroy(euler);
        auto * euler_zero =
            execute(context, R"(\lim_{x\to 0}(1+x)^{\frac{1}{x}})");
        BOOST_TEST(text(texsolve_result_exact_latex(euler_zero)) == "e");
        texsolve_result_destroy(euler_zero);
        auto * nested_fraction =
            execute(context, R"(\lim_{x\to 0}\frac{1}{\frac{\sin{x}}{x}})");
        BOOST_TEST(text(texsolve_result_exact_latex(nested_fraction)) == "1");
        texsolve_result_destroy(nested_fraction);
        auto * exponential_growth =
            execute(context, R"(\lim_{x\to\infty}\frac{x^2}{e^x})");
        BOOST_TEST(
            text(texsolve_result_exact_latex(exponential_growth)) == "0"
        );
        texsolve_result_destroy(exponential_growth);
        auto * exponential_infinity =
            execute(context, R"(\lim_{x\to\infty}e^x)");
        BOOST_TEST(
            text(texsolve_result_exact_latex(exponential_infinity)) ==
            R"(\infty)"
        );
        texsolve_result_destroy(exponential_infinity);
        BOOST_TEST(
            status_of(context, R"(\lim_{x\to\infty}x\sin{x})") ==
            TEXSOLVE_STATUS_SEMANTIC_ERROR
        );
        BOOST_TEST(
            status_of(context, R"(\lim_{x\to\infty}x\cos{x})") ==
            TEXSOLVE_STATUS_SEMANTIC_ERROR
        );
        BOOST_TEST(
            status_of(context, R"(\lim_{x\to 0}\sin{\frac{1}{x}})") ==
            TEXSOLVE_STATUS_SEMANTIC_ERROR
        );
        BOOST_TEST(
            status_of(context, R"(\lim_{x\to 0}\frac{1}{x})") ==
            TEXSOLVE_STATUS_SEMANTIC_ERROR
        );
        BOOST_TEST(
            status_of(context, R"(\lim_{x\to 0}\frac{\sin{x}}{x^2})") ==
            TEXSOLVE_STATUS_SEMANTIC_ERROR
        );

        auto * double_add = execute(context, R"(\iint_{0}^{1}(x+y)\,dx\,dy)");
        BOOST_TEST(text(texsolve_result_exact_latex(double_add)) == "1");
        texsolve_result_destroy(double_add);
        auto * scaled =
            execute(context, R"(\int 2x\,dx)", TEXSOLVE_OPERATION_INTEGRATE);
        BOOST_TEST(text(texsolve_result_exact_latex(scaled)) == "x^2");
        texsolve_result_destroy(scaled);
        const struct {
                std::string_view input;
                std::string_view contains;
        } integrals[] = {
            {    R"(\int \frac{1}{x}\,dx)",   "log"},
            {R"(\int \frac{1}{1+x^2}\,dx)",  "atan"},
            {         R"(\int \ln{x}\,dx)",   "log"},
            {      R"(\int \cos{x}^2\,dx)",   "sin"},
            {     R"(\int x\cdot e^x\,dx)", "e^{x}"},
        };
        for (const auto & entry : integrals) {
            auto * result =
                execute(context, entry.input, TEXSOLVE_OPERATION_INTEGRATE);
            BOOST_TEST(
                text(texsolve_result_exact_latex(result))
                    .find(entry.contains) != std::string::npos
            );
            texsolve_result_destroy(result);
        }
        BOOST_TEST(
            status_of(context, R"(\int_{0}^{1}\frac{1}{x}\,dx)") ==
            TEXSOLVE_STATUS_NOT_CONVERGED
        );

        auto * log_two = execute(context, R"(\log_{2}{8})");
        BOOST_TEST(text(texsolve_result_exact_latex(log_two)) == "3");
        texsolve_result_destroy(log_two);
        auto * log_ten = execute(context, R"(\log_{10}{100})");
        BOOST_TEST(text(texsolve_result_exact_latex(log_ten)) == "2");
        texsolve_result_destroy(log_ten);
        auto * log_default = execute(context, R"(\log{100})");
        BOOST_TEST(text(texsolve_result_exact_latex(log_default)) == "2");
        texsolve_result_destroy(log_default);
        auto * ceiling = execute(context, R"(\ceil{3.2})");
        BOOST_TEST(text(texsolve_result_exact_latex(ceiling)) == "4");
        texsolve_result_destroy(ceiling);
        auto * negative_odd_root = execute(context, R"(\sqrt[3]{-8})");
        BOOST_TEST(
            text(texsolve_result_exact_latex(negative_odd_root)) == "-2"
        );
        texsolve_result_destroy(negative_odd_root);
        auto * empty_sum = execute(context, R"(\sum_{k=1}^{0}k)");
        BOOST_TEST(text(texsolve_result_exact_latex(empty_sum)) == "0");
        texsolve_result_destroy(empty_sum);
        auto * empty_product = execute(context, R"(\prod_{k=1}^{0}k)");
        BOOST_TEST(text(texsolve_result_exact_latex(empty_product)) == "1");
        texsolve_result_destroy(empty_product);
        auto * symbolic_product = execute(context, R"(\prod_{i=1}^{x}i)");
        BOOST_REQUIRE(texsolve_result_metadata(symbolic_product) != nullptr);
        bool found_product_domain = false;
        for (std::size_t index = 0;
             index < texsolve_result_child_count(
                         texsolve_result_metadata(symbolic_product)
                     );
             ++index) {
            const auto * child = texsolve_result_child(
                texsolve_result_metadata(symbolic_product),
                index
            );
            if (text(texsolve_result_name(child)) == "domain") {
                found_product_domain =
                    text(texsolve_result_exact_latex(child)) ==
                    R"(x \in \mathbb{Z}_{>0})";
            }
        }
        BOOST_TEST(found_product_domain);
        texsolve_result_destroy(symbolic_product);
        BOOST_TEST(
            status_of(context, R"(\frac{1}{0})") ==
            TEXSOLVE_STATUS_SEMANTIC_ERROR
        );
        BOOST_TEST(
            status_of(context, R"(\operatorname{foo}(1))") ==
            TEXSOLVE_STATUS_PARSE_ERROR
        );
        auto * complex_exponential = execute(context, "e^{i\\pi}");
        BOOST_TEST(
            text(texsolve_result_exact_latex(complex_exponential)) == "-1"
        );
        texsolve_result_destroy(complex_exponential);
        auto * imaginary_unit = execute(context, R"(\sqrt{-1})");
        BOOST_TEST(text(texsolve_result_exact_latex(imaginary_unit)) == "i");
        texsolve_result_destroy(imaginary_unit);
        auto * complex_arcsine = execute(context, R"(\arcsin{2})");
        BOOST_TEST(
            text(texsolve_result_exact_latex(complex_arcsine)).find("i") !=
            std::string::npos
        );
        BOOST_TEST(
            text(texsolve_result_approximation(complex_arcsine)).find("nan") ==
            std::string::npos
        );
        texsolve_result_destroy(complex_arcsine);

        for (const int backend :
             {TEXSOLVE_SYMBOLIC_SYMENGINE, TEXSOLVE_SYMBOLIC_GINAC}) {
            auto * rational = execute(
                context,
                R"(\frac{x^2-1}{x-1})",
                TEXSOLVE_OPERATION_SIMPLIFY,
                backend
            );
            const auto rational_exact =
                text(texsolve_result_exact_latex(rational));
            BOOST_TEST(rational_exact.find("x") != std::string::npos);
            BOOST_TEST(rational_exact.find("\\frac") == std::string::npos);
            texsolve_result_destroy(rational);
            auto * trig_identity = execute(
                context,
                R"(\sin{x}^2+\cos{x}^2)",
                TEXSOLVE_OPERATION_SIMPLIFY,
                backend
            );
            BOOST_TEST(text(texsolve_result_exact_latex(trig_identity)) == "1");
            texsolve_result_destroy(trig_identity);
            auto * difference = execute(
                context,
                "(x+1)^2-(x-1)^2",
                TEXSOLVE_OPERATION_SIMPLIFY,
                backend
            );
            const auto difference_exact =
                text(texsolve_result_exact_latex(difference));
            BOOST_TEST(difference_exact.find("4") != std::string::npos);
            BOOST_TEST(difference_exact.find("x") != std::string::npos);
            texsolve_result_destroy(difference);
        }
        texsolve_context_destroy(context);
    }

    BOOST_AUTO_TEST_CASE(
        infinite_limits_use_asymptotic_properties_without_substituting_infinity
    ) {
        texsolve_context * context = nullptr;
        BOOST_REQUIRE_EQUAL(
            texsolve_context_create(&context),
            TEXSOLVE_STATUS_OK
        );
        const std::pair<std::string_view, std::string_view> cases[] = {
            {  R"(\lim_{x\to\infty}\frac{\sin{x}}{x})", "0"},
            {      R"(\lim_{x\to\infty}\sin{x}x^{-1})", "0"},
            {  R"(\lim_{x\to\infty}\frac{\cos{x}}{x})", "0"},
            { R"(\lim_{x\to\infty}\frac{\tanh{x}}{x})", "0"},
            {R"(\lim_{x\to\infty}\frac{x-\sin{x}}{x})", "1"},
            {   R"(\lim_{x\to\infty}\frac{\ln{x}}{x})", "0"},
            {  R"(\lim_{x\to\infty}\frac{x}{\exp{x}})", "0"},
        };
        for (const auto & [input, expected] : cases) {
            auto * result = execute(context, input);
            BOOST_TEST(text(texsolve_result_exact_latex(result)) == expected);
            texsolve_result_destroy(result);
        }
        texsolve_context_destroy(context);
    }

} // namespace

BOOST_AUTO_TEST_CASE(preserves_exact_numbers_and_result_lifetime) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);
    auto * rational = execute(context, R"(\frac{1}{3}+\frac{1}{6})");
    BOOST_TEST(texsolve_result_kind(rational) == TEXSOLVE_RESULT_RATIONAL);
    BOOST_TEST(text(texsolve_result_exact_latex(rational)) == R"(\frac{1}{2})");
    texsolve_context_destroy(context);
    BOOST_TEST(text(texsolve_result_exact_latex(rational)) == R"(\frac{1}{2})");
    texsolve_result_destroy(rational);
}

BOOST_AUTO_TEST_CASE(evaluates_factorials_inside_scalar_expressions) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);
    auto * factorial = execute(context, "11!");
    BOOST_TEST(texsolve_result_kind(factorial) == TEXSOLVE_RESULT_INTEGER);
    BOOST_TEST(text(texsolve_result_exact_latex(factorial)) == "39916800");
    texsolve_result_destroy(factorial);

    auto * nested = execute(context, "1+(5+6)!");
    BOOST_TEST(text(texsolve_result_exact_latex(nested)) == "39916801");
    texsolve_result_destroy(nested);
    texsolve_context_destroy(context);
}

BOOST_AUTO_TEST_CASE(
    finite_decimals_and_real_square_roots_are_simplified_exactly
) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);
    auto * decimal = execute(context, "0.5");
    BOOST_TEST(texsolve_result_kind(decimal) == TEXSOLVE_RESULT_RATIONAL);
    BOOST_TEST(text(texsolve_result_exact_latex(decimal)) == R"(\frac{1}{2})");
    texsolve_result_destroy(decimal);

    auto * root = execute(context, R"(\sqrt{9/(x*x)}+1/x)");
    const auto exact = text(texsolve_result_exact_latex(root));
    BOOST_TEST(exact.find(R"(\left|x\right|)") != std::string::npos);
    BOOST_TEST(exact.find(R"(\sqrt)") == std::string::npos);
    texsolve_result_destroy(root);

    auto * odd_root = execute(context, R"(\sqrt[3]{x^3})");
    BOOST_TEST(text(texsolve_result_exact_latex(odd_root)) == "x");
    texsolve_result_destroy(odd_root);
    auto * nested_root = execute(context, R"(\sqrt{\sqrt{x}})");
    const auto nested_exact = text(texsolve_result_exact_latex(nested_root));
    const bool nested_normalized = nested_exact == R"(x^{\frac{1}{4}})" ||
                                   nested_exact == R"(\sqrt[4]{x})";
    BOOST_TEST(nested_normalized);
    texsolve_result_destroy(nested_root);

    const std::string expression = R"(\sqrt{9/(x*x)})";
    const std::string name = "x";
    const std::string value = "i";
    texsolve_binding complex_binding{};
    complex_binding.struct_size = sizeof(complex_binding);
    complex_binding.name = {name.data(), name.size()};
    complex_binding.value_latex = {value.data(), value.size()};
    texsolve_request request{};
    request.struct_size = sizeof(request);
    request.abi_version = TEXSOLVE_ABI_VERSION;
    request.latex = {expression.data(), expression.size()};
    request.bindings = &complex_binding;
    request.binding_count = 1;
    request.binding_stride = sizeof(complex_binding);
    texsolve_result * complex = nullptr;
    BOOST_REQUIRE_EQUAL(
        texsolve_execute(context, &request, &complex),
        TEXSOLVE_STATUS_OK
    );
    BOOST_TEST(texsolve_result_kind(complex) == TEXSOLVE_RESULT_COMPLEX);
    texsolve_result_destroy(complex);

    const std::string odd_expression = R"(\sqrt[3]{x^3})";
    const std::string real_value = "-2";
    complex_binding.value_latex = {real_value.data(), real_value.size()};
    request.latex = {odd_expression.data(), odd_expression.size()};
    BOOST_REQUIRE_EQUAL(
        texsolve_execute(context, &request, &complex),
        TEXSOLVE_STATUS_OK
    );
    BOOST_TEST(text(texsolve_result_exact_latex(complex)) == "-2");
    texsolve_result_destroy(complex);
    complex_binding.value_latex = {value.data(), value.size()};
    BOOST_REQUIRE_EQUAL(
        texsolve_execute(context, &request, &complex),
        TEXSOLVE_STATUS_OK
    );
    BOOST_TEST(text(texsolve_result_exact_latex(complex)) != "i");
    texsolve_result_destroy(complex);
    const std::string nonreal_value = "(-1)^0.5";
    complex_binding.value_latex = {nonreal_value.data(), nonreal_value.size()};
    BOOST_REQUIRE_EQUAL(
        texsolve_execute(context, &request, &complex),
        TEXSOLVE_STATUS_OK
    );
    BOOST_TEST(text(texsolve_result_exact_latex(complex)) != "i");
    texsolve_result_destroy(complex);
    texsolve_context_destroy(context);
}

BOOST_AUTO_TEST_CASE(radical_powers_and_exponential_antiderivatives_are_exact) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);

    auto * squared = execute(context, R"((\sqrt{2})^2)");
    BOOST_TEST(text(texsolve_result_exact_latex(squared)) == "2");
    texsolve_result_destroy(squared);

    auto * postfix = execute(context, R"(\sqrt{2}^2)");
    BOOST_TEST(text(texsolve_result_exact_latex(postfix)) == "2");
    texsolve_result_destroy(postfix);

    auto * mixed = execute(context, R"(12(\sqrt{2})^2-8)");
    BOOST_TEST(text(texsolve_result_exact_latex(mixed)) == "16");
    texsolve_result_destroy(mixed);

    auto * indefinite =
        execute(context, R"(\int e^x \,dx)", TEXSOLVE_OPERATION_INTEGRATE);
    BOOST_TEST(text(texsolve_result_exact_latex(indefinite)) == "e^{x}");
    BOOST_TEST(text(texsolve_result_backend(indefinite)) == "symengine");
    texsolve_result_destroy(indefinite);

    auto * definite = execute(
        context,
        R"(\int_{0}^{1}e^x\,dx)",
        TEXSOLVE_OPERATION_INTEGRATE
    );
    BOOST_TEST(text(texsolve_result_exact_latex(definite)) == "-1 + e");
    texsolve_result_destroy(definite);

    auto * scaled =
        execute(context, R"(\int e^{2x}\,dx)", TEXSOLVE_OPERATION_INTEGRATE);
    BOOST_TEST(
        text(texsolve_result_exact_latex(scaled)) == R"(\frac{e^{2x}}{2})"
    );
    texsolve_result_destroy(scaled);

    texsolve_context_destroy(context);
}

BOOST_AUTO_TEST_CASE(classifies_expression_types_and_builds_complex_children) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);
    auto * sine = execute(context, R"(\sin{x})");
    BOOST_TEST(texsolve_result_kind(sine) == TEXSOLVE_RESULT_SYMBOLIC);
    texsolve_result_destroy(sine);
    auto * complex = execute(context, R"(\sqrt{-1})");
    BOOST_TEST(texsolve_result_kind(complex) == TEXSOLVE_RESULT_COMPLEX);
    BOOST_REQUIRE_EQUAL(texsolve_result_child_count(complex), 2u);
    BOOST_TEST(
        text(texsolve_result_name(texsolve_result_child(complex, 0))) == "real"
    );
    BOOST_TEST(
        text(texsolve_result_name(texsolve_result_child(complex, 1))) == "imag"
    );
    BOOST_TEST(
        texsolve_result_metadata(texsolve_result_child(complex, 0)) ==
        texsolve_result_metadata(complex)
    );
    texsolve_result_destroy(complex);
    texsolve_context_destroy(context);
}

BOOST_AUTO_TEST_CASE(rejects_non_symbol_binding_names) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);
    const std::string input = "x+1";
    const std::string value = "2";
    for (const std::string name :
         {std::string{},
          std::string{"x+y"},
          std::string{"{x}"},
          std::string{"\\pi"}}) {
        texsolve_binding binding{};
        binding.struct_size = sizeof(binding);
        binding.name = {name.data(), name.size()};
        binding.value_latex = {value.data(), value.size()};
        texsolve_request request{};
        request.struct_size = sizeof(request);
        request.abi_version = TEXSOLVE_ABI_VERSION;
        request.latex = {input.data(), input.size()};
        request.bindings = &binding;
        request.binding_count = 1;
        request.binding_stride = sizeof(binding);
        texsolve_result * result = nullptr;
        BOOST_TEST(
            texsolve_execute(context, &request, &result) ==
            TEXSOLVE_STATUS_SEMANTIC_ERROR
        );
        texsolve_result_destroy(result);
    }
    texsolve_context_destroy(context);
}

BOOST_AUTO_TEST_CASE(substitutes_bindings_and_reports_backend_metadata) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);
    const std::string_view latex = "x+1";
    const std::string_view name = "x";
    const std::string_view value = "2";
    texsolve_binding binding{};
    binding.struct_size = sizeof(binding);
    binding.name = {name.data(), name.size()};
    binding.value_latex = {value.data(), value.size()};
    texsolve_request request{};
    request.struct_size = sizeof(request);
    request.abi_version = TEXSOLVE_ABI_VERSION;
    request.latex = {latex.data(), latex.size()};
    request.bindings = &binding;
    request.binding_count = 1;
    request.binding_stride = sizeof(binding);
    request.symbolic_backend = TEXSOLVE_SYMBOLIC_SYMENGINE;
    texsolve_result * result = nullptr;
    BOOST_REQUIRE_EQUAL(
        texsolve_execute(context, &request, &result),
        TEXSOLVE_STATUS_OK
    );
    BOOST_TEST(text(texsolve_result_exact_latex(result)) == "3");
    BOOST_TEST(text(texsolve_result_backend(result)) == "symengine");
    const auto * metadata = texsolve_result_metadata(result);
    BOOST_REQUIRE(metadata != nullptr);
    BOOST_TEST(texsolve_result_kind(metadata) == TEXSOLVE_RESULT_METADATA);
    texsolve_result_destroy(result);
    texsolve_context_destroy(context);
}

BOOST_AUTO_TEST_CASE(symbolic_backends_and_calculus_follow_operation_contract) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);
    for (const int backend :
         {TEXSOLVE_SYMBOLIC_SYMENGINE, TEXSOLVE_SYMBOLIC_GINAC}) {
        auto * expanded =
            execute(context, "(x+1)^2", TEXSOLVE_OPERATION_EXPAND, backend);
        BOOST_TEST(
            text(texsolve_result_exact_latex(expanded)).find("x") !=
            std::string::npos
        );
        BOOST_TEST(
            text(texsolve_result_backend(expanded)) ==
            (backend == 1 ? "symengine" : "ginac")
        );
        texsolve_result_destroy(expanded);
    }
    auto * derivative = execute(context, R"(\frac{d}{dx}{x^3})");
    BOOST_TEST(
        text(texsolve_result_exact_latex(derivative)).find("3") !=
        std::string::npos
    );
    texsolve_result_destroy(derivative);
    auto * mixed = execute(
        context,
        R"(\frac{\partial^2}{\partial x \partial y}{x^2 y^3})"
    );
    const auto mixed_exact = text(texsolve_result_exact_latex(mixed));
    BOOST_TEST(mixed_exact.find("6") != std::string::npos);
    BOOST_TEST(mixed_exact.find("x") != std::string::npos);
    BOOST_TEST(mixed_exact.find("y^2") != std::string::npos);
    texsolve_result_destroy(mixed);
    auto * integral = execute(context, R"(\int x^2\,dx)");
    BOOST_TEST(
        text(texsolve_result_exact_latex(integral)).find("x") !=
        std::string::npos
    );
    texsolve_result_destroy(integral);
    auto * sum = execute(context, R"(\sum_{k=1}^{10}k)");
    BOOST_TEST(text(texsolve_result_exact_latex(sum)) == "55");
    texsolve_result_destroy(sum);
    auto * product = execute(context, R"(\prod_{k=1}^{5}k)");
    BOOST_TEST(text(texsolve_result_exact_latex(product)) == "120");
    texsolve_result_destroy(product);
    texsolve_context_destroy(context);
}

BOOST_AUTO_TEST_CASE(
    finite_folds_work_with_index_i_and_inside_scalar_expressions
) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);
    auto * shifted = execute(context, R"(\sum_{i=1}^{3}(i+1))");
    BOOST_TEST(text(texsolve_result_exact_latex(shifted)) == "9");
    texsolve_result_destroy(shifted);
    auto * squares = execute(context, R"(\sum_{i=1}^{4}i^2)");
    BOOST_TEST(text(texsolve_result_exact_latex(squares)) == "30");
    texsolve_result_destroy(squares);
    auto * largest_index = execute(
        context,
        R"(\sum_{i=9223372036854775807}^{9223372036854775807}i)"
    );
    BOOST_TEST(
        text(texsolve_result_exact_latex(largest_index)) ==
        "9223372036854775807"
    );
    texsolve_result_destroy(largest_index);
    auto * nested = execute(context, R"(1+\sum_{i=1}^{3}i-\prod_{j=1}^{2}j)");
    BOOST_TEST(text(texsolve_result_exact_latex(nested)) == "5");
    texsolve_result_destroy(nested);
    auto * composite = execute(
        context,
        R"(\frac{1}{2}x^2+3\cdot x-\sqrt{4}+\sin{0}+\ln{1}+\sum_{i=1}^{3}i-\prod_{j=1}^{2}j)"
    );
    BOOST_TEST(texsolve_result_kind(composite) == TEXSOLVE_RESULT_SYMBOLIC);
    BOOST_TEST(
        text(texsolve_result_exact_latex(composite)).find("x") !=
        std::string::npos
    );
    texsolve_result_destroy(composite);
    texsolve_context_destroy(context);
}

BOOST_AUTO_TEST_CASE(explicit_operation_rejects_incompatible_top_level_syntax) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);
    const std::string input = "x+1";
    texsolve_request request{};
    request.struct_size = sizeof(request);
    request.abi_version = TEXSOLVE_ABI_VERSION;
    request.operation = TEXSOLVE_OPERATION_ODE_IVP;
    request.latex = {input.data(), input.size()};
    texsolve_result * result = nullptr;
    BOOST_TEST(
        texsolve_execute(context, &request, &result) ==
        TEXSOLVE_STATUS_OPERATION_MISMATCH
    );
    texsolve_result_destroy(result);
    texsolve_context_destroy(context);
}

BOOST_AUTO_TEST_CASE(audit_regressions_are_fixed) {
    texsolve_context * context = nullptr;
    BOOST_REQUIRE_EQUAL(texsolve_context_create(&context), TEXSOLVE_STATUS_OK);

    auto make_request = [](std::string_view latex) {
        texsolve_request request{};
        request.struct_size = sizeof(request);
        request.abi_version = TEXSOLVE_ABI_VERSION;
        request.latex = {latex.data(), latex.size()};
        return request;
    };
    auto status_with = [&](std::string_view latex,
                           int32_t symbolic_backend = TEXSOLVE_SYMBOLIC_AUTO,
                           int32_t linear_backend =
                               TEXSOLVE_LINEAR_ALGEBRA_AUTO) {
        auto request = make_request(latex);
        request.symbolic_backend = symbolic_backend;
        request.linear_algebra_backend = linear_backend;
        texsolve_result * result = nullptr;
        const auto status = texsolve_execute(context, &request, &result);
        texsolve_result_destroy(result);
        return status;
    };
    auto diagnostic_code_of =
        [&](std::string_view latex) -> std::pair<texsolve_status, int32_t> {
        auto request = make_request(latex);
        texsolve_result * result = nullptr;
        auto status = texsolve_execute(context, &request, &result);
        texsolve_diagnostic diagnostic{};
        diagnostic.struct_size = sizeof(diagnostic);
        if (result != nullptr &&
            texsolve_result_diagnostic(result, 0, &diagnostic) ==
                TEXSOLVE_STATUS_OK) {
            texsolve_result_destroy(result);
            return {status, diagnostic.code};
        }
        texsolve_result_destroy(result);
        return {status, static_cast<int32_t>(TEXSOLVE_DIAGNOSTIC_NONE)};
    };

    {
        const std::string input = R"(\frac{dy}{dx})";
        auto request = make_request(input);
        texsolve_result * result = nullptr;
        const auto status = texsolve_execute(context, &request, &result);
        BOOST_TEST(status == TEXSOLVE_STATUS_SEMANTIC_ERROR);
        BOOST_REQUIRE(result != nullptr);
        BOOST_REQUIRE(texsolve_result_diagnostic_count(result) == 1u);
        texsolve_diagnostic diagnostic{};
        diagnostic.struct_size = sizeof(diagnostic);
        BOOST_REQUIRE_EQUAL(
            texsolve_result_diagnostic(result, 0, &diagnostic),
            TEXSOLVE_STATUS_OK
        );
        BOOST_TEST(diagnostic.begin_byte < diagnostic.end_byte);
        BOOST_TEST(diagnostic.end_byte <= input.size());
        texsolve_result_destroy(result);
    }

    auto * fraction_d = execute(context, R"(\frac{d}{2})");
    BOOST_TEST(texsolve_result_kind(fraction_d) == TEXSOLVE_RESULT_SYMBOLIC);
    texsolve_result_destroy(fraction_d);
    auto * fraction_dx = execute(context, R"(\frac{dx}{2})");
    BOOST_TEST(texsolve_result_kind(fraction_dx) == TEXSOLVE_RESULT_SYMBOLIC);
    texsolve_result_destroy(fraction_dx);

    BOOST_TEST(
        status_with(R"(\frac{d^999999999999999999999}{dx}{x})") !=
        TEXSOLVE_STATUS_OK
    );

    {
        const std::string nested_abs =
            R"(\left|\left|\left|x\right|\right|\right|)";
        auto request = make_request(nested_abs);
        request.max_nesting_depth = 2;
        texsolve_result * result = nullptr;
        BOOST_TEST(
            texsolve_execute(context, &request, &result) ==
            TEXSOLVE_STATUS_RESOURCE_LIMIT
        );
        texsolve_result_destroy(result);

        const std::string nested_call = "f(f(f(x)))";
        request = make_request(nested_call);
        request.max_nesting_depth = 2;
        result = nullptr;
        BOOST_TEST(
            texsolve_execute(context, &request, &result) ==
            TEXSOLVE_STATUS_RESOURCE_LIMIT
        );
        texsolve_result_destroy(result);

        const std::string nested_matrix =
            R"(\begin{pmatrix}\begin{pmatrix}1\end{pmatrix}\end{pmatrix})";
        request = make_request(nested_matrix);
        request.max_nesting_depth = 1;
        result = nullptr;
        BOOST_TEST(
            texsolve_execute(context, &request, &result) ==
            TEXSOLVE_STATUS_RESOURCE_LIMIT
        );
        texsolve_result_destroy(result);
    }

    {
        const std::string integral = R"(\int_{0}^{1} e^{x^2}\,dx)";
        auto request = make_request(integral);
        request.symbolic_backend = TEXSOLVE_SYMBOLIC_GINAC;
        texsolve_result * result = nullptr;
        BOOST_TEST(
            texsolve_execute(context, &request, &result) ==
            TEXSOLVE_STATUS_BACKEND_UNSUPPORTED
        );
        BOOST_REQUIRE(result != nullptr);
        BOOST_TEST(text(texsolve_result_backend(result)) == "ginac");
        texsolve_result_destroy(result);
    }

    auto * derivative_fold =
        execute(context, R"(\frac{d}{dx}{\sum_{k=1}^{2}x^k})");
    const auto derivative_fold_exact =
        text(texsolve_result_exact_latex(derivative_fold));
    BOOST_TEST(derivative_fold_exact.find("x") != std::string::npos);
    BOOST_TEST(derivative_fold_exact.find("2") != std::string::npos);
    texsolve_result_destroy(derivative_fold);

    auto * integral_factorial = execute(
        context,
        R"(\int_{0}^{1} 3!\,dx)",
        TEXSOLVE_OPERATION_INTEGRATE
    );
    BOOST_TEST(text(texsolve_result_exact_latex(integral_factorial)) == "6");
    texsolve_result_destroy(integral_factorial);

    const auto limit_fold =
        diagnostic_code_of(R"(\lim_{x\to 0}\sum_{k=1}^{2}x^k)");
    BOOST_TEST(limit_fold.first == TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION);

    {
        const std::string name = "a";
        const std::string value = "2";
        texsolve_binding binding{};
        binding.struct_size = sizeof(binding);
        binding.name = {name.data(), name.size()};
        binding.value_latex = {value.data(), value.size()};

        const std::string indefinite = R"(\int a*x\,dx)";
        auto request = make_request(indefinite);
        request.bindings = &binding;
        request.binding_count = 1;
        request.binding_stride = sizeof(binding);
        texsolve_result * result = nullptr;
        BOOST_REQUIRE_EQUAL(
            texsolve_execute(context, &request, &result),
            TEXSOLVE_STATUS_OK
        );
        const auto exact = text(texsolve_result_exact_latex(result));
        BOOST_TEST(exact.find("x^2") != std::string::npos);
        BOOST_TEST(exact.find('a') == std::string::npos);
        texsolve_result_destroy(result);

        const std::string definite = R"(\int_{0}^{1} a*x\,dx)";
        request.latex = {definite.data(), definite.size()};
        result = nullptr;
        BOOST_REQUIRE_EQUAL(
            texsolve_execute(context, &request, &result),
            TEXSOLVE_STATUS_OK
        );
        BOOST_TEST(text(texsolve_result_exact_latex(result)) == "1");
        texsolve_result_destroy(result);
    }

    BOOST_TEST(
        status_with(R"(\int \log_{x}{x}\,dx)") ==
        TEXSOLVE_STATUS_NO_ANALYTIC_SOLUTION
    );

    auto * numeric = execute(
        context,
        R"(\int_{0}^{1} e^{x^2}\,dx)",
        TEXSOLVE_OPERATION_INTEGRATE
    );
    const auto * metadata = texsolve_result_metadata(numeric);
    BOOST_REQUIRE(metadata != nullptr);
    bool found_converged = false;
    bool found_reason = false;
    for (std::size_t index = 0; index < texsolve_result_child_count(metadata);
         ++index) {
        const auto * child = texsolve_result_child(metadata, index);
        const auto name = text(texsolve_result_name(child));
        if (name == "converged")
            found_converged =
                text(texsolve_result_exact_latex(child)) == "true";
        if (name == "termination_reason")
            found_reason =
                text(texsolve_result_exact_latex(child)) == "converged";
    }
    BOOST_TEST(found_converged);
    BOOST_TEST(found_reason);
    texsolve_result_destroy(numeric);

    BOOST_TEST(
        status_with(
            R"(\operatorname{eigenvalues}\begin{pmatrix}2&0\\0&3\end{pmatrix})",
            TEXSOLVE_SYMBOLIC_AUTO,
            TEXSOLVE_LINEAR_ALGEBRA_ARMADILLO
        ) == TEXSOLVE_STATUS_BACKEND_UNSUPPORTED
    );

    texsolve_context_destroy(context);
}
