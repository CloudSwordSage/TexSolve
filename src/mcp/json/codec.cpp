#include "texsolve/mcp/json/codec.hpp"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>

namespace texsolve::mcp {
    namespace {

        constexpr char kHex[] = "0123456789abcdef";
        constexpr std::size_t kMaxObjectMembers = 1024;
        constexpr std::size_t kInitialDumpCapacity = 256;
        constexpr int kUnicodeEscapeDigits = 4;
        constexpr unsigned char kControlCharacterLimit = 0x20;
        constexpr std::uint32_t kHighSurrogateMin = 0xD800;
        constexpr std::uint32_t kHighSurrogateMax = 0xDBFF;
        constexpr std::uint32_t kLowSurrogateMin = 0xDC00;
        constexpr std::uint32_t kLowSurrogateMax = 0xDFFF;
        constexpr std::uint32_t kSupplementaryBase = 0x10000;

        bool is_digit(char character) {
            return character >= '0' && character <= '9';
        }

        int hex_value(char character) {
            if (character >= '0' && character <= '9')
                return character - '0';
            if (character >= 'a' && character <= 'f')
                return character - 'a' + 10;
            if (character >= 'A' && character <= 'F')
                return character - 'A' + 10;
            return -1;
        }

        void append_utf8(std::string & out, std::uint32_t code_point) {
            if (code_point <= 0x7F) {
                out.push_back(static_cast<char>(code_point));
            } else if (code_point <= 0x7FF) {
                out.push_back(static_cast<char>(0xC0 | (code_point >> 6)));
                out.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
            } else if (code_point <= 0xFFFF) {
                out.push_back(static_cast<char>(0xE0 | (code_point >> 12)));
                out.push_back(
                    static_cast<char>(0x80 | ((code_point >> 6) & 0x3F))
                );
                out.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
            } else {
                out.push_back(static_cast<char>(0xF0 | (code_point >> 18)));
                out.push_back(
                    static_cast<char>(0x80 | ((code_point >> 12) & 0x3F))
                );
                out.push_back(
                    static_cast<char>(0x80 | ((code_point >> 6) & 0x3F))
                );
                out.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
            }
        }

        void append_escaped(std::string & out, std::string_view text) {
            out.push_back('"');
            for (const char character : text) {
                switch (character) {
                    case '"':
                        out += "\\\"";
                        break;
                    case '\\':
                        out += "\\\\";
                        break;
                    case '\b':
                        out += "\\b";
                        break;
                    case '\f':
                        out += "\\f";
                        break;
                    case '\n':
                        out += "\\n";
                        break;
                    case '\r':
                        out += "\\r";
                        break;
                    case '\t':
                        out += "\\t";
                        break;
                    default:
                        if (static_cast<unsigned char>(character) <
                            kControlCharacterLimit) {
                            out += "\\u00";
                            out.push_back(
                                kHex
                                    [(static_cast<unsigned char>(character) >>
                                      4) &
                                     0x0F]
                            );
                            out.push_back(
                                kHex
                                    [static_cast<unsigned char>(character) &
                                     0x0F]
                            );
                        } else {
                            out.push_back(character);
                        }
                        break;
                }
            }
            out.push_back('"');
        }

        class Parser {
            public:
                Parser(
                    std::string_view input,
                    std::size_t max_depth,
                    std::size_t max_nodes,
                    std::size_t max_string_bytes
                )
                    : input_(input), max_depth_(max_depth),
                      max_nodes_(max_nodes),
                      max_string_bytes_(max_string_bytes) {
                }

                JsonParseResult run() {
                    JsonParseResult result;
                    if (!valid_utf8(input_)) {
                        return fail(result, 0, "input is not valid UTF-8");
                    }
                    Json value;
                    if (!parse_value(value, 0)) {
                        result.ok = false;
                        result.error = {position_, error_};
                        return result;
                    }
                    skip_whitespace();
                    if (position_ != input_.size()) {
                        return fail(
                            result,
                            position_,
                            "trailing characters after JSON value"
                        );
                    }
                    result.ok = true;
                    result.value = std::move(value);
                    return result;
                }

