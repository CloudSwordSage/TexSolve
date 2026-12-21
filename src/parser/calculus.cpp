#include "texsolve/parser/parser.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace texsolve::parser {

    std::optional<Node> Parser::parse_integral() {
        const std::size_t start = pos_;
        const bool twice = starts("\\iint");
        consume(twice ? "\\iint" : "\\int");
        std::vector<Node> children;
        if (consume("_")) {
            auto lower = starts("{") ? parse_group('{', '}') : std::nullopt;
            if (!lower || !consume("^"))
                return fail_node("integral bounds are incomplete", pos_);
            auto upper = starts("{") ? parse_group('{', '}') : std::nullopt;
            if (!upper)
                return fail_node("integral bounds are incomplete", pos_);
            children.push_back(std::move(*lower));
            children.push_back(std::move(*upper));
        }
        const auto differential = input_.find("\\,d", pos_);
        if (differential == std::string_view::npos)
            return fail_node("integral requires a differential", pos_);
        if (node_count_ >= max_nodes_) {
            return fail_node(
                "AST node limit exceeded",
                pos_,
                TEXSOLVE_DIAGNOSTIC_AST_NODE_LIMIT
            );
        }
        Parser body_parser(
            ParserOptions{
                input_.substr(pos_, differential - pos_),
                max_depth_ - depth_,
                max_nodes_ - node_count_,
                offset_ + pos_
            }
        );
        auto body_output = body_parser.run();
        node_count_ += body_output.node_count;
        if (!body_output.ok) {
            return fail_node(
                body_output.message,
                body_output.error_begin - offset_,
                body_output.diagnostic_code
            );
        }
        children.push_back(std::move(body_output.root));
        pos_ = differential + 3;
        const auto first_variable = parse_symbol_text();
        if (!first_variable)
            return fail_node("invalid differential variable", pos_);
        std::string variables = *first_variable;
        if (twice) {
            if (!consume("\\,d"))
                return fail_node(
                    "double integral requires two differentials",
                    pos_
                );
            const auto second_variable = parse_symbol_text();
            if (!second_variable || *second_variable == *first_variable) {
                return fail_node(
                    "double integral requires distinct "
                    "differentials",
                    pos_
                );
            }
            variables += "," + *second_variable;
        }
        return make(
            NodeKind::Integral,
            (twice ? "iint:" : "int:") + variables,
            start,
            pos_,
            std::move(children)
        );
    }

    std::optional<Node> Parser::parse_limit() {
        const std::size_t start = pos_;
        consume("\\lim");
        const DepthGuard depth(*this);
        if (depth.exceeded()) {
            return fail_node(
                "nesting limit exceeded",
                start,
                TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT
            );
        }
        if (!consume("_{"))
            return fail_node("limit requires a subscript", pos_);
        const auto variable = parse_symbol_text();
        skip_space();
        if (!variable || !consume("\\to"))
            return fail_node("limit requires \\to", pos_);
        limit_target_ = true;
        auto target = parse_expression();
        limit_target_ = false;
        if (!target)
            return std::nullopt;
        std::string direction;
        if (consume("^+"))
            direction = "+";
        else if (consume("^-"))
            direction = "-";
        if (!consume("}"))
            return fail_node("unterminated limit subscript", pos_);
        auto body = parse_expression();
        if (!body)
            return std::nullopt;
        return make(
            NodeKind::Limit,
            *variable + (direction.empty() ? "" : ":" + direction),
            start,
            body->end,
            {std::move(*target), std::move(*body)}
        );
    }

    std::optional<Node> Parser::parse_fold() {
        const std::size_t start = pos_;
        const std::string name = starts("\\sum") ? "sum" : "product";
        consume(name == "sum" ? "\\sum" : "\\prod");
        const DepthGuard depth(*this);
        if (depth.exceeded()) {
            return fail_node(
                "nesting limit exceeded",
                start,
                TEXSOLVE_DIAGNOSTIC_NESTING_LIMIT
            );
        }
        if (!consume("_{"))
            return fail_node("fold requires indexed lower bound", pos_);
        const auto variable = parse_symbol_text();
        if (!variable || !consume("="))
            return fail_node("fold lower bound requires assignment", pos_);
        auto lower = parse_expression();
        if (!lower || !consume("}") || !consume("^{"))
            return fail_node("invalid fold bounds", pos_);
        auto upper = parse_expression();
        if (!upper || !consume("}"))
            return fail_node("invalid fold upper bound", pos_);
        if (upper->text == "\\infty") {
            return fail_node(
                "infinite folds are unsupported",
                upper->begin,
                TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM
            );
        }
        auto body = parse_product();
        if (!body)
            return std::nullopt;
        return make(
            NodeKind::Fold,
            name + ":" + *variable,
            start,
            body->end,
            {std::move(*lower), std::move(*upper), std::move(*body)}
        );
    }

    std::optional<Node> Parser::parse_optimization() {
        const std::size_t start = pos_;
        const std::string name = starts("\\min_") ? "min" : "max";
        consume(name == "min" ? "\\min" : "\\max");
        if (!consume("_{"))
            return fail_node("optimization requires variables", pos_);
        std::vector<Node> children;
        while (true) {
            const auto variable = parse_symbol_text();
            if (!variable)
                return fail_node("invalid optimization variable", pos_);
            auto node = make(
                NodeKind::Symbol,
                *variable,
                pos_ - variable->size(),
                pos_
            );
            if (!node)
                return std::nullopt;
            children.push_back(std::move(*node));
            if (!consume(","))
                break;
        }
        if (!consume("}"))
            return fail_node("unterminated optimization variables", pos_);
        auto objective = starts("{") ? parse_group('{', '}') : std::nullopt;
        if (!objective)
            return fail_node("optimization requires an objective", pos_);
        children.push_back(std::move(*objective));
        while (consume(",")) {
            consume_spacing();
            auto left = parse_expression();
            if (!left)
                return std::nullopt;
            const std::size_t relation_start = left->begin;
            auto constraint =
                parse_relation_tail(std::move(*left), relation_start);
            if (!constraint || constraint->kind != NodeKind::Relation) {
                return fail_node(
                    "optimization constraint must be a relation",
                    pos_
                );
            }
            children.push_back(std::move(*constraint));
        }
        return make(
            NodeKind::Optimization,
            name,
            start,
            pos_,
            std::move(children)
        );
    }

} // namespace texsolve::parser
