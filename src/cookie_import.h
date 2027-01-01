// cookie_import.h - Netscape cookies.txt + JSON cookie/localStorage importer.
// Sensitive values are parsed in memory and are never logged by this module.
#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace padre {

struct CookieRecord {
    std::string name;
    std::string value;
    std::string domain;
    std::string path = "/";
    bool secure = false;
    bool httpOnly = false;
    bool session = true;
    double expirationDate = 0.0;
    std::string sameSite = "lax";
};

struct LocalStorageRecord {
    std::string key;
    std::string value;
};

namespace cookie_detail {

struct JsonValue {
    enum class Type { Null, Boolean, Number, String, Array, Object } type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string string;
    std::vector<JsonValue> array;
    std::map<std::string, JsonValue> object;
};

inline void AppendUtf8(std::string& out, unsigned int cp) {
    if (cp <= 0x7F) out.push_back(static_cast<char>(cp));
    else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

class JsonParser {
public:
    explicit JsonParser(const std::string& input) : input_(input) {}

    bool Parse(JsonValue& value) {
        SkipWs();
        if (!ParseValue(value, 0)) return false;
        SkipWs();
        return pos_ == input_.size();
    }

private:
    const std::string& input_;
    size_t pos_ = 0;

    void SkipWs() {
        while (pos_ < input_.size() &&
               (input_[pos_] == ' ' || input_[pos_] == '\t' ||
                input_[pos_] == '\r' || input_[pos_] == '\n')) ++pos_;
    }

    bool Consume(char c) {
        if (pos_ >= input_.size() || input_[pos_] != c) return false;
        ++pos_;
        return true;
    }

    bool ParseHex4(unsigned int& value) {
        if (pos_ + 4 > input_.size()) return false;
        value = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = input_[pos_++];
            value <<= 4;
            if (c >= '0' && c <= '9') value |= static_cast<unsigned int>(c - '0');
            else if (c >= 'a' && c <= 'f') value |= static_cast<unsigned int>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') value |= static_cast<unsigned int>(c - 'A' + 10);
            else return false;
        }
        return true;
    }

    bool ParseString(std::string& out) {
        if (!Consume('"')) return false;
        out.clear();
        while (pos_ < input_.size()) {
            const unsigned char c = static_cast<unsigned char>(input_[pos_++]);
            if (c == '"') return true;
            if (c < 0x20) return false;
            if (c != '\\') { out.push_back(static_cast<char>(c)); continue; }
            if (pos_ >= input_.size()) return false;
            const char esc = input_[pos_++];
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
                    unsigned int cp = 0;
                    if (!ParseHex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (pos_ + 2 > input_.size() || input_[pos_] != '\\' || input_[pos_ + 1] != 'u') return false;
                        pos_ += 2;
                        unsigned int low = 0;
                        if (!ParseHex4(low) || low < 0xDC00 || low > 0xDFFF) return false;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) return false;
                    AppendUtf8(out, cp);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }

    bool ParseNumber(double& out) {
        const size_t start = pos_;
        if (pos_ < input_.size() && input_[pos_] == '-') ++pos_;
        if (pos_ >= input_.size()) return false;
        if (input_[pos_] == '0') ++pos_;
        else {
            if (input_[pos_] < '1' || input_[pos_] > '9') return false;
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') ++pos_;
        }
        if (pos_ < input_.size() && input_[pos_] == '.') {
            ++pos_;
            const size_t digits = pos_;
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') ++pos_;
            if (pos_ == digits) return false;
        }
        if (pos_ < input_.size() && (input_[pos_] == 'e' || input_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < input_.size() && (input_[pos_] == '+' || input_[pos_] == '-')) ++pos_;
            const size_t digits = pos_;
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') ++pos_;
            if (pos_ == digits) return false;
        }
        const std::string token = input_.substr(start, pos_ - start);
        char* end = nullptr;
        out = std::strtod(token.c_str(), &end);
        return end == token.c_str() + token.size() && std::isfinite(out);
    }

    bool ParseValue(JsonValue& out, unsigned int depth) {
        if (depth > 64) return false;
        SkipWs();
        if (pos_ >= input_.size()) return false;
        const char c = input_[pos_];
        if (c == '"') {
            out.type = JsonValue::Type::String;
            return ParseString(out.string);
        }
        if (c == '{') {
            ++pos_;
            out.type = JsonValue::Type::Object;
            SkipWs();
            if (Consume('}')) return true;
            while (true) {
                SkipWs();
                std::string key;
                if (!ParseString(key)) return false;
                SkipWs();
                if (!Consume(':')) return false;
                JsonValue value;
                if (!ParseValue(value, depth + 1)) return false;
                out.object[std::move(key)] = std::move(value);
                SkipWs();
                if (Consume('}')) return true;
                if (!Consume(',')) return false;
            }
        }
        if (c == '[') {
            ++pos_;
            out.type = JsonValue::Type::Array;
            SkipWs();
            if (Consume(']')) return true;
            while (true) {
                JsonValue value;
                if (!ParseValue(value, depth + 1)) return false;
                out.array.push_back(std::move(value));
                SkipWs();
                if (Consume(']')) return true;
                if (!Consume(',')) return false;
            }
        }
        if (input_.compare(pos_, 4, "true") == 0) {
            pos_ += 4; out.type = JsonValue::Type::Boolean; out.boolean = true; return true;
        }
        if (input_.compare(pos_, 5, "false") == 0) {
            pos_ += 5; out.type = JsonValue::Type::Boolean; out.boolean = false; return true;
        }
        if (input_.compare(pos_, 4, "null") == 0) {
            pos_ += 4; out.type = JsonValue::Type::Null; return true;
        }
        out.type = JsonValue::Type::Number;
        return ParseNumber(out.number);
    }
};

inline const JsonValue* Get(const JsonValue& value, const char* key) {
    if (value.type != JsonValue::Type::Object) return nullptr;
    const auto it = value.object.find(key);
    return it == value.object.end() ? nullptr : &it->second;
}

inline std::string StringValue(const JsonValue* value, const std::string& fallback = {}) {
    if (!value) return fallback;
    if (value->type == JsonValue::Type::String) return value->string;
    if (value->type == JsonValue::Type::Number) return std::to_string(value->number);
    if (value->type == JsonValue::Type::Boolean) return value->boolean ? "true" : "false";
    return fallback;
}

inline bool BoolValue(const JsonValue* value, bool fallback = false) {
    if (!value) return fallback;
    if (value->type == JsonValue::Type::Boolean) return value->boolean;
    if (value->type == JsonValue::Type::Number) return value->number != 0.0;
    if (value->type == JsonValue::Type::String) {
        std::string s = value->string;
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s == "true" || s == "1" || s == "yes";
    }
    return fallback;
}

inline double NumberValue(const JsonValue* value, double fallback = 0.0) {
    if (!value) return fallback;
    if (value->type == JsonValue::Type::Number) return value->number;
    if (value->type == JsonValue::Type::String) {
        char* end = nullptr;
        const double n = std::strtod(value->string.c_str(), &end);
        if (end == value->string.c_str() + value->string.size() && std::isfinite(n)) return n;
    }
    return fallback;
}

inline std::string QuoteJson(const std::string& s) {
    std::string out = "\"";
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
                    const char hex[] = "0123456789abcdef";
                    out += "\\u00"; out.push_back(hex[c >> 4]); out.push_back(hex[c & 15]);
                } else out.push_back(static_cast<char>(c));
        }
    }
    out.push_back('"');
    return out;
}

