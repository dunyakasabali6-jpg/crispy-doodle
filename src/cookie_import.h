#pragma once

#include <charconv>
#include <cctype>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

namespace padre {

struct CookieRecord {
    std::string domain;
    std::string name;
    std::string value;
    std::string path = "/";
    std::string sameSite = "lax";
    double expirationDate = 0.0;
    bool secure = false;
    bool httpOnly = false;
    bool session = true;
};

struct LocalStorageRecord {
    std::string key;
    std::string value;
};

class CookieJsonParser {
public:
    explicit CookieJsonParser(const std::string& text) : text_(text) {}

    bool Parse(std::vector<CookieRecord>& cookies,
               std::vector<LocalStorageRecord>* localStorage = nullptr) {
        localStorage_ = localStorage;
        SkipWhitespace();
        if (!Expect('{')) return false;

        bool foundCookies = false;
        bool foundLocalStorage = false;
        while (!End()) {
            if (Peek() == '}') {
                ++pos_;
                return foundCookies || foundLocalStorage;
            }

            std::string key;
            if (!ParseString(key) || !Expect(':')) return false;
            if (key == "cookies") {
                foundCookies = true;
                if (!ParseCookieArray(cookies)) return false;
            } else if (key == "localStorage" && localStorage_) {
                foundLocalStorage = true;
                if (!ParseLocalStorageObject(*localStorage_)) return false;
            } else if (!SkipValue()) {
                return false;
            }

            SkipWhitespace();
            if (Peek() == ',') {
                ++pos_;
                continue;
            }
            if (Peek() == '}') {
                ++pos_;
                return foundCookies || foundLocalStorage;
            }
            return false;
        }
        return false;
    }

private:
    const std::string& text_;
    size_t pos_ = 0;
    std::vector<LocalStorageRecord>* localStorage_ = nullptr;

    bool End() const { return pos_ >= text_.size(); }
    char Peek() const { return End() ? '\0' : text_[pos_]; }

    void SkipWhitespace() {
        while (!End() && std::isspace(static_cast<unsigned char>(Peek()))) ++pos_;
    }

    bool Expect(char ch) {
        SkipWhitespace();
        if (Peek() != ch) return false;
        ++pos_;
        return true;
    }

