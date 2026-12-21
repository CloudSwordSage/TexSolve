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
        unsigned value = 0;
        for (const char ch : text) {
            if (!std::isdigit(static_cast<unsigned char>(ch)))
                return std::nullopt;
            value = value * 10 + static_cast<unsigned>(ch - '0');
        }
        return value == 0 ? std::nullopt : std::optional<unsigned>(value);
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
        diagnostic_code_ = code;
    }

} // namespace texsolve::parser