inline std::string ToJson(const JsonValue& value) {
    switch (value.type) {
        case JsonValue::Type::Null: return "null";
        case JsonValue::Type::Boolean: return value.boolean ? "true" : "false";
        case JsonValue::Type::Number: return std::to_string(value.number);
        case JsonValue::Type::String: return QuoteJson(value.string);
        case JsonValue::Type::Array: {
            std::string out = "[";
            for (size_t i = 0; i < value.array.size(); ++i) { if (i) out += ','; out += ToJson(value.array[i]); }
            return out + ']';
        }
        case JsonValue::Type::Object: {
            std::string out = "{"; bool first = true;
            for (const auto& item : value.object) { if (!first) out += ','; first = false; out += QuoteJson(item.first) + ':' + ToJson(item.second); }
            return out + '}';
        }
    }
    return "null";
}

inline bool AddCookie(const JsonValue& item, std::vector<CookieRecord>& cookies) {
    if (item.type != JsonValue::Type::Object) return false;
    CookieRecord c;
    c.name = StringValue(Get(item, "name"));
    c.value = StringValue(Get(item, "value"));
    c.domain = StringValue(Get(item, "domain"));
    c.path = StringValue(Get(item, "path"), "/");
    c.secure = BoolValue(Get(item, "secure"));
    c.httpOnly = BoolValue(Get(item, "httpOnly"), BoolValue(Get(item, "httponly")));
    c.session = BoolValue(Get(item, "session"), true);
    c.expirationDate = NumberValue(Get(item, "expirationDate"), NumberValue(Get(item, "expires")));
    c.sameSite = StringValue(Get(item, "sameSite"), "lax");
    if (c.name.empty() || c.domain.empty() || c.path.empty()) return false;
    if (c.expirationDate > 0.0) c.session = false;
    cookies.push_back(std::move(c));
    return true;
}

} // namespace cookie_detail