            private:
                JsonParseResult fail(
                    JsonParseResult & result,
                    std::size_t offset,
                    std::string message
                ) const {
                    result.ok = false;
                    result.error = {offset, std::move(message)};
                    return result;
                }

                bool error(std::size_t offset, std::string message) {
                    if (error_.empty()) {
                        position_ = offset;
                        error_ = std::move(message);
                    }
                    return false;
                }

                void skip_whitespace() {
                    while (position_ < input_.size()) {
                        const char character = input_[position_];
                        if (character != ' ' && character != '\t' &&
                            character != '\r' && character != '\n')
                            break;
                        ++position_;
                    }
                }

                bool consume(char expected) {
                    if (position_ < input_.size() &&
                        input_[position_] == expected) {
                        ++position_;
                        return true;
                    }
                    return false;
                }

                bool consume_literal(std::string_view literal) {
                    if (input_.substr(position_, literal.size()) != literal)
                        return false;
                    position_ += literal.size();
                    return true;
                }

                bool count_node() {
                    if (++nodes_ > max_nodes_)
                        return error(
                            position_,
                            "maximum JSON node count exceeded"
                        );
                    return true;
                }

                bool parse_value(Json & out, std::size_t depth) {
                    if (depth > max_depth_)
                        return error(
                            position_,
                            "maximum JSON nesting depth exceeded"
                        );
                    if (!count_node())
                        return false;
                    skip_whitespace();
                    if (position_ >= input_.size())
                        return error(position_, "unexpected end of JSON input");
                    const char character = input_[position_];
                    switch (character) {
                        case 'n':
                            if (!consume_literal("null"))
                                return error(
                                    position_,
                                    "invalid literal, expected null"
                                );
                            out = Json(nullptr);
                            return true;
                        case 't':
                            if (!consume_literal("true"))
                                return error(
                                    position_,
                                    "invalid literal, expected true"
                                );
                            out = Json(true);
                            return true;
                        case 'f':
                            if (!consume_literal("false"))
                                return error(
                                    position_,
                                    "invalid literal, expected false"
                                );
                            out = Json(false);
                            return true;
                        case '"': {
                            std::string text;
                            if (!parse_string(text))
                                return false;
                            out = Json(std::move(text));
                            return true;
                        }
                        case '[':
                            return parse_array(out, depth);
                        case '{':
                            return parse_object(out, depth);
                        default:
                            return parse_number(out);
                    }
                }

                bool parse_array(Json & out, std::size_t depth) {
                    ++position_; // '['
                    out = Json::array();
                    skip_whitespace();
                    if (consume(']'))
                        return true;
                    for (;;) {
                        Json element;
                        if (!parse_value(element, depth + 1))
                            return false;
                        out.push(std::move(element));
                        skip_whitespace();
                        if (consume(']'))
                            return true;
                        if (!consume(','))
                            return error(
                                position_,
                                "expected ',' or ']' in JSON array"
                            );
                        skip_whitespace();
                    }
                }

                bool parse_object(Json & out, std::size_t depth) {
                    ++position_; // '{'
                    out = Json::object();
                    skip_whitespace();
                    if (consume('}'))
                        return true;
                    for (;;) {
                        skip_whitespace();
                        if (position_ >= input_.size() ||
                            input_[position_] != '"') {
                            return error(
                                position_,
                                "expected string key in JSON object"
                            );
                        }
                        if (out.size() >= kMaxObjectMembers) {
                            return error(
                                position_,
                                "maximum JSON object member count exceeded"
                            );
                        }
                        std::string key;
                        if (!parse_string(key))
                            return false;
                        skip_whitespace();
                        if (!consume(':'))
                            return error(
                                position_,
                                "expected ':' after JSON object key"
                            );
                        Json value;
                        if (!parse_value(value, depth + 1))
                            return false;
                        if (out.find(key) != nullptr)
                            return error(
                                position_,
                                "duplicate JSON object key"
                            );
                        out.set(std::move(key), std::move(value));
                        skip_whitespace();
                        if (consume('}'))
                            return true;
                        if (!consume(','))
                            return error(
                                position_,
                                "expected ',' or '}' in JSON object"
                            );
                        skip_whitespace();
                    }
                }

