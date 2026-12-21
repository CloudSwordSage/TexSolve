#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "texsolve/model/ast.hpp"
#include "texsolve/parser/api.hpp"

namespace texsolve::parser {

    struct ParserOptions {
            std::string_view input;
            uint32_t max_depth = 0;
            uint32_t max_nodes = 0;
            std::size_t offset = 0;
            bool allow_ode_clause = false;
    };

    class Parser {
        public:
            explicit Parser(ParserOptions options);
            ParseOutput run();

        private:
            std::optional<Node> parse_request();
            std::optional<Node> parse_definition(Node left, std::size_t start);
            std::optional<std::pair<Node, Node>> parse_ode_interval();
            std::optional<std::pair<Node, Node>> fail_ode_interval();
            std::optional<Node> parse_ode_initial_clause(
                std::size_t clause_start
            );
            std::optional<Node> parse_ode_relation(
                Node relation,
                std::size_t start
            );
            std::optional<Node> parse_relation_list(
                Node relation,
                std::size_t start
            );
            std::optional<Node> parse_relation_tail(
                Node left,
                std::size_t start
            );
            std::optional<Node> parse_expression();
            std::optional<Node> parse_sum();
            std::optional<Node> parse_product();
            std::optional<Node> parse_prefix();
            std::optional<Node> parse_power();
            std::optional<Node> parse_prefix_or_group();
            std::optional<Node> parse_postfix();
            std::optional<Node> parse_primary();
            std::optional<Node> parse_number();
            std::optional<Node> parse_group(char open, char close);
            std::optional<Node> parse_left_group();
            std::optional<Node> parse_absolute();
            std::optional<Node> parse_command();
            std::optional<Node> parse_fraction_or_derivative();
            std::optional<unsigned> derivative_order(
                std::string_view text
            ) const;
            std::optional<std::vector<std::string>>
            derivative_denominator_variables(std::string_view text) const;
            std::optional<Node> parse_sqrt();
            std::optional<Node> parse_log();
            std::optional<Node> parse_variadic();
            std::optional<Node> parse_call(Node callee);
            std::optional<Node> parse_operator_name();
            std::optional<Node> parse_matrix_builtin(
                std::string name,
                std::optional<std::size_t> existing_start = std::nullopt
            );
            std::optional<Node> parse_matrix();
            std::optional<Node> parse_integral();
            std::optional<Node> parse_limit();
            std::optional<Node> parse_fold();
            std::optional<Node> parse_optimization();
            std::optional<Node> parse_cases_ode(
                std::size_t start,
                std::vector<Node> clauses
            );
            std::optional<Node> parse_cases();
            std::optional<std::string> parse_symbol_text();
            bool complete_ode_initials(const std::vector<Node> & clauses) const;
            std::optional<std::string> extract_raw_group();
            std::optional<unsigned> parse_positive_integer(
                std::string_view text
            ) const;
            /** Reject derivative nodes that have no body outside an ODE. */
            bool validate_derivative_shapes(const Node & node, bool inside_ode);
            std::optional<std::string> relation_operator();
            bool starts_primary() const;
            void consume_spacing();
            void skip_space();
            bool starts(std::string_view value) const;
            bool consume(std::string_view value);
            std::optional<Node> make(
                NodeKind kind,
                std::string text,
                std::size_t begin,
                std::size_t end,
                std::vector<Node> children = {}
            );
            std::optional<Node> fail_node(
                std::string message,
                std::size_t position,
                int32_t code = TEXSOLVE_DIAGNOSTIC_UNEXPECTED_TOKEN
            );
            void fail(
                std::string message,
                std::size_t position,
                int32_t code = TEXSOLVE_DIAGNOSTIC_UNEXPECTED_TOKEN
            );
            void fail_range(
                std::string message,
                std::size_t begin,
                std::size_t end,
                int32_t code = TEXSOLVE_DIAGNOSTIC_UNEXPECTED_TOKEN
            );

            class DepthGuard {
                public:
                    explicit DepthGuard(Parser & parser) : parser_(parser) {
                        ++parser_.depth_;
                    }
                    ~DepthGuard() {
                        --parser_.depth_;
                    }
                    DepthGuard(const DepthGuard &) = delete;
                    DepthGuard & operator=(const DepthGuard &) = delete;
                    bool exceeded() const {
                        return parser_.depth_ > parser_.max_depth_;
                    }

                private:
                    Parser & parser_;
            };

            std::string_view input_;
            uint32_t max_depth_;
            uint32_t max_nodes_;
            std::size_t offset_;
            std::size_t pos_ = 0;
            uint32_t depth_ = 0;
            uint32_t node_count_ = 0;
            bool error_ = false;
            std::string message_;
            std::size_t error_pos_ = 0;
            std::size_t error_end_ = 0;
            int32_t diagnostic_code_ = TEXSOLVE_DIAGNOSTIC_UNEXPECTED_TOKEN;
            bool allow_ode_clause_ = false;
            bool limit_target_ = false;
    };

} // namespace texsolve::parser
