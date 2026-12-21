#include "texsolve/parser/parser.hpp"
#include <boost/spirit/home/x3.hpp>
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

    namespace x3 = boost::spirit::x3;

    std::optional<Node> Parser::parse_expression() {
        return parse_sum();
    }

    std::optional<Node> Parser::parse_sum() {
        auto left = parse_product();
        if (!left)
            return std::nullopt;
        while (true) {
            skip_space();
            const std::size_t start = left->begin;
            std::string op;
            if (consume("+"))
                op = "+";
            else if (consume("-"))
                op = "-";
            else
                break;
            auto right = parse_product();
            if (!right)
                return fail_node("missing operand", pos_);
            left = make(
                NodeKind::Binary,
                op,
                start,
                right->end,
                {std::move(*left), std::move(*right)}
            );
        }
        return left;
    }

    std::optional<Node> Parser::parse_product() {
        auto left = parse_prefix();
        if (!left)
            return std::nullopt;
        while (true) {
            const bool had_space = offset_ + pos_ > left->end;
            skip_space();
            std::string op;
            if (consume("\\cdot"))
                op = "\\cdot";
            else if (consume("\\times"))
                op = "\\times";
            else if (consume("*"))
                op = "*";
            else if (consume("/"))
                op = "/";
            else if (
                starts_primary() &&
                (!had_space || starts("\\") || starts("(") ||
                 (left->kind == NodeKind::Binary &&
                  std::isalpha(static_cast<unsigned char>(input_[pos_]))))
            )
                op = "implicit";
            else
                break;
            auto right = parse_prefix();
            if (!right)
                return fail_node("missing factor", pos_);
            left = make(
                NodeKind::Binary,
                op,
                left->begin,
                right->end,
                {std::move(*left), std::move(*right)}
            );
        }
        return left;
    }

    std::optional<Node> Parser::parse_prefix() {
        skip_space();
        const std::size_t start = pos_;
        if (consume("+") || consume("-")) {
            const std::string op(1, input_[start]);
            const DepthGuard depth(*this);
            if (depth.exceeded()) {
                return fail_node(
                    "nesting limit exceeded",
                    start,
                    TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT
                );
            }
            auto child = parse_prefix();
            if (!child)
                return fail_node("missing unary operand", pos_);
            return make(
                NodeKind::Unary,
                op,
                start,
                child->end,
                {std::move(*child)}
            );
        }
        return parse_power();
    }

    std::optional<Node> Parser::parse_power() {
        auto base = parse_postfix();
        if (!base)
            return std::nullopt;
        skip_space();
        if (limit_target_ && (starts("^+") || starts("^-")))
            return base;
        if (!consume("^"))
            return base;
        const DepthGuard depth(*this);
        if (depth.exceeded()) {
            return fail_node(
                "nesting limit exceeded",
                pos_,
                TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT
            );
        }
        auto exponent = parse_prefix_or_group();
        if (!exponent)
            return fail_node("missing exponent", pos_);
        if (exponent->kind == NodeKind::Symbol && exponent->text == "T" &&
            (base->kind == NodeKind::Integer || base->kind == NodeKind::Real)) {
            return fail_node(
                "transpose requires a matrix expression",
                base->begin,
                TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR
            );
        }
        return make(
            NodeKind::Binary,
            "^",
            base->begin,
            exponent->end,
            {std::move(*base), std::move(*exponent)}
        );
    }

    std::optional<Node> Parser::parse_prefix_or_group() {
        skip_space();
        if (starts("{"))
            return parse_group('{', '}');
        return parse_prefix();
    }

    std::optional<Node> Parser::parse_postfix() {
        auto value = parse_primary();
        if (!value)
            return std::nullopt;
        while (consume("!")) {
            if (value->kind == NodeKind::Real ||
                (value->kind == NodeKind::Unary && value->text == "-")) {
                return fail_node(
                    "factorial requires a non-negative integer",
                    value->begin,
                    TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR
                );
            }
            value = make(
                NodeKind::Call,
                "factorial",
                value->begin,
                pos_,
                {std::move(*value)}
            );
        }
        return value;
    }

    std::optional<Node> Parser::parse_primary() {
        skip_space();
        const std::size_t start = pos_;
        if (pos_ >= input_.size())
            return fail_node("expected expression", pos_);
        if (starts("\\left|"))
            return parse_absolute();
        if (starts("\\left("))
            return parse_left_group();
        if (input_[pos_] == '{')
            return parse_group('{', '}');
        if (input_[pos_] == '(')
            return parse_group('(', ')');
        if (input_[pos_] == '\\')
            return parse_command();
        if (std::isdigit(static_cast<unsigned char>(input_[pos_])))
            return parse_number();
        if (std::isalpha(static_cast<unsigned char>(input_[pos_]))) {
            ++pos_;
            auto symbol = make(
                NodeKind::Symbol,
                std::string(input_.substr(start, 1)),
                start,
                pos_
            );
            if (!symbol)
                return std::nullopt;
            while (consume("'"))
                symbol->text.push_back('\'');
            if (starts("("))
                return parse_call(std::move(*symbol));
            return symbol;
        }
        return fail_node("unexpected token", pos_);
    }

    std::optional<Node> Parser::parse_number() {
        const std::size_t start = pos_;
        auto first = input_.begin() + static_cast<std::ptrdiff_t>(pos_);
        const auto last = input_.end();
        boost::iterator_range<std::string_view::const_iterator> raw;
        const auto grammar = x3::raw
            [+x3::digit >> -(x3::lit('.') >> +x3::digit) >>
             -(x3::char_("eE") >> -x3::char_("+-") >> +x3::digit)];
        if (!x3::parse(first, last, grammar, raw))
            return fail_node("invalid number", start);
        pos_ += static_cast<std::size_t>(std::distance(raw.begin(), raw.end()));
        if (pos_ < input_.size() &&
            (input_[pos_] == '.' || input_[pos_] == 'e' ||
             input_[pos_] == 'E')) {
            return fail_node("invalid number", pos_);
        }
        const std::string text(input_.substr(start, pos_ - start));
        return make(
            text.find_first_of(".eE") == std::string::npos ? NodeKind::Integer
                                                           : NodeKind::Real,
            text,
            start,
            pos_
        );
    }

    std::optional<Node> Parser::parse_group(char open, char close) {
        const std::size_t start = pos_;
        if (input_[pos_] != open)
            return fail_node("missing group opener", pos_);
        const DepthGuard depth(*this);
        if (depth.exceeded()) {
            return fail_node(
                "nesting limit exceeded",
                pos_,
                TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT
            );
        }
        ++pos_;
        auto value = parse_expression();
        skip_space();
        if (!value || pos_ >= input_.size() || input_[pos_] != close) {
            return fail_node("unterminated group", pos_);
        }
        ++pos_;
        value->begin = start;
        value->end = pos_;
        return value;
    }

    std::optional<Node> Parser::parse_left_group() {
        const std::size_t start = pos_;
        consume("\\left(");
        const DepthGuard depth(*this);
        if (depth.exceeded()) {
            return fail_node(
                "nesting limit exceeded",
                start,
                TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT
            );
        }
        auto value = parse_expression();
        skip_space();
        if (!value || !consume("\\right)")) {
            return fail_node("unterminated left/right group", pos_);
        }
        value->begin = start;
        value->end = pos_;
        return value;
    }

    std::optional<Node> Parser::parse_absolute() {
        const std::size_t start = pos_;
        consume("\\left|");
        const DepthGuard depth(*this);
        if (depth.exceeded()) {
            return fail_node(
                "nesting limit exceeded",
                start,
                TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT
            );
        }
        auto value = parse_expression();
        if (!value || !consume("\\right|"))
            return fail_node("unterminated absolute value", pos_);
        return make(NodeKind::Call, "abs", start, pos_, {std::move(*value)});
    }

} // namespace texsolve::parser