                bool parse_hex4(std::uint32_t & value) {
                    if (position_ + kUnicodeEscapeDigits > input_.size())
                        return error(position_, "incomplete \\u escape");
                    value = 0;
                    for (int index = 0; index < kUnicodeEscapeDigits; ++index) {
                        const int digit = hex_value(
                            input_[position_ + static_cast<std::size_t>(index)]
                        );
                        if (digit < 0)
                            return error(
                                position_,
                                "invalid hexadecimal digit in \\u escape"
                            );
                        value =
                            (value << 4) | static_cast<std::uint32_t>(digit);
                    }
                    position_ += kUnicodeEscapeDigits;
                    return true;
                }

                bool parse_unicode_escape(std::string & out) {
                    std::uint32_t code_point = 0;
                    if (!parse_hex4(code_point))
                        return false;
                    if (code_point >= kHighSurrogateMin &&
                        code_point <= kHighSurrogateMax) {
                        if (position_ + 2 > input_.size() ||
                            input_[position_] != '\\' ||
                            input_[position_ + 1] != 'u') {
                            return error(
                                position_,
                                "high surrogate without a following low "
                                "surrogate"
                            );
                        }
                        position_ += 2;
                        std::uint32_t low = 0;
                        if (!parse_hex4(low))
                            return false;
                        if (low < kLowSurrogateMin || low > kLowSurrogateMax) {
                            return error(
                                position_,
                                "high surrogate without a following low "
                                "surrogate"
                            );
                        }
                        code_point = kSupplementaryBase +
                                     ((code_point - kHighSurrogateMin) << 10) +
                                     (low - kLowSurrogateMin);
                    } else if (
                        code_point >= kLowSurrogateMin &&
                        code_point <= kLowSurrogateMax
                    ) {
                        return error(
                            position_,
                            "lone low surrogate in \\u escape"
                        );
                    }
                    append_utf8(out, code_point);
                    return true;
                }

                bool parse_escape(std::string & out) {
                    const char escape = input_[position_++];
                    switch (escape) {
                        case '"':
                            out.push_back('"');
                            return true;
                        case '\\':
                            out.push_back('\\');
                            return true;
                        case '/':
                            out.push_back('/');
                            return true;
                        case 'b':
                            out.push_back('\b');
                            return true;
                        case 'f':
                            out.push_back('\f');
                            return true;
                        case 'n':
                            out.push_back('\n');
                            return true;
                        case 'r':
                            out.push_back('\r');
                            return true;
                        case 't':
                            out.push_back('\t');
                            return true;
                        case 'u':
                            return parse_unicode_escape(out);
                        default:
                            return error(
                                position_ - 1,
                                "invalid escape sequence in JSON string"
                            );
                    }
                }

                bool parse_string(std::string & out) {
                    ++position_; // opening quote
                    out.clear();
                    for (;;) {
                        if (position_ >= input_.size())
                            return error(position_, "unterminated JSON string");
                        const char character = input_[position_++];
                        if (character == '"')
                            return true;
                        if (static_cast<unsigned char>(character) <
                            kControlCharacterLimit) {
                            return error(
                                position_ - 1,
                                "unescaped control character in JSON string"
                            );
                        }
                        if (character != '\\') {
                            out.push_back(character);
                            if (out.size() > max_string_bytes_) {
                                return error(
                                    position_,
                                    "JSON string exceeds the configured size "
                                    "limit"
                                );
                            }
                            continue;
                        }
                        if (position_ >= input_.size())
                            return error(
                                position_,
                                "unterminated escape sequence"
                            );
                        if (!parse_escape(out))
                            return false;
                        if (out.size() > max_string_bytes_) {
                            return error(
                                position_,
                                "JSON string exceeds the configured size limit"
                            );
                        }
                    }
                }

