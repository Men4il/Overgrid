#include "core/json.hpp"
#include "core/types.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace overgrid {

namespace {

class Parser {
public:
    explicit Parser(std::string_view src) : s_(src) {}

    std::optional<JsonValue> parse() {
        skip_ws();
        // Skip UTF-8 BOM if present
        if (pos_ + 3 <= s_.size() &&
            static_cast<unsigned char>(s_[pos_]) == 0xEF &&
            static_cast<unsigned char>(s_[pos_ + 1]) == 0xBB &&
            static_cast<unsigned char>(s_[pos_ + 2]) == 0xBF) {
            pos_ += 3;
            skip_ws();
        }
        auto val = parse_value();
        if (!val) return std::nullopt;
        skip_ws();
        if (pos_ != s_.size()) return std::nullopt;
        return val;
    }

private:
    std::string_view s_;
    size_t pos_ = 0;

    void skip_ws() {
        while (pos_ < s_.size()) {
            char c = s_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++pos_;
            else break;
        }
    }

    bool consume(char expected) {
        if (pos_ < s_.size() && s_[pos_] == expected) {
            ++pos_;
            return true;
        }
        return false;
    }

    std::optional<JsonValue> parse_value() {
        skip_ws();
        if (pos_ >= s_.size()) return std::nullopt;
        char c = s_[pos_];
        if (c == '{') return parse_object();
        if (c == '[') return parse_array();
        if (c == '"') {
            auto str = parse_string();
            if (!str) return std::nullopt;
            return JsonValue(std::move(*str));
        }
        if (c == 't') return parse_literal("true", JsonValue(true));
        if (c == 'f') return parse_literal("false", JsonValue(false));
        if (c == 'n') return parse_literal("null", JsonValue(nullptr));
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number();
        return std::nullopt;
    }

    std::optional<JsonValue> parse_literal(std::string_view lit, JsonValue val) {
        if (s_.substr(pos_, lit.size()) == lit) {
            pos_ += lit.size();
            return val;
        }
        return std::nullopt;
    }

    static void append_utf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7F) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0x10FFFF) {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool read_hex4(uint32_t& out) {
        if (pos_ + 4 > s_.size()) return false;
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s_[pos_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(10 + c - 'A');
            else return false;
        }
        out = v;
        return true;
    }

    std::optional<std::string> parse_string() {
        if (!consume('"')) return std::nullopt;
        std::string out;
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return out;
            if (c == '\\') {
                if (pos_ >= s_.size()) return std::nullopt;
                char esc = s_[pos_++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        uint32_t cp = 0;
                        if (!read_hex4(cp)) return std::nullopt;
                        if (cp >= 0xD800 && cp <= 0xDBFF && pos_ + 2 <= s_.size() &&
                            s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                            pos_ += 2;
                            uint32_t low = 0;
                            if (!read_hex4(low)) return std::nullopt;
                            if (low >= 0xDC00 && low <= 0xDFFF) {
                                cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                            }
                        }
                        append_utf8(out, cp);
                        break;
                    }
                    default: return std::nullopt;
                }
            } else {
                out.push_back(c);
            }
        }
        return std::nullopt;
    }

    std::optional<JsonValue> parse_number() {
        size_t start = pos_;
        if (s_[pos_] == '-') ++pos_;
        if (pos_ >= s_.size()) return std::nullopt;
        if (s_[pos_] == '0') {
            ++pos_;
        } else if (s_[pos_] >= '1' && s_[pos_] <= '9') {
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        } else {
            return std::nullopt;
        }
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') return std::nullopt;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') return std::nullopt;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        std::string tmp(s_.substr(start, pos_ - start));
        char* end = nullptr;
        double d = std::strtod(tmp.c_str(), &end);
        if (!end || *end != '\0') return std::nullopt;
        return JsonValue(d);
    }

    std::optional<JsonValue> parse_array() {
        consume('[');
        JsonValue::Array arr;
        skip_ws();
        if (consume(']')) return JsonValue(std::move(arr));
        while (true) {
            auto v = parse_value();
            if (!v) return std::nullopt;
            arr.push_back(std::move(*v));
            skip_ws();
            if (consume(']')) break;
            if (!consume(',')) return std::nullopt;
        }
        return JsonValue(std::move(arr));
    }

    std::optional<JsonValue> parse_object() {
        consume('{');
        JsonValue::Object obj;
        skip_ws();
        if (consume('}')) return JsonValue(std::move(obj));
        while (true) {
            skip_ws();
            auto key = parse_string();
            if (!key) return std::nullopt;
            skip_ws();
            if (!consume(':')) return std::nullopt;
            auto val = parse_value();
            if (!val) return std::nullopt;
            obj[std::move(*key)] = std::move(*val);
            skip_ws();
            if (consume('}')) break;
            if (!consume(',')) return std::nullopt;
        }
        return JsonValue(std::move(obj));
    }
};

