#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "texsolve/evaluator/common.hpp"

namespace texsolve::evaluator {

    bool is_zero_basic(const RCP<const Basic> & value);
    RCP<const Basic> cancel_rational_expression(
        const RCP<const Basic> & expression
    );
    RCP<const Basic> reduce_sine_square_identity(
        const RCP<const Basic> & expression
    );
    ParseOutput parse_with_default_limits(std::string_view input);
    std::optional<std::string> normalize_latex_expression(
        const std::string & latex
    );

} // namespace texsolve::evaluator