                bool parse_integer_digits() {
                    if (position_ >= input_.size())
                        return error(position_, "invalid JSON number");
                    if (input_[position_] == '0') {
                        ++position_;
                        return true;
                    }
                    if (!is_digit(input_[position_]))
                        return error(
                            position_,
                            "unexpected character at start of JSON value"
                        );
                    while (position_ < input_.size() &&
                           is_digit(input_[position_]))
                        ++position_;
                    return true;
                }

                bool parse_fraction_digits() {
                    ++position_;
                    if (position_ >= input_.size() ||
                        !is_digit(input_[position_])) {
                        return error(
                            position_,
                            "JSON number requires digits after the decimal "
                            "point"
                        );
                    }
                    while (position_ < input_.size() &&
                           is_digit(input_[position_]))
                        ++position_;
                    return true;
                }

                bool parse_exponent_digits() {
                    ++position_;
                    if (position_ < input_.size() &&
                        (input_[position_] == '+' ||
                         input_[position_] == '-')) {
                        ++position_;
                    }
                    if (position_ >= input_.size() ||
                        !is_digit(input_[position_])) {
                        return error(
                            position_,
                            "JSON number requires an exponent digit"
                        );
                    }
                    while (position_ < input_.size() &&
                           is_digit(input_[position_]))
                        ++position_;
                    return true;
                }

                bool parse_number(Json & out) {
                    const std::size_t start = position_;
                    if (position_ < input_.size() && input_[position_] == '-')
                        ++position_;
                    if (!parse_integer_digits())
                        return false;
                    if (position_ < input_.size() && input_[position_] == '.') {
                        if (!parse_fraction_digits())
                            return false;
                    }
                    if (position_ < input_.size() &&
                        (input_[position_] == 'e' ||
                         input_[position_] == 'E')) {
                        if (!parse_exponent_digits())
                            return false;
                    }
                    const std::string_view raw =
                        input_.substr(start, position_ - start);
                    double value = 0.0;
                    const auto parsed = std::from_chars(
                        raw.data(),
                        raw.data() + raw.size(),
                        value
                    );
                    if (parsed.ec != std::errc{} ||
                        parsed.ptr != raw.data() + raw.size()) {
                        return error(
                            start,
                            "JSON number is out of the supported range"
                        );
                    }
                    // Preserve the original token so large integer ids survive
                    // a round trip.
                    out = Json::number_with_text(value, std::string(raw));
                    return true;
                }

                std::string_view input_;
                std::size_t position_ = 0;
                std::size_t max_depth_;
                std::size_t max_nodes_;
                std::size_t max_string_bytes_;
                std::size_t nodes_ = 0;
                std::string error_;
        };

    } // namespace

    Json::Json(double value) : type_(Type::Number), number_(value) {
        char buffer[64] = {};
        const auto converted =
            std::to_chars(buffer, buffer + sizeof(buffer), value);
        if (converted.ec == std::errc{}) {
            number_text_.assign(buffer, converted.ptr);
        } else {
            number_text_ = "0";
            number_ = 0.0;
        }
    }

    Json Json::array() {
        Json value;
        value.type_ = Type::Array;
        return value;
    }

    Json Json::object() {
        Json value;
        value.type_ = Type::Object;
        return value;
    }

    Json Json::number_with_text(double value, std::string text) {
        Json result;
        result.type_ = Type::Number;
        result.number_ = value;
        result.number_text_ = std::move(text);
        return result;
    }