    bool ParseString(std::string& out) {
        SkipWhitespace();
        if (Peek() != '"') return false;
        ++pos_;

        while (!End()) {
            const unsigned char ch = static_cast<unsigned char>(text_[pos_++]);
            if (ch == '"') return true;
            if (ch < 0x20) return false;
            if (ch != '\\') {
                out.push_back(static_cast<char>(ch));
                continue;
            }
            if (End()) return false;

            const char escaped = text_[pos_++];
            switch (escaped) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t codePoint = 0;
                    if (!ParseHex4(codePoint)) return false;
                    if (codePoint >= 0xD800 && codePoint <= 0xDBFF) {
                        if (pos_ + 2 > text_.size() || text_[pos_] != '\\' ||
                            text_[pos_ + 1] != 'u') {
                            return false;
                        }
                        pos_ += 2;
                        uint32_t low = 0;
                        if (!ParseHex4(low) || low < 0xDC00 || low > 0xDFFF) return false;
                        codePoint = 0x10000 + ((codePoint - 0xD800) << 10) +
                                    (low - 0xDC00);
                    } else if (codePoint >= 0xDC00 && codePoint <= 0xDFFF) {
                        return false;
                    }
                    AppendUtf8(out, codePoint);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }

    bool ParseHex4(uint32_t& out) {
        if (pos_ + 4 > text_.size()) return false;
        out = 0;
        for (int i = 0; i < 4; ++i) {
            const char ch = text_[pos_++];
            out <<= 4;
            if (ch >= '0' && ch <= '9') out += static_cast<uint32_t>(ch - '0');
            else if (ch >= 'a' && ch <= 'f') out += static_cast<uint32_t>(ch - 'a' + 10);
            else if (ch >= 'A' && ch <= 'F') out += static_cast<uint32_t>(ch - 'A' + 10);
            else return false;
        }
        return true;
    }

    static void AppendUtf8(std::string& out, uint32_t codePoint) {
        if (codePoint <= 0x7F) {
            out.push_back(static_cast<char>(codePoint));
        } else if (codePoint <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (codePoint >> 6)));
            out.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
        } else if (codePoint <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | (codePoint >> 12)));
            out.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (codePoint >> 18)));
            out.push_back(static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
        }
    }

    bool ParseNumber(double& out) {
        SkipWhitespace();
        const char* begin = text_.c_str() + pos_;
        const char* end = text_.c_str() + text_.size();
        const auto result = std::from_chars(begin, end, out, std::chars_format::general);
        if (result.ec != std::errc{} || result.ptr == begin) return false;
        pos_ = static_cast<size_t>(result.ptr - text_.c_str());
        return true;
    }

    bool ParseBool(bool& out) {
        SkipWhitespace();
        if (text_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out = true;
            return true;
        }
        if (text_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out = false;
            return true;
        }
        return false;
    }

    bool ParseNull() {
        SkipWhitespace();
        if (text_.compare(pos_, 4, "null") != 0) return false;
        pos_ += 4;
        return true;
    }

    bool SkipValue() {
        SkipWhitespace();
        if (End()) return false;
        if (Peek() == '"') {
            std::string ignored;
            return ParseString(ignored);
        }
        if (Peek() == '{') {
            ++pos_;
            while (!End()) {
                if (Peek() == '}') {
                    ++pos_;
                    return true;
                }
                std::string key;
                if (!ParseString(key) || !Expect(':') || !SkipValue()) return false;
                SkipWhitespace();
                if (Peek() == ',') {
                    ++pos_;
                    continue;
                }
                if (Peek() == '}') {
                    ++pos_;
                    return true;
                }
                return false;
            }
            return false;
        }
        if (Peek() == '[') {
            ++pos_;
            while (!End()) {
                if (Peek() == ']') {
                    ++pos_;
                    return true;
                }
                if (!SkipValue()) return false;
                SkipWhitespace();
                if (Peek() == ',') {
                    ++pos_;
                    continue;
                }
                if (Peek() == ']') {
                    ++pos_;
                    return true;
                }
                return false;
            }
            return false;
        }
        if (Peek() == 't' || Peek() == 'f') {
            bool ignored = false;
            return ParseBool(ignored);
        }
        if (Peek() == 'n') return ParseNull();
        double ignored = 0.0;
        return ParseNumber(ignored);
    }

    bool ParseCookieArray(std::vector<CookieRecord>& cookies) {
        if (!Expect('[')) return false;
        SkipWhitespace();
        if (Peek() == ']') {
            ++pos_;
            return true;
        }

        while (!End()) {
            CookieRecord cookie;
            if (!ParseCookieObject(cookie)) return false;
            cookies.push_back(cookie);
            SkipWhitespace();
            if (Peek() == ',') {
                ++pos_;
                continue;
            }
            if (Peek() == ']') {
                ++pos_;
                return true;
            }
            return false;
        }

        return false;
    }

    bool ParseLocalStorageObject(std::vector<LocalStorageRecord>& localStorage) {
        if (!Expect('{')) return false;
        while (!End()) {
            SkipWhitespace();
            if (Peek() == '}') {
                ++pos_;
                return true;
            }

            LocalStorageRecord record;
            if (!ParseString(record.key) || !Expect(':') ||
                !ParseString(record.value)) {
                return false;
            }
            localStorage.push_back(record);

            SkipWhitespace();
            if (Peek() == ',') {
                ++pos_;
                continue;
            }
            if (Peek() == '}') {
                ++pos_;
                return true;
            }
            return false;
        }
        return false;
    }

    bool ParseCookieObject(CookieRecord& cookie) {
        if (!Expect('{')) return false;
        bool gotDomain = false;
        bool gotName = false;
        bool gotValue = false;
        bool gotExpiration = false;

        while (!End()) {
            SkipWhitespace();
            if (Peek() == '}') {
                ++pos_;
                return gotDomain && gotName && gotValue;
            }

            std::string key;
            if (!ParseString(key) || !Expect(':')) return false;
            if (key == "domain") {
                gotDomain = ParseString(cookie.domain);
            } else if (key == "name") {
                gotName = ParseString(cookie.name);
            } else if (key == "value") {
                gotValue = ParseString(cookie.value);
            } else if (key == "path") {
                if (!ParseString(cookie.path)) return false;
            } else if (key == "sameSite") {
                if (!ParseString(cookie.sameSite)) return false;
            } else if (key == "expirationDate" || key == "expires") {
                gotExpiration = ParseNumber(cookie.expirationDate);
                if (gotExpiration) cookie.session = false;
            } else if (key == "secure") {
                if (!ParseBool(cookie.secure)) return false;
            } else if (key == "httpOnly") {
                if (!ParseBool(cookie.httpOnly)) return false;
            } else if (key == "session") {
                if (!ParseBool(cookie.session)) return false;
            } else if (key == "hostOnly") {
                bool ignored = false;
                if (!ParseBool(ignored)) return false;
            } else if (!SkipValue()) {
                return false;
            }

            if (key == "domain" && !gotDomain) return false;
            if (key == "name" && !gotName) return false;
            if (key == "value" && !gotValue) return false;
            if ((key == "expirationDate" || key == "expires") && !gotExpiration) return false;

            SkipWhitespace();
            if (Peek() == ',') {
                ++pos_;
                continue;
            }
            if (Peek() == '}') {
                ++pos_;
                return gotDomain && gotName && gotValue;
            }
            return false;
        }
        return false;
    }
};

