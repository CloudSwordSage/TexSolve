#include "texsolve/parser/lexicon.hpp"
#include "texsolve/parser/parser.hpp"
#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace texsolve::parser {

    std::optional<Node> Parser::parse_command() {
        const std::size_t start = pos_;
        if (starts("\\frac"))
            return parse_fraction_or_derivative();
        if (starts("\\sqrt"))
            return parse_sqrt();
        if (starts("\\begin{"))
            return parse_matrix();
        if (starts("\\int") || starts("\\iint"))
            return parse_integral();
        if (starts("\\lim"))
            return parse_limit();
        if (starts("\\sum") || starts("\\prod"))
            return parse_fold();
        if (starts("\\operatorname{"))
            return parse_operator_name();
        if (starts("\\det"))
            return parse_matrix_builtin("det");
        if (starts("\\log"))
            return parse_log();
        if (starts("\\min") || starts("\\max"))
            return parse_variadic();

        ++pos_;
        const std::size_t name_start = pos_;
        while (pos_ < input_.size() &&
               std::isalpha(static_cast<unsigned char>(input_[pos_])))
            ++pos_;
        const std::string_view name =
            input_.substr(name_start, pos_ - name_start);
        if (name == "pi" || name == "infty")
            return make(
                NodeKind::Symbol,
                "\\" + std::string(name),
                start,
                pos_
            );
        if (std::find(std::begin(kGreek), std::end(kGreek), name) !=
            std::end(kGreek)) {
            return make(
                NodeKind::Symbol,
                "\\" + std::string(name),
                start,
                pos_
            );
        }
        if (std::find(
                std::begin(kSimpleFunctions),
                std::end(kSimpleFunctions),
                name
            ) != std::end(kSimpleFunctions)) {
            auto argument = starts("{") ? parse_group('{', '}') : std::nullopt;
            if (!argument)
                return fail_node("function requires a braced argument", pos_);
            return make(
                NodeKind::Call,
                std::string(name),
                start,
                argument->end,
                {std::move(*argument)}
            );
        }
        return fail_node(
            "unknown command",
            start,
            TEXSOLVE_DIAGNOSTIC_UNKNOWN_COMMAND
        );
    }

    std::optional<Node> Parser::parse_fraction_or_derivative() {
        const std::size_t start = pos_;
        consume("\\frac");
        const std::size_t saved = pos_;
        const auto numerator_text = extract_raw_group();
        const auto denominator_text =
            numerator_text ? extract_raw_group() : std::nullopt;
        if (!numerator_text || !denominator_text)
            return fail_node("fraction requires two groups", pos_);
        const bool derivative = numerator_text->starts_with("d") ||
                                numerator_text->starts_with("\\partial");
        const bool denominator_derivative =
            denominator_text->starts_with("d") ||
            denominator_text->starts_with("\\partial");
        if (derivative && denominator_derivative) {
            const auto numerator_order = derivative_order(*numerator_text);
            const auto derivative_variables =
                derivative_denominator_variables(*denominator_text);
            const bool partial = numerator_text->starts_with("\\partial");
            const bool valid_derivative =
                partial == denominator_text->starts_with("\\partial") &&
                numerator_order && derivative_variables &&
                *numerator_order == derivative_variables->size();
            if (!valid_derivative)
                return fail_node("derivative orders do not match", start);
            const bool ode_lhs =
                !partial && *numerator_text != "d" &&
                !numerator_text->ends_with(std::to_string(*numerator_order));
            if (ode_lhs)
                return make(
                    NodeKind::Derivative,
                    *numerator_text + "|" + *denominator_text,
                    start,
                    pos_
                );
            auto body = starts("{") ? parse_group('{', '}') : std::nullopt;
            if (!body)
                return fail_node("derivative requires an expression", pos_);
            std::string variables;
            for (const auto & variable : *derivative_variables) {
                if (!variables.empty())
                    variables += ',';
                variables += variable;
            }
            return make(
                NodeKind::Derivative,
                std::move(variables),
                start,
                body->end,
                {std::move(*body)}
            );
        }
        pos_ = saved;
        auto numerator = parse_group('{', '}');
        auto denominator = numerator ? parse_group('{', '}') : std::nullopt;
        if (!numerator || !denominator)
            return fail_node("fraction requires two groups", pos_);
        return make(
            NodeKind::Binary,
            "frac",
            start,
            denominator->end,
            {std::move(*numerator), std::move(*denominator)}
        );
    }

    std::optional<unsigned> Parser::derivative_order(
        std::string_view text
    ) const {
        if (!(text.starts_with("d") || text.starts_with("\\partial")))
            return std::nullopt;
        const auto marker = text.find('^');
        if (marker == std::string_view::npos)
            return 1;
        const auto digits = text.substr(
            marker + 1,
            text.find_first_not_of("0123456789", marker + 1) - marker - 1
        );
        return parse_positive_integer(digits);
    }

    std::optional<std::vector<std::string>> Parser::
        derivative_denominator_variables(std::string_view text) const {
        const bool partial = text.starts_with("\\partial");
        if (!partial && !text.starts_with("d"))
            return std::nullopt;
        std::vector<std::string> variables;
        std::size_t position = 0;
        do {
            while (position < text.size() &&
                   std::isspace(static_cast<unsigned char>(text[position])))
                ++position;
            const std::string_view prefix = partial ? "\\partial" : "d";
            if (!text.substr(position).starts_with(prefix))
                return std::nullopt;
            position += prefix.size();
            while (position < text.size() &&
                   std::isspace(static_cast<unsigned char>(text[position])))
                ++position;
            const std::size_t variable_start = position;
            if (position < text.size() && text[position] == '\\') {
                ++position;
                while (position < text.size() &&
                       std::isalpha(static_cast<unsigned char>(text[position])))
                    ++position;
            } else if (
                position < text.size() &&
                std::isalpha(static_cast<unsigned char>(text[position]))
            ) {
                ++position;
            } else {
                return std::nullopt;
            }
            const std::string variable(
                text.substr(variable_start, position - variable_start)
            );
            while (position < text.size() &&
                   std::isspace(static_cast<unsigned char>(text[position])))
                ++position;
            unsigned order = 1;
            if (position < text.size() && text[position] == '^') {
                const std::size_t order_start = ++position;
                while (position < text.size() &&
                       std::isdigit(static_cast<unsigned char>(text[position])))
                    ++position;
                const auto parsed_order = parse_positive_integer(
                    text.substr(order_start, position - order_start)
                );
                if (!parsed_order)
                    return std::nullopt;
                order = *parsed_order;
            }
            if (order > max_depth_ -
                            std::min<std::size_t>(variables.size(), max_depth_))
                return std::nullopt;
            variables.insert(variables.end(), order, variable);
            while (position < text.size() &&
                   std::isspace(static_cast<unsigned char>(text[position])))
                ++position;
        } while (partial && position < text.size());
        return position == text.size() && !variables.empty()
                   ? std::optional<std::vector<std::string>>(
                         std::move(variables)
                     )
                   : std::nullopt;
    }

    std::optional<Node> Parser::parse_sqrt() {
        const std::size_t start = pos_;
        consume("\\sqrt");
        std::string degree = "2";
        if (consume("[")) {
            const std::size_t degree_start = pos_;
            while (pos_ < input_.size() &&
                   std::isdigit(static_cast<unsigned char>(input_[pos_])))
                ++pos_;
            degree =
                std::string(input_.substr(degree_start, pos_ - degree_start));
            if (!consume("]") || degree.empty() || degree == "0")
                return fail_node("invalid root degree", degree_start);
        }
        auto radicand = starts("{") ? parse_group('{', '}') : std::nullopt;
        if (!radicand)
            return fail_node("root requires a braced expression", pos_);
        return make(
            NodeKind::Call,
            "sqrt:" + degree,
            start,
            radicand->end,
            {std::move(*radicand)}
        );
    }

    std::optional<Node> Parser::parse_log() {
        const std::size_t start = pos_;
        consume("\\log");
        std::optional<Node> base;
        if (consume("_")) {
            base = starts("{") ? parse_group('{', '}') : std::nullopt;
            if (!base)
                return fail_node("log base requires a group", pos_);
            if (base->text == "1" ||
                (base->kind == NodeKind::Integer && base->text == "1")) {
                return fail_node(
                    "log base cannot be one",
                    base->begin,
                    TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR
                );
            }
        }
        auto value = starts("{") ? parse_group('{', '}') : std::nullopt;
        if (!value)
            return fail_node("log requires a braced expression", pos_);
        const std::size_t end = value->end;
        std::vector<Node> arguments;
        arguments.push_back(std::move(*value));
        if (base)
            arguments.push_back(std::move(*base));
        return make(NodeKind::Call, "log", start, end, std::move(arguments));
    }

    std::optional<Node> Parser::parse_variadic() {
        const std::size_t start = pos_;
        const std::string name = starts("\\min") ? "min" : "max";
        consume(name == "min" ? "\\min" : "\\max");
        if (!consume("("))
            return fail_node("variadic function requires parentheses", pos_);
        const DepthGuard depth(*this);
        if (depth.exceeded()) {
            return fail_node(
                "nesting limit exceeded",
                start,
                TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT
            );
        }
        std::vector<Node> arguments;
        if (consume(")"))
            return fail_node("variadic function requires arguments", pos_);
        while (true) {
            auto argument = parse_expression();
            if (!argument)
                return std::nullopt;
            arguments.push_back(std::move(*argument));
            skip_space();
            if (consume(")"))
                break;
            if (!consume(","))
                return fail_node("expected ',' or ')'", pos_);
        }
        return make(NodeKind::Call, name, start, pos_, std::move(arguments));
    }

    std::optional<Node> Parser::parse_call(Node callee) {
        const std::size_t start = callee.begin;
        consume("(");
        const DepthGuard depth(*this);
        if (depth.exceeded()) {
            return fail_node(
                "nesting limit exceeded",
                start,
                TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT
            );
        }
        std::vector<Node> arguments;
        if (consume(")"))
            return fail_node("empty calls are not allowed", pos_);
        while (true) {
            auto argument = parse_expression();
            if (!argument)
                return std::nullopt;
            arguments.push_back(std::move(*argument));
            skip_space();
            if (consume(")"))
                break;
            if (!consume(","))
                return fail_node("expected ',' or ')'", pos_);
        }
        return make(
            NodeKind::Call,
            callee.text,
            start,
            pos_,
            std::move(arguments)
        );
    }

    std::optional<Node> Parser::parse_operator_name() {
        const std::size_t start = pos_;
        consume("\\operatorname{");
        const std::size_t name_start = pos_;
        if (pos_ >= input_.size() ||
            !(std::isalpha(static_cast<unsigned char>(input_[pos_])) ||
              input_[pos_] == '_')) {
            return fail_node("invalid operator name", pos_);
        }
        ++pos_;
        while (pos_ < input_.size() &&
               (std::isalnum(static_cast<unsigned char>(input_[pos_])) ||
                input_[pos_] == '_'))
            ++pos_;
        const std::string name(input_.substr(name_start, pos_ - name_start));
        if (!consume("}"))
            return fail_node("unterminated operator name", pos_);
        if (name == "rank" || name == "inv" || name == "eigenvalues" ||
            name == "eigenvectors") {
            return parse_matrix_builtin(name, start);
        }
        if (starts("("))
            return fail_node(
                "unknown command",
                start,
                TEXSOLVE_DIAGNOSTIC_UNKNOWN_COMMAND
            );
        return make(
            NodeKind::Symbol,
            "\\operatorname{" + name + "}",
            start,
            pos_
        );
    }

    std::optional<Node> Parser::parse_matrix_builtin(
        std::string name,
        std::optional<std::size_t> existing_start
    ) {
        const std::size_t start = existing_start.value_or(pos_);
        if (!existing_start)
            consume("\\det");
        std::optional<Node> argument;
        if (starts("\\begin{"))
            argument = parse_matrix();
        else if (starts("("))
            argument = parse_group('(', ')');
        else if (starts("{"))
            argument = parse_group('{', '}');
        if (!argument || argument->kind != NodeKind::Matrix) {
            return fail_node(
                "matrix operation requires a matrix",
                pos_,
                TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR
            );
        }
        return make(
            NodeKind::Call,
            std::move(name),
            start,
            argument->end,
            {std::move(*argument)}
        );
    }

    std::optional<Node> Parser::parse_matrix() {
        const std::size_t start = pos_;
        consume("\\begin{");
        const DepthGuard depth(*this);
        if (depth.exceeded()) {
            return fail_node(
                "nesting limit exceeded",
                start,
                TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT
            );
        }
        const std::size_t env_start = pos_;
        while (pos_ < input_.size() &&
               std::isalpha(static_cast<unsigned char>(input_[pos_])))
            ++pos_;
        const std::string env(input_.substr(env_start, pos_ - env_start));
        if ((env != "matrix" && env != "pmatrix" && env != "bmatrix") ||
            !consume("}")) {
            return fail_node(
                "unsupported matrix environment",
                start,
                TEXSOLVE_DIAGNOSTIC_UNKNOWN_COMMAND
            );
        }
        std::vector<Node> rows;
        std::size_t width = 0;
        while (true) {
            std::vector<Node> cells;
            while (true) {
                auto cell = parse_expression();
                if (!cell)
                    return std::nullopt;
                cells.push_back(std::move(*cell));
                if (!consume("&"))
                    break;
            }
            if (width == 0)
                width = cells.size();
            if (cells.size() != width)
                return fail_node(
                    "matrix rows must have equal width",
                    pos_,
                    TEXSOLVE_DIAGNOSTIC_DIMENSION_MISMATCH
                );
            const std::size_t row_begin = cells.front().begin;
            const std::size_t row_end = cells.back().end;
            auto row = make(
                NodeKind::Call,
                "row",
                row_begin,
                row_end,
                std::move(cells)
            );
            if (!row)
                return std::nullopt;
            rows.push_back(std::move(*row));
            if (consume("\\\\"))
                continue;
            break;
        }
        if (!consume("\\end{" + env + "}"))
            return fail_node("mismatched matrix environment", pos_);
        return make(NodeKind::Matrix, env, start, pos_, std::move(rows));
    }

} // namespace texsolve::parser
