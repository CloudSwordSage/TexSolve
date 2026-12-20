#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace texsolve::mcp {

    /**
     * Minimal JSON value used by the MCP stdio protocol layer.
     *
     * The representation keeps object members in insertion order and preserves
     * the original spelling of parsed numbers, so JSON-RPC request ids
     * round-trip without losing precision. Values are not synchronized; the
     * server uses one instance per message on a single thread.
     */
    class Json {
        public:
            enum class Type { Null, Boolean, Number, String, Array, Object };

            using Array = std::vector<Json>;
            using Object = std::vector<std::pair<std::string, Json>>;

            Json() = default;
            Json(std::nullptr_t) : type_(Type::Null) {
            }
            Json(bool value) : type_(Type::Boolean), boolean_(value) {
            }
            Json(int value)
                : type_(Type::Number), number_(static_cast<double>(value)),
                  number_text_(std::to_string(value)) {
            }
            Json(std::int64_t value)
                : type_(Type::Number), number_(static_cast<double>(value)),
                  number_text_(std::to_string(value)) {
            }
            Json(std::uint64_t value)
                : type_(Type::Number), number_(static_cast<double>(value)),
                  number_text_(std::to_string(value)) {
            }
            Json(double value);
            Json(const char * value)
                : type_(Type::String), text_(value == nullptr ? "" : value) {
            }
            Json(std::string value)
                : type_(Type::String), text_(std::move(value)) {
            }
            Json(std::string_view value) : type_(Type::String), text_(value) {
            }

            static Json array();
            static Json object();

            /** Build a number that keeps an explicit JSON spelling for
             * serialization. */
            static Json number_with_text(double value, std::string text);

            Type type() const {
                return type_;
            }
            bool is_null() const {
                return type_ == Type::Null;
            }
            bool is_boolean() const {
                return type_ == Type::Boolean;
            }
            bool is_number() const {
                return type_ == Type::Number;
            }
            bool is_string() const {
                return type_ == Type::String;
            }
            bool is_array() const {
                return type_ == Type::Array;
            }
            bool is_object() const {
                return type_ == Type::Object;
            }

            bool as_boolean() const {
                return boolean_;
            }
            double as_number() const {
                return number_;
            }
            const std::string & as_string() const {
                return text_;
            }
            const std::string & number_text() const {
                return number_text_;
            }
            const Array & items() const {
                return array_;
            }
            const Object & members() const {
                return object_;
            }

            /** Return the member named key, or nullptr when this is not an
             * object or the key is absent. */
            const Json * find(std::string_view key) const;
            Json * find(std::string_view key);

            /** Insert or replace an object member, keeping the position of an
             * existing key. */
            Json & set(std::string key, Json value);

            /** Append one array element. */
            void push(Json value);

            std::size_t size() const;

        private:
            Type type_ = Type::Null;
            bool boolean_ = false;
            double number_ = 0.0;
            std::string number_text_;
            std::string text_;
            Array array_;
            Object object_;
    };

    struct JsonParseError {
            std::size_t offset = 0;
            std::string message;
    };

    struct JsonParseResult {
            bool ok = false;
            Json value;
            JsonParseError error;
    };

    /**
     * Parse one complete JSON text.
     *
     * The input must be valid UTF-8. Strings are decoded (including surrogate
     * pairs), duplicate object keys are rejected, and nesting depth, node count
     * and string size are bounded to keep malformed input from exhausting
     * memory.
     */
    JsonParseResult parse_json(
        std::string_view input,
        std::size_t max_depth = 64,
        std::size_t max_nodes = 200000,
        std::size_t max_string_bytes = 1U << 20
    );

    /** Serialize a value as UTF-8 JSON without embedded newlines. */
    std::string dump_json(const Json & value);

    /** Return true when text is well-formed UTF-8 without surrogate code
     * points. */
    bool valid_utf8(std::string_view text);

} // namespace texsolve::mcp
