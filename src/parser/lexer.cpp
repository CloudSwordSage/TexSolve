#include "texsolve/parser/parser.hpp"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace texsolve::parser {

    std::optional<std::string> Parser::extract_raw_group() {
        if (!consume("{"))
            return std::nullopt;
        const std::size_t start = pos_;
        unsigned nested = 0;
        while (pos_ < input_.size()) {
            if (input_[pos_] == '{')
                ++nested;
            else if (input_[pos_] == '}') {
                if (nested == 0) {
                    const std::string value(input_.substr(start, pos_ - start));
                    ++pos_;
                    return value;
                }
                --nested;
            }
            ++pos_;
        }
        return std::nullopt;
    }

    std::optional<unsigned> Parser::parse_positive_integer(
        std::string_view text
    ) const {
        if (text.empty())
            return std::nullopt;
        for (const char ch : text) {
            if (!std::isdigit(static_cast<unsigned char>(ch)))
                return std::nullopt;
        }
        unsigned value = 0;
        const auto [end, error] =
            std::from_chars(text.data(), text.data() + text.size(), value);
        if (error != std::errc{} || end != text.data() + text.size() ||
            value == 0) {
            return std::nullopt;
        }
        return value;
    }

    std::optional<std::string> Parser::relation_operator() {
        if (consume("\\le"))
            return "\\le";
        if (consume("\\ge"))
            return "\\ge";
        if (consume("="))
            return "=";
        if (consume("<"))
            return "<";
        if (consume(">"))
            return ">";
        return std::nullopt;
    }

    bool Parser::starts_primary() const {
        if (pos_ >= input_.size())
            return false;
        const char ch = input_[pos_];
        if (std::isdigit(static_cast<unsigned char>(ch)) ||
            std::isalpha(static_cast<unsigned char>(ch)) || ch == '(' ||
            ch == '{')
            return true;
        if (ch != '\\')
            return false;
        return !starts("\\right") && !starts("\\end") && !starts("\\,") &&
               !starts("\\;") && !starts("\\le") && !starts("\\ge") &&
               !starts("\\in") && !starts("\\\\");
    }

    void Parser::consume_spacing() {
        skip_space();
        if (!consume("\\;"))
            consume("\\,");
        skip_space();
    }

    void Parser::skip_space() {
        while (pos_ < input_.size() &&
               std::isspace(static_cast<unsigned char>(input_[pos_])))
            ++pos_;
    }

    bool Parser::starts(std::string_view value) const {
        return input_.substr(pos_).starts_with(value);
    }

    bool Parser::consume(std::string_view value) {
        if (!starts(value))
            return false;
        pos_ += value.size();
        return true;
    }

    std::optional<Node> Parser::make(
        NodeKind kind,
        std::string text,
        std::size_t begin,
        std::size_t end,
        std::vector<Node> children
    ) {
        if (++node_count_ > max_nodes_) {
            return fail_node(
                "AST node limit exceeded",
                begin,
                TEXSOLVE_DIAGNOSTIC_AST_NODE_LIMIT
            );
        }
        return Node{
            kind,
            std::move(text),
            offset_ + begin,
            offset_ + end,
            std::move(children)
        };
    }

    std::optional<Node> Parser::fail_node(
        std::string message,
        std::size_t position,
        int32_t code
    ) {
        fail(std::move(message), position, code);
        return std::nullopt;
    }

    void Parser::fail(std::string message, std::size_t position, int32_t code) {
        if (error_)
            return;
        error_ = true;
        message_ = std::move(message);
        error_pos_ = std::min(position, input_.size());
        error_end_ = std::min(input_.size(), error_pos_ + 1);
        diagnostic_code_ = code;
    }

    void Parser::fail_range(
        std::string message,
        std::size_t begin,
        std::size_t end,
        int32_t code
    ) {
        if (error_)
            return;
        error_ = true;
        message_ = std::move(message);
        error_pos_ = std::min(begin, input_.size());
        error_end_ = std::min(std::max(end, error_pos_ + 1), input_.size());
        diagnostic_code_ = code;
    }

    bool Parser::validate_derivative_shapes(
        const Node & node,
        bool inside_ode
    ) {
        const bool ode_context = inside_ode || node.kind == NodeKind::Ode;
        if (node.kind == NodeKind::Derivative && !ode_context &&
            node.children.size() != 1) {
            const std::size_t begin =
                node.begin > offset_ ? node.begin - offset_ : 0;
            const std::size_t end =
                node.end > offset_ ? node.end - offset_ : begin;
            fail_range(
                "derivative requires an expression",
                begin,
                end,
                TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM
            );
            return false;
        }
        for (const auto & child : node.children) {
            if (!validate_derivative_shapes(child, ode_context))
                return false;
        }
        return true;
    }

} // namespace texsolve::parser
