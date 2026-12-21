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

    Parser::Parser(ParserOptions options)
        : input_(options.input), max_depth_(options.max_depth),
          max_nodes_(options.max_nodes), offset_(options.offset),
          allow_ode_clause_(options.allow_ode_clause) {
    }

    ParseOutput Parser::run() {
        ParseOutput output;
        if (!is_valid_utf8(input_)) {
            output.message = "invalid UTF-8";
            output.diagnostic_code = TEXSOLVE_DIAGNOSTIC_INVALID_UTF8;
            return output;
        }
        if (input_.empty()) {
            fail("empty input", 0);
        } else if (
            input_.find("\\newcommand") != std::string_view::npos ||
            input_.find("\\def") != std::string_view::npos ||
            input_.find("\\input") != std::string_view::npos ||
            input_.find("\\include") != std::string_view::npos ||
            input_.find("\\usepackage") != std::string_view::npos
        ) {
            fail(
                "forbidden TeX command",
                input_.find('\\'),
                TEXSOLVE_DIAGNOSTIC_UNKNOWN_COMMAND
            );
        }
        if (!error_) {
            skip_space();
            auto root = parse_request();
            skip_space();
            if (root && pos_ != input_.size()) {
                fail(
                    "trailing input",
                    pos_,
                    TEXSOLVE_DIAGNOSTIC_TRAILING_INPUT
                );
            }
            if (root && !error_ &&
                !validate_derivative_shapes(*root, allow_ode_clause_)) {
                root.reset();
            }
            if (root && !error_) {
                output.ok = true;
                output.root = std::move(*root);
                output.node_count = node_count_;
                return output;
            }
        }
        output.message = message_;
        output.error_begin = offset_ + error_pos_;
        output.error_end = offset_ + error_end_;
        output.diagnostic_code = diagnostic_code_;
        output.node_count = node_count_;
        return output;
    }

    std::optional<Node> Parser::parse_request() {
        if (starts("\\begin{cases}"))
            return parse_cases();
        if (starts("\\min_") || starts("\\max_"))
            return parse_optimization();

        const std::size_t start = pos_;
        auto left = parse_expression();
        if (!left)
            return std::nullopt;
        skip_space();
        if (consume(":"))
            return parse_definition(std::move(*left), start);

        auto relation = parse_relation_tail(std::move(*left), start);
        if (!relation)
            return std::nullopt;
        if (relation->kind == NodeKind::Relation &&
            relation->children.front().kind == NodeKind::Derivative) {
            if (allow_ode_clause_)
                return relation;
            return parse_ode_relation(std::move(*relation), start);
        }
        if (relation->kind == NodeKind::Relation && starts(",")) {
            return parse_relation_list(std::move(*relation), start);
        }
        return relation;
    }

    std::optional<Node> Parser::parse_definition(Node left, std::size_t start) {
        if (!consume("="))
            return fail_node("expected '=' after ':'", pos_);
        if (left.kind != NodeKind::Symbol && left.kind != NodeKind::Call) {
            return fail_node("invalid definition target", start);
        }
        if (left.kind == NodeKind::Call) {
            std::vector<std::string> names;
            for (const auto & argument : left.children) {
                if (argument.kind != NodeKind::Symbol ||
                    std::find(names.begin(), names.end(), argument.text) !=
                        names.end()) {
                    return fail_node(
                        "duplicate or invalid function parameter",
                        argument.begin,
                        TEXSOLVE_DIAGNOSTIC_DUPLICATE_NAME
                    );
                }
                names.push_back(argument.text);
            }
        }
        auto value = parse_expression();
        if (!value)
            return std::nullopt;
        return make(
            NodeKind::Definition,
            ":=",
            start,
            value->end,
            {std::move(left), std::move(*value)}
        );
    }

    std::optional<std::pair<Node, Node>> Parser::parse_ode_interval() {
        auto lower = parse_expression();
        if (!lower || !consume(","))
            return fail_ode_interval();
        auto upper = parse_expression();
        if (!upper || !consume("]"))
            return fail_ode_interval();
        return std::make_pair(std::move(*lower), std::move(*upper));
    }

    std::optional<std::pair<Node, Node>> Parser::fail_ode_interval() {
        fail_node("invalid ODE interval", pos_);
        return std::nullopt;
    }

    std::optional<Node> Parser::parse_ode_initial_clause(
        std::size_t clause_start
    ) {
        auto clause_left = parse_expression();
        if (!clause_left)
            return std::nullopt;
        const std::size_t relation_start = clause_left->begin;
        auto clause =
            parse_relation_tail(std::move(*clause_left), relation_start);
        if (!clause || clause->kind != NodeKind::Relation) {
            return fail_node(
                "ODE initial value must be a relation",
                clause_start,
                TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM
            );
        }
        return clause;
    }

    std::optional<Node> Parser::parse_ode_relation(
        Node relation,
        std::size_t start
    ) {
        std::vector<Node> clauses;
        clauses.push_back(std::move(relation));
        bool has_interval = false;
        while (consume(",")) {
            consume_spacing();
            const std::size_t clause_start = pos_;
            const auto variable = parse_symbol_text();
            if (!variable)
                return fail_node("invalid ODE clause", pos_);
            if (consume("\\in[")) {
                auto interval = parse_ode_interval();
                if (!interval)
                    return std::nullopt;
                clauses.push_back(std::move(interval->first));
                clauses.push_back(std::move(interval->second));
                has_interval = true;
                continue;
            }
            pos_ = clause_start;
            auto clause = parse_ode_initial_clause(clause_start);
            if (!clause)
                return std::nullopt;
            clauses.push_back(std::move(*clause));
        }
        if (!has_interval || clauses.size() < 4) {
            return fail_node(
                "ODE requires an interval and initial values",
                start,
                TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM
            );
        }
        if (!complete_ode_initials(clauses)) {
            return fail_node(
                "ODE requires every initial derivative value",
                start,
                TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM
            );
        }
        return make(NodeKind::Ode, "ivp", start, pos_, std::move(clauses));
    }

    std::optional<Node> Parser::parse_relation_list(
        Node relation,
        std::size_t start
    ) {
        std::vector<Node> relations;
        relations.push_back(std::move(relation));
        while (consume(",")) {
            skip_space();
            const std::size_t relation_start = pos_;
            auto clause_left = parse_expression();
            if (!clause_left) {
                return fail_node(
                    "relation list requires relations",
                    relation_start
                );
            }
            auto clause =
                parse_relation_tail(std::move(*clause_left), relation_start);
            if (!clause || clause->kind != NodeKind::Relation) {
                return fail_node(
                    "relation list requires relations",
                    relation_start
                );
            }
            relations.push_back(std::move(*clause));
        }
        return make(
            NodeKind::Relation,
            "cases",
            start,
            pos_,
            std::move(relations)
        );
    }

    std::optional<Node> Parser::parse_relation_tail(
        Node left,
        std::size_t start
    ) {
        skip_space();
        const auto op = relation_operator();
        if (!op)
            return left;
        if (*op == "=" && starts("="))
            return fail_node("duplicate relation operator", pos_);
        auto right = parse_expression();
        if (!right)
            return std::nullopt;
        return make(
            NodeKind::Relation,
            *op,
            start,
            right->end,
            {std::move(left), std::move(*right)}
        );
    }

    std::optional<Node> Parser::parse_cases_ode(
        std::size_t start,
        std::vector<Node> clauses
    ) {
        consume_spacing();
        const auto variable = parse_symbol_text();
        if (!variable || !consume("\\in["))
            return fail_node("invalid ODE interval", pos_);
        auto lower = parse_expression();
        if (!lower || !consume(","))
            return fail_node("invalid ODE interval", pos_);
        auto upper = parse_expression();
        if (!upper || !consume("]"))
            return fail_node("invalid ODE interval", pos_);
        clauses.push_back(std::move(*lower));
        clauses.push_back(std::move(*upper));
        if (!complete_ode_initials(clauses)) {
            return fail_node(
                "ODE requires every initial derivative value",
                start,
                TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM
            );
        }
        return make(NodeKind::Ode, *variable, start, pos_, std::move(clauses));
    }

    std::optional<Node> Parser::parse_cases() {
        const std::size_t start = pos_;
        consume("\\begin{cases}");
        const auto end = input_.find("\\end{cases}", pos_);
        if (end == std::string_view::npos)
            return fail_node("unterminated cases environment", pos_);
        std::vector<Node> clauses;
        std::size_t cursor = pos_;
        while (cursor < end) {
            const auto separator = input_.find("\\\\", cursor);
            const auto clause_end =
                separator == std::string_view::npos || separator > end
                    ? end
                    : separator;
            if (node_count_ >= max_nodes_) {
                return fail_node(
                    "AST node limit exceeded",
                    cursor,
                    TEXSOLVE_DIAGNOSTIC_AST_NODE_LIMIT
                );
            }
            Parser clause_parser(
                ParserOptions{
                    input_.substr(cursor, clause_end - cursor),
                    max_depth_ - depth_,
                    max_nodes_ - node_count_,
                    offset_ + cursor,
                    true
                }
            );
            auto clause = clause_parser.run();
            node_count_ += clause.node_count;
            if (!clause.ok) {
                return fail_node(
                    clause.message,
                    clause.error_begin - offset_,
                    clause.diagnostic_code
                );
            }
            if (clause.root.kind != NodeKind::Relation &&
                clause.root.kind != NodeKind::Ode) {
                return fail_node("cases entries must be relations", cursor);
            }
            clauses.push_back(std::move(clause.root));
            cursor = clause_end == end ? end : clause_end + 2;
        }
        pos_ = end + std::string_view("\\end{cases}").size();
        if (consume(","))
            return parse_cases_ode(start, std::move(clauses));
        return make(
            NodeKind::Relation,
            "cases",
            start,
            pos_,
            std::move(clauses)
        );
    }

    std::optional<std::string> Parser::parse_symbol_text() {
        skip_space();
        const std::size_t start = pos_;
        if (pos_ < input_.size() &&
            std::isalpha(static_cast<unsigned char>(input_[pos_]))) {
            ++pos_;
            return std::string(input_.substr(start, 1));
        }
        if (starts("\\operatorname{")) {
            consume("\\operatorname{");
            const std::size_t name_start = pos_;
            while (pos_ < input_.size() &&
                   (std::isalnum(static_cast<unsigned char>(input_[pos_])) ||
                    input_[pos_] == '_'))
                ++pos_;
            if (name_start == pos_ || !consume("}"))
                return std::nullopt;
            return std::string(input_.substr(start, pos_ - start));
        }
        if (pos_ < input_.size() && input_[pos_] == '\\') {
            ++pos_;
            const std::size_t name_start = pos_;
            while (pos_ < input_.size() &&
                   std::isalpha(static_cast<unsigned char>(input_[pos_])))
                ++pos_;
            const std::string_view name =
                input_.substr(name_start, pos_ - name_start);
            if (std::find(std::begin(kGreek), std::end(kGreek), name) !=
                std::end(kGreek)) {
                return "\\" + std::string(name);
            }
        }
        pos_ = start;
        return std::nullopt;
    }

    bool Parser::complete_ode_initials(
        const std::vector<Node> & clauses
    ) const {
        std::vector<std::string> required;
        std::vector<std::string> provided;
        for (std::size_t index = 0; index + 2 < clauses.size(); ++index) {
            const auto & clause = clauses[index];
            if (clause.kind != NodeKind::Relation ||
                clause.children.size() != 2)
                continue;
            const auto & left = clause.children.front();
            if (left.kind == NodeKind::Call) {
                provided.push_back(left.text);
                continue;
            }
            if (left.kind != NodeKind::Derivative)
                continue;
            const auto separator = left.text.find('|');
            const auto numerator = left.text.substr(0, separator);
            unsigned order = 1;
            std::size_t state_begin = 1;
            if (numerator.starts_with("d^")) {
                const auto state_position =
                    numerator.find_first_not_of("0123456789", 2);
                const auto order_text =
                    state_position == std::string::npos
                        ? numerator.substr(2)
                        : numerator.substr(2, state_position - 2);
                const auto parsed_order = parse_positive_integer(order_text);
                if (!parsed_order)
                    return false;
                order = *parsed_order;
                state_begin = state_position == std::string::npos
                                  ? numerator.size()
                                  : state_position;
            }
            auto state_begin_pos = state_begin;
            while (state_begin_pos < numerator.size() &&
                   std::isspace(
                       static_cast<unsigned char>(numerator[state_begin_pos])
                   )) {
                ++state_begin_pos;
            }
            auto state_end = numerator.find_last_not_of(" \t\r\n");
            const auto state = state_begin_pos >= numerator.size() ||
                                       state_end == std::string::npos ||
                                       state_end < state_begin_pos
                                   ? std::string{}
                                   : numerator.substr(
                                         state_begin_pos,
                                         state_end - state_begin_pos + 1
                                     );
            if (state.empty())
                return false;
            for (unsigned derivative = 0; derivative < order; ++derivative) {
                required.push_back(state + std::string(derivative, '\''));
            }
        }
        return !required.empty() && std::all_of(
                                        required.begin(),
                                        required.end(),
                                        [&](const auto & name) {
                                            return std::find(
                                                       provided.begin(),
                                                       provided.end(),
                                                       name
                                                   ) != provided.end();
                                        }
                                    );
    }

} // namespace texsolve::parser