    const Json * Json::find(std::string_view key) const {
        if (type_ != Type::Object)
            return nullptr;
        for (const auto & member : object_) {
            if (member.first == key)
                return &member.second;
        }
        return nullptr;
    }

    Json * Json::find(std::string_view key) {
        if (type_ != Type::Object)
            return nullptr;
        for (auto & member : object_) {
            if (member.first == key)
                return &member.second;
        }
        return nullptr;
    }

    Json & Json::set(std::string key, Json value) {
        for (auto & member : object_) {
            if (member.first == key) {
                member.second = std::move(value);
                return member.second;
            }
        }
        object_.emplace_back(std::move(key), std::move(value));
        return object_.back().second;
    }

    void Json::push(Json value) {
        array_.push_back(std::move(value));
    }

    std::size_t Json::size() const {
        if (type_ == Type::Array)
            return array_.size();
        if (type_ == Type::Object)
            return object_.size();
        return 1;
    }

    bool valid_utf8(std::string_view text) {
        std::size_t index = 0;
        while (index < text.size()) {
            const auto lead = static_cast<unsigned char>(text[index]);
            if (lead <= 0x7F) {
                ++index;
                continue;
            }
            std::size_t length = 0;
            std::uint32_t minimum = 0;
            if (lead >= 0xC2 && lead <= 0xDF) {
                length = 2;
                minimum = 0x80;
            } else if (lead >= 0xE0 && lead <= 0xEF) {
                length = 3;
                minimum = 0x800;
            } else if (lead >= 0xF0 && lead <= 0xF4) {
                length = 4;
                minimum = 0x10000;
            } else {
                return false;
            }
            if (index + length > text.size())
                return false;
            std::uint32_t code_point = lead & (0xFFu >> (length + 1));
            for (std::size_t offset = 1; offset < length; ++offset) {
                const auto continuation =
                    static_cast<unsigned char>(text[index + offset]);
                if ((continuation & 0xC0) != 0x80)
                    return false;
                code_point = (code_point << 6) | (continuation & 0x3Fu);
            }
            if (code_point < minimum || code_point > 0x10FFFF)
                return false;
            if (code_point >= 0xD800 && code_point <= 0xDFFF)
                return false;
            index += length;
        }
        return true;
    }

    JsonParseResult parse_json(
        std::string_view input,
        std::size_t max_depth,
        std::size_t max_nodes,
        std::size_t max_string_bytes
    ) {
        return Parser(input, max_depth, max_nodes, max_string_bytes).run();
    }

    namespace {

        void write_json_value(std::string & out, const Json & node);

        void write_json_array(std::string & out, const Json & node) {
            out.push_back('[');
            bool first = true;
            for (const auto & item : node.items()) {
                if (!first)
                    out.push_back(',');
                first = false;
                write_json_value(out, item);
            }
            out.push_back(']');
        }

        void write_json_object(std::string & out, const Json & node) {
            out.push_back('{');
            bool first = true;
            for (const auto & member : node.members()) {
                if (!first)
                    out.push_back(',');
                first = false;
                append_escaped(out, member.first);
                out.push_back(':');
                write_json_value(out, member.second);
            }
            out.push_back('}');
        }

        void write_json_value(std::string & out, const Json & node) {
            switch (node.type()) {
                case Json::Type::Null:
                    out += "null";
                    break;
                case Json::Type::Boolean:
                    out += node.as_boolean() ? "true" : "false";
                    break;
                case Json::Type::Number:
                    out +=
                        node.number_text().empty() ? "0" : node.number_text();
                    break;
                case Json::Type::String:
                    append_escaped(out, node.as_string());
                    break;
                case Json::Type::Array:
                    write_json_array(out, node);
                    break;
                case Json::Type::Object:
                    write_json_object(out, node);
                    break;
            }
        }

    } // namespace

    std::string dump_json(const Json & value) {
        std::string out;
        out.reserve(kInitialDumpCapacity);
        write_json_value(out, value);
        return out;
    }

} // namespace texsolve::mcp
