// json.h - minimal JSON value, parser and writer (portable).
#pragma once
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace padre::json {

struct Value {
    enum Kind { Null, Bool, Number, String, Array, Object };
    Kind kind = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<std::string> keys;  // Object only; keys[i] names items[i]
    std::vector<Value> items;       // Array and Object

    Value() = default;
    Value(bool v) : kind(Bool), b(v) {}
    template <class T, std::enable_if_t<std::is_arithmetic_v<T> && !std::is_same_v<T, bool>, int> = 0>
    Value(T v) : kind(Number), n(static_cast<double>(v)) {}
    Value(std::string v) : kind(String), s(std::move(v)) {}
    Value(const char* v) : kind(String), s(v) {}

    static Value Obj() { Value v; v.kind = Object; return v; }
    static Value Arr() { Value v; v.kind = Array; return v; }
    Value& Set(const std::string& key, Value v) {
        keys.push_back(key);
        items.push_back(std::move(v));
        return *this;
    }
    void Push(Value v) { items.push_back(std::move(v)); }

    // Missing members and out-of-range indexes read as null, so lookups can be chained.
    const Value& operator[](const char* key) const {
        for (size_t i = 0; i < keys.size(); ++i) {
            if (keys[i] == key) return items[i];
        }
        return Nothing();
    }
    const Value& At(size_t i) const { return i < items.size() ? items[i] : Nothing(); }
    const std::string& Str() const { return s; }
    double Num() const { return n; }
    static const Value& Nothing() { static const Value none; return none; }
};

namespace detail {

struct Parser {
    const char* p;
    const char* end;
    bool ok = true;

    void Ws() { while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p; }
    bool Eat(char c) {
        Ws();
        if (p < end && *p == c) { ++p; return true; }
        return false;
    }
    static void Utf8(std::string& out, unsigned cp) {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    unsigned Hex4() {
        unsigned v = 0;
        for (int i = 0; i < 4 && p < end; ++i, ++p) {
            const char c = *p;
            v = v * 16 + (c >= '0' && c <= '9' ? c - '0' : (c | 32) - 'a' + 10);
        }
        return v;
    }
    std::string Text() {
        std::string out;
        if (!Eat('"')) { ok = false; return out; }
        while (p < end && *p != '"') {
            if (*p != '\\') { out += *p++; continue; }
            if (++p >= end) break;
            const char e = *p++;
            if (e == 'n') out += '\n';
            else if (e == 't') out += '\t';
            else if (e == 'r') out += '\r';
            else if (e == 'b') out += '\b';
            else if (e == 'f') out += '\f';
            else if (e == 'u') {
                unsigned cp = Hex4();
                if (cp >= 0xD800 && cp < 0xDC00 && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                    p += 2;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (Hex4() - 0xDC00);
                }
                Utf8(out, cp);
            } else {
                out += e;
            }
        }
        if (p < end) ++p;
        else ok = false;
        return out;
    }
    Value Read(int depth) {
        Ws();
        Value v;
        if (p >= end || depth > 200) { ok = false; return v; }
        if (*p == '"') return Value(Text());
        if (*p == '{') {
            ++p;
            v.kind = Value::Object;
            if (Eat('}')) return v;
            do {
                std::string key = Text();
                if (!ok || !Eat(':')) { ok = false; return v; }
                v.keys.push_back(std::move(key));
                v.items.push_back(Read(depth + 1));
            } while (ok && Eat(','));
            if (!Eat('}')) ok = false;
            return v;
        }
        if (*p == '[') {
            ++p;
            v.kind = Value::Array;
            if (Eat(']')) return v;
            do { v.items.push_back(Read(depth + 1)); } while (ok && Eat(','));
            if (!Eat(']')) ok = false;
            return v;
        }
        auto word = [this](const char* w) {
            const std::string t(w);
            if (static_cast<size_t>(end - p) >= t.size() && std::string(p, t.size()) == t) {
                p += t.size();
                return true;
            }
            return false;
        };
        if (word("true")) return Value(true);
        if (word("false")) return Value(false);
        if (word("null")) return v;
        std::string num;
        while (p < end && ((*p >= '0' && *p <= '9') || *p == '-' || *p == '+' || *p == '.' || *p == 'e' || *p == 'E')) {
            num += *p++;
        }
        if (num.empty()) { ok = false; return v; }
        return Value(std::strtod(num.c_str(), nullptr));
    }
};

inline void Quote(std::string& out, const std::string& s) {
    out += '"';
    for (const unsigned char c : s) {
        if (c == '"' || c == '\\') { out += '\\'; out += static_cast<char>(c); }
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\u%04X", c);
            out += buf;
        } else {
            out += static_cast<char>(c);
        }
    }
    out += '"';
}

inline void Write(std::string& out, const Value& v) {
    switch (v.kind) {
    case Value::Null: out += "null"; break;
    case Value::Bool: out += v.b ? "true" : "false"; break;
    case Value::String: Quote(out, v.s); break;
    case Value::Number: {
        char buf[40];
        if (!std::isfinite(v.n)) out += "null";
        else {
            std::snprintf(buf, sizeof(buf), "%.15g", v.n);
            out += buf;
        }
        break;
    }
    default:
        out += v.kind == Value::Object ? '{' : '[';
        for (size_t i = 0; i < v.items.size(); ++i) {
            if (i) out += ',';
            if (v.kind == Value::Object) { Quote(out, v.keys[i]); out += ':'; }
            Write(out, v.items[i]);
        }
        out += v.kind == Value::Object ? '}' : ']';
    }
}

}  // namespace detail

inline bool Parse(const std::string& text, Value& out) {
    detail::Parser parser{ text.data(), text.data() + text.size() };
    out = parser.Read(0);
    parser.Ws();
    return parser.ok && parser.p == parser.end;
}

inline std::string Dump(const Value& v) {
    std::string out;
    detail::Write(out, v);
    return out;
}

}  // namespace padre::json