void escape_json_string(std::string& out, std::string_view s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[7];
                    snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

void dump_impl(const JsonValue& v, std::string& out, bool pretty, int indent_step, int depth) {
    if (v.is_null()) {
        out += "null";
    } else if (v.is_bool()) {
        out += v.as_bool() ? "true" : "false";
    } else if (v.is_number()) {
        double d = v.as_double();
        if (std::isnan(d) || std::isinf(d)) {
            out += "0";
        } else if (std::floor(d) == d && std::fabs(d) < 9007199254740992.0) {
            char buf[32];
            snprintf(buf, sizeof(buf), "%.0f", d);
            out += buf;
        } else {
            char buf[64];
            snprintf(buf, sizeof(buf), "%.15g", d);
            out += buf;
        }
    } else if (v.is_string()) {
        escape_json_string(out, v.as_string());
    } else if (v.is_array()) {
        const auto& arr = v.as_array();
        if (arr.empty()) {
            out += "[]";
            return;
        }
        out.push_back('[');
        for (size_t i = 0; i < arr.size(); ++i) {
            if (i > 0) out.push_back(',');
            if (pretty) {
                out.push_back('\n');
                out.append(static_cast<size_t>((depth + 1) * indent_step), ' ');
            }
            dump_impl(arr[i], out, pretty, indent_step, depth + 1);
        }
        if (pretty) {
            out.push_back('\n');
            out.append(static_cast<size_t>(depth * indent_step), ' ');
        }
        out.push_back(']');
    } else if (v.is_object()) {
        const auto& obj = v.as_object();
        if (obj.empty()) {
            out += "{}";
            return;
        }
        out.push_back('{');
        bool first = true;
        for (const auto& [k, val] : obj) {
            if (!first) out.push_back(',');
            first = false;
            if (pretty) {
                out.push_back('\n');
                out.append(static_cast<size_t>((depth + 1) * indent_step), ' ');
            }
            escape_json_string(out, k);
            out += pretty ? ": " : ":";
            dump_impl(val, out, pretty, indent_step, depth + 1);
        }
        if (pretty) {
            out.push_back('\n');
            out.append(static_cast<size_t>(depth * indent_step), ' ');
        }
        out.push_back('}');
    }
}

} // namespace

const JsonValue* JsonValue::find_ci(std::string_view key) const {
    if (!is_object()) return nullptr;
    const auto& obj = std::get<Object>(data_);
    if (auto it = obj.find(key); it != obj.end()) return &it->second;
    std::string low = to_lower_ascii(key);
    for (const auto& [k, v] : obj) {
        if (to_lower_ascii(k) == low) return &v;
    }
    return nullptr;
}

std::optional<JsonValue> JsonValue::parse(std::string_view text) {
    Parser p(text);
    return p.parse();
}

std::string JsonValue::dump(bool pretty, int indent_step) const {
    std::string out;
    out.reserve(512);
    dump_impl(*this, out, pretty, indent_step, 0);
    return out;
}

} // namespace overgrid