inline bool ParseCookieImportJson(const std::string& text,
                                  std::vector<CookieRecord>& cookies,
                                  std::vector<LocalStorageRecord>* localStorage = nullptr) {
    cookies.clear();
    if (localStorage) localStorage->clear();
    CookieJsonParser parser(text);
    return parser.Parse(cookies, localStorage);
}

inline bool ParseNetscapeCookieText(const std::string& text,
                                    std::vector<CookieRecord>& cookies) {
    cookies.clear();
    std::istringstream input(text);
    std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        bool httpOnly = false;
        if (line.rfind("#HttpOnly_", 0) == 0) {
            httpOnly = true;
            line.erase(0, 10);
        } else if (line.front() == '#') {
            continue;
        }

        std::vector<std::string> fields;
        size_t start = 0;
        while (true) {
            const size_t tab = line.find('\t', start);
            fields.push_back(line.substr(start, tab - start));
            if (tab == std::string::npos) break;
            start = tab + 1;
        }
        if (fields.size() != 7) continue;

        double expires = 0.0;
        const auto result = std::from_chars(fields[4].data(),
                                            fields[4].data() + fields[4].size(),
                                            expires,
                                            std::chars_format::general);
        if (result.ec != std::errc{} || result.ptr != fields[4].data() + fields[4].size()) {
            continue;
        }

        CookieRecord cookie;
        cookie.domain = fields[0];
        cookie.path = fields[2];
        cookie.secure = (fields[3] == "TRUE");
        cookie.expirationDate = expires;
        cookie.session = (expires <= 0.0);
        cookie.name = fields[5];
        cookie.value = fields[6];
        cookie.httpOnly = httpOnly;
        cookies.push_back(cookie);
    }
    return !cookies.empty();
}

inline bool ParseCookieImportText(const std::string& text,
                                  std::vector<CookieRecord>& cookies,
                                  std::vector<LocalStorageRecord>* localStorage = nullptr) {
    std::vector<CookieRecord> jsonCookies;
    std::vector<LocalStorageRecord> jsonLocalStorage;
    if (ParseCookieImportJson(text, jsonCookies,
                              localStorage ? &jsonLocalStorage : nullptr)) {
        cookies = std::move(jsonCookies);
        if (localStorage) *localStorage = std::move(jsonLocalStorage);
        return true;
    }
    if (localStorage) localStorage->clear();
    return ParseNetscapeCookieText(text, cookies);
}

} // namespace padre
