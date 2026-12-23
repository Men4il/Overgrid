#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace overgrid {

class JsonValue {
public:
    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue, std::less<>>;
    using Storage = std::variant<std::nullptr_t, bool, double, std::string, Array, Object>;

    JsonValue() : data_(nullptr) {}
    JsonValue(std::nullptr_t) : data_(nullptr) {}
    JsonValue(bool b) : data_(b) {}
    JsonValue(int i) : data_(static_cast<double>(i)) {}
    JsonValue(uint32_t u) : data_(static_cast<double>(u)) {}
    JsonValue(int64_t i) : data_(static_cast<double>(i)) {}
    JsonValue(double d) : data_(d) {}
    JsonValue(const char* s) : data_(std::string(s ? s : "")) {}
    JsonValue(std::string s) : data_(std::move(s)) {}
    JsonValue(Array a) : data_(std::move(a)) {}
    JsonValue(Object o) : data_(std::move(o)) {}

    bool is_null() const { return std::holds_alternative<std::nullptr_t>(data_); }
    bool is_bool() const { return std::holds_alternative<bool>(data_); }
    bool is_number() const { return std::holds_alternative<double>(data_); }
    bool is_string() const { return std::holds_alternative<std::string>(data_); }
    bool is_array() const { return std::holds_alternative<Array>(data_); }
    bool is_object() const { return std::holds_alternative<Object>(data_); }

    bool as_bool(bool def = false) const { return is_bool() ? std::get<bool>(data_) : def; }
    double as_double(double def = 0.0) const { return is_number() ? std::get<double>(data_) : def; }
    int as_int(int def = 0) const { return is_number() ? static_cast<int>(std::get<double>(data_)) : def; }
    uint32_t as_uint(uint32_t def = 0) const { return is_number() ? static_cast<uint32_t>(std::get<double>(data_)) : def; }
    const std::string& as_string() const {
        static const std::string empty;
        return is_string() ? std::get<std::string>(data_) : empty;
    }
    const Array& as_array() const {
        static const Array empty;
        return is_array() ? std::get<Array>(data_) : empty;
    }
    Array& as_array_mut() {
        if (!is_array()) data_ = Array{};
        return std::get<Array>(data_);
    }
    const Object& as_object() const {
        static const Object empty;
        return is_object() ? std::get<Object>(data_) : empty;
    }
    Object& as_object_mut() {
        if (!is_object()) data_ = Object{};
        return std::get<Object>(data_);
    }

    // Case-insensitive lookup (matches System.Text.Json PropertyNameCaseInsensitive = true)
    const JsonValue* find_ci(std::string_view key) const;
    JsonValue& operator[](const std::string& key) { return as_object_mut()[key]; }

    static std::optional<JsonValue> parse(std::string_view text);
    std::string dump(bool pretty = true, int indent_step = 2) const;

private:
    Storage data_;
};

} // namespace overgrid
