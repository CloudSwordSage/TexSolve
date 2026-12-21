#include "texsolve/mcp/tools/argument_reader.hpp"

#include <array>
#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace texsolve::mcp::tools {

    namespace {
        bool integer_value(const Json & value, std::int64_t & out) {
            if (!value.is_number())
                return false;
            const std::string & text = value.number_text();
            if (text.empty() || text.find_first_of(".eE") != std::string::npos)
                return false;
            const auto parsed =
                std::from_chars(text.data(), text.data() + text.size(), out);
            return parsed.ec == std::errc{} &&
                   parsed.ptr == text.data() + text.size();
        }

        bool valid_name(std::string_view name) {
            if (name.empty() || name.size() > kMaxIdentifierLength)
                return false;
            if (!(name.front() >= 'A' && name.front() <= 'Z') &&
                !(name.front() >= 'a' && name.front() <= 'z') &&
                name.front() != '_') {
                return false;
            }
            for (const char character : name) {
                const bool allowed = (character >= 'A' && character <= 'Z') ||
                                     (character >= 'a' && character <= 'z') ||
                                     (character >= '0' && character <= '9') ||
                                     character == '_';
                if (!allowed)
                    return false;
            }
            return true;
        }
    } // namespace

    bool ArgumentReader::read_string(
        std::string_view key,
        bool required,
        std::string & out
    ) {
        const Json * value = arguments_.find(key);
        if (value == nullptr) {
            if (required)
                error_ = "missing required argument: " + std::string(key);
            return !required;
        }
        if (!value->is_string()) {
            error_ = "argument '" + std::string(key) + "' must be a string";
            return false;
        }
        if (value->as_string().size() > kMaxExpressionBytes) {
            error_ = "argument '" + std::string(key) + "' exceeds " +
                     std::to_string(kMaxExpressionBytes) + " UTF-8 bytes";
            return false;
        }
        out = value->as_string();
        return true;
    }

    bool ArgumentReader::read_uint(
        std::string_view key,
        NumericRange range,
        std::uint32_t & out
    ) {
        const Json * value = arguments_.find(key);
        if (value == nullptr)
            return true;
        std::int64_t parsed = 0;
        if (!integer_value(*value, parsed)) {
            error_ = "argument '" + std::string(key) + "' must be an integer";
            return false;
        }
        if (parsed < static_cast<std::int64_t>(range.minimum) ||
            parsed > static_cast<std::int64_t>(range.maximum)) {
            error_ = "argument '" + std::string(key) + "' must be between " +
                     std::to_string(range.minimum) + " and " +
                     std::to_string(range.maximum);
            return false;
        }
        out = static_cast<std::uint32_t>(parsed);
        return true;
    }

    bool ArgumentReader::read_binding_value(
        const Json & value,
        std::string_view key,
        std::string & out
    ) {
        if (!value.is_string()) {
            error_ = "binding '" + std::string(key) + "' must be a string";
            return false;
        }
        if (value.as_string().empty()) {
            error_ = "binding '" + std::string(key) + "' must not be empty";
            return false;
        }
        if (value.as_string().size() > kMaxBindingValueBytes) {
            error_ = "binding '" + std::string(key) + "' exceeds " +
                     std::to_string(kMaxBindingValueBytes) + " UTF-8 bytes";
            return false;
        }
        out = value.as_string();
        return true;
    }

    bool ArgumentReader::read_binding_entry(
        const Json & value,
        const std::string & name,
        BindingStorage & binding
    ) {
        if (value.is_string())
            return read_binding_value(value, name, binding.value);
        if (value.is_object())
            return read_binding_object(value, name, binding);
        error_ = "binding '" + name + "' must be a string or an object";
        return false;
    }

    bool ArgumentReader::read_binding_object(
        const Json & value,
        const std::string & name,
        BindingStorage & binding
    ) {
        for (const auto & member : value.members()) {
            if (member.first != "value" && member.first != "lower" &&
                member.first != "upper") {
                error_ = "unknown binding field '" + member.first +
                         "' for binding '" + name + "'";
                return false;
            }
        }
        const Json * item_value = value.find("value");
        if (item_value == nullptr) {
            error_ = "binding '" + name + "' must provide a value";
            return false;
        }
        if (!read_binding_value(*item_value, name, binding.value))
            return false;
        if (const Json * lower = value.find("lower"); lower != nullptr) {
            if (!read_binding_value(*lower, name + ".lower", binding.lower))
                return false;
        }
        if (const Json * upper = value.find("upper"); upper != nullptr) {
            if (!read_binding_value(*upper, name + ".upper", binding.upper))
                return false;
        }
        return true;
    }

    bool ArgumentReader::read_bindings(
        std::vector<BindingStorage> & out,
        bool required
    ) {
        const Json * value = arguments_.find("bindings");
        if (value == nullptr) {
            if (required)
                error_ = "missing required argument: bindings";
            return !required;
        }
        if (!value->is_object()) {
            error_ = "argument 'bindings' must be an object";
            return false;
        }
        if (value->members().size() > kMaxBindings) {
            error_ = "at most " + std::to_string(kMaxBindings) +
                     " bindings are supported";
            return false;
        }
        for (const auto & member : value->members()) {
            if (!valid_name(member.first)) {
                error_ = "invalid binding name: " + member.first;
                return false;
            }
            BindingStorage binding;
            binding.name = member.first;
            if (!read_binding_entry(member.second, member.first, binding))
                return false;
            out.push_back(std::move(binding));
        }
        return true;
    }

    bool ArgumentReader::read_residuals(std::vector<std::string> & out) {
        const Json * value = arguments_.find("residuals");
        if (value == nullptr)
            return true;
        if (!value->is_array()) {
            error_ = "argument 'residuals' must be an array of strings";
            return false;
        }
        if (value->items().empty() || value->items().size() > kMaxResiduals) {
            error_ = "argument 'residuals' must contain between 1 and " +
                     std::to_string(kMaxResiduals) + " entries";
            return false;
        }
        for (const auto & item : value->items()) {
            if (!item.is_string() || item.as_string().empty() ||
                item.as_string().size() > kMaxBindingValueBytes) {
                error_ =
                    "each residual must be a non-empty string of at most " +
                    std::to_string(kMaxBindingValueBytes) + " UTF-8 bytes";
                return false;
            }
            out.push_back(item.as_string());
        }
        return true;
    }

    bool check_unknown_arguments(
        const Json & arguments,
        const Json & schema,
        std::string & error
    ) {
        const Json * properties = schema.find("properties");
        if (properties == nullptr || !properties->is_object())
            return true;
        for (const auto & member : arguments.members()) {
            if (properties->find(member.first) == nullptr) {
                error = "unknown argument: " + member.first;
                return false;
            }
        }
        return true;
    }

} // namespace texsolve::mcp::tools