inline bool ParseCookieImportJson(const std::string& text,
                                  std::vector<CookieRecord>& cookies,
                                  std::vector<LocalStorageRecord>* localStorage = nullptr) {
    cookies.clear();
    if (localStorage) localStorage->clear();
    cookie_detail::JsonValue root;
    cookie_detail::JsonParser parser(text);
    if (!parser.Parse(root)) return false;

    const cookie_detail::JsonValue* cookieArray = nullptr;
    if (root.type == cookie_detail::JsonValue::Type::Array) cookieArray = &root;
    else cookieArray = cookie_detail::Get(root, "cookies");
    if (cookieArray && cookieArray->type == cookie_detail::JsonValue::Type::Array) {
        for (const auto& item : cookieArray->array) cookie_detail::AddCookie(item, cookies);
    } else if (cookieArray) return false;

    const cookie_detail::JsonValue* storage = cookie_detail::Get(root, "localStorage");
    if (localStorage && storage && storage->type == cookie_detail::JsonValue::Type::Object) {
        for (const auto& item : storage->object) {
            const std::string value = item.second.type == cookie_detail::JsonValue::Type::String
                ? item.second.string : cookie_detail::ToJson(item.second);
            localStorage->push_back({item.first, value});
        }
    }
    return cookieArray != nullptr || (storage && storage->type == cookie_detail::JsonValue::Type::Object);
}

inline bool ParseNetscapeCookieText(const std::string& text,
                                    std::vector<CookieRecord>& cookies) {
    cookies.clear();
    size_t pos = 0;
    while (pos <= text.size()) {
        const size_t end = text.find('\n', pos);
        std::string line = text.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        bool httpOnly = false;
        if (line.rfind("#HttpOnly_", 0) == 0) { httpOnly = true; line.erase(0, 10); }
        else if (line.empty() || line[0] == '#') { if (end == std::string::npos) break; pos = end + 1; continue; }

        std::vector<std::string> fields;
        size_t fieldStart = 0;
        while (true) {
            const size_t tab = line.find('\t', fieldStart);
            fields.push_back(line.substr(fieldStart, tab == std::string::npos ? std::string::npos : tab - fieldStart));
            if (tab == std::string::npos) break;
            fieldStart = tab + 1;
        }
        if (fields.size() >= 7) {
            CookieRecord c;
            c.domain = fields[0];
            c.path = fields[2].empty() ? "/" : fields[2];
            c.secure = fields[3] == "TRUE" || fields[3] == "true";
            c.httpOnly = httpOnly;
            char* expEnd = nullptr;
            const double expires = std::strtod(fields[4].c_str(), &expEnd);
            c.expirationDate = (expEnd == fields[4].c_str() + fields[4].size()) ? expires : 0.0;
            c.session = c.expirationDate <= 0.0;
            c.name = fields[5];
            c.value = fields[6];
            if (!c.domain.empty() && !c.name.empty()) cookies.push_back(std::move(c));
        }
        if (end == std::string::npos) break;
        pos = end + 1;
    }
    return true;
}

inline bool ParseCookieImportText(const std::string& text,
                                  std::vector<CookieRecord>& cookies,
                                  std::vector<LocalStorageRecord>* localStorage = nullptr) {
    size_t first = 0;
    while (first < text.size() && std::isspace(static_cast<unsigned char>(text[first]))) ++first;
    if (first < text.size() && (text[first] == '{' || text[first] == '['))
        return ParseCookieImportJson(text, cookies, localStorage);
    if (localStorage) localStorage->clear();
    return ParseNetscapeCookieText(text, cookies);
}

// Session marker: names (never values) of the imported cookies, as ";a;b;".
inline std::string CookieNameList(const std::vector<CookieRecord>& cookies) {
    std::string list = ";";
    for (const auto& c : cookies) list += c.name + ";";
    return list;
}

inline bool ListHasCookie(const std::string& list, const std::string& name) {
    return !name.empty() && list.find(";" + name + ";") != std::string::npos;
}

} // namespace padre
