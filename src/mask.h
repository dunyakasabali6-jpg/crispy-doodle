// mask.h - masks credentials before anything is written to disk (portable).
#pragma once
#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>
#include <utility>
#include <vector>
#include "json.h"

namespace padre {

// Replaces each range (overlaps allowed) with a mark, copying the string only once.
inline std::string Redact(const std::string& s, std::vector<std::pair<size_t, size_t>> ranges,
                          const char* mark = "[REDACTED]") {
    if (ranges.empty()) return s;
    std::sort(ranges.begin(), ranges.end());
    std::string out;
    out.reserve(s.size());
    size_t done = 0;
    for (const auto& [from, to] : ranges) {
        if (from >= done) {
            out.append(s, done, from - done);
            out += mark;
        }
        done = std::max(done, to);
    }
    return out.append(s, std::min(done, s.size()), std::string::npos);
}

// Matches by field name, so wallet and mint addresses stay readable.
inline std::string MaskSecrets(std::string s) {
    static const char* const names[] = {
        "cookie", "mnemonic", "seedphrase", "seed_phrase", "seed",  // value may contain spaces
        "authorization", "token", "apikey", "api_key", "api-key", "sessionid", "session_id", "session",
        "privatekey", "private_key", "private-key", "password", "passwd", "secret", "bearer",
        "?code", "&code", "?state", "&state", "?key", "&key"};
    std::string low = s;
    for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    auto skip = [&s](size_t& i) {
        while (i < s.size() && s[i] && std::strchr("\\\"' ", s[i])) ++i;
    };
    std::vector<std::pair<size_t, size_t>> hits;  // value ranges to hide
    for (size_t n = 0; n < sizeof(names) / sizeof(names[0]); ++n) {
        const std::string name = names[n];
        for (size_t pos = low.find(name); pos != std::string::npos; pos = low.find(name, pos + 1)) {
            size_t i = pos + name.size();
            if (name == "bearer") {
                if (i >= s.size() || s[i] != ' ') continue;
                skip(i);
            } else {
                skip(i);
                if (i >= s.size() || (s[i] != ':' && s[i] != '=')) continue;
                ++i;
                skip(i);
                if (low.compare(i, 7, "bearer ") == 0) i += 7;
                else if (low.compare(i, 6, "basic ") == 0) i += 6;
            }
            if (i >= s.size()) continue;
            size_t end = s.find_first_of(n < 5 ? "\"'\\\r\n" : "\"'\\ \t\r\n,&;}", i);
            if (s[i] == '{' || s[i] == '[') end = s.size() - (s.back() == '"' ? 1 : 0);  // nested value
            if (end == std::string::npos) end = s.size();
            if (end > i) hits.emplace_back(i, end);
        }
    }
    return Redact(s, std::move(hits));
}

// Replaces JWT-shaped values (header.payload.signature) wherever they appear.
inline std::string MaskJwts(const std::string& s) {
    auto part = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_'; };
    std::vector<std::pair<size_t, size_t>> hits;
    for (size_t pos = s.find("eyJ"); pos != std::string::npos; pos = s.find("eyJ", pos)) {
        size_t i = pos;
        int dots = 0;
        while (i < s.size() && (part(s[i]) || (s[i] == '.' && dots < 2))) {
            if (s[i] == '.') ++dots;
            ++i;
        }
        const bool jwt = dots == 2 && i - pos >= 20;
        if (jwt) hits.emplace_back(pos, i);
        pos = jwt ? i : pos + 3;
    }
    return Redact(s, std::move(hits));
}

// Cuts user names, queries and fragments from every absolute URL inside a string.
inline std::string StripQueries(const std::string& s) {
    std::vector<std::pair<size_t, size_t>> users, queries;
    for (size_t p = s.find("://"); p != std::string::npos; p = s.find("://", p + 3)) {
        const size_t at = s.find_first_of("@/?# \"'", p + 3);
        if (at != std::string::npos && s[at] == '@') users.emplace_back(p + 3, at + 1);
        size_t end = s.find_first_of(" \t\r\n\"'<>)", p);
        if (end == std::string::npos) end = s.size();
        size_t q = p;  // bounded scan: large bodies hold many URLs
        while (q < end && s[q] != '?' && s[q] != '#') ++q;
        if (q < end) queries.emplace_back(q, end);
    }
    if (users.empty()) return Redact(s, std::move(queries), "?...");
    const std::string cut = Redact(s, std::move(users), "");
    return StripQueries(cut);
}

inline std::string CleanText(const std::string& s) {
    // Fast path for trace events: nothing below can match without one of these.
    if (s.find_first_of(":=?# ") == std::string::npos && s.find("eyJ") == std::string::npos) return s;
    return MaskJwts(MaskSecrets(StripQueries(s)));
}

inline std::string Lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Public wallet and mint addresses (base58 or 0x hex) stay readable.
inline bool LooksLikeAddress(const std::string& s) {
    if (s.size() == 42 && s.compare(0, 2, "0x") == 0) {
        return s.find_first_not_of("0123456789abcdefABCDEF", 2) == std::string::npos;
    }
    return s.size() >= 32 && s.size() <= 44 &&
           s.find_first_not_of("123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz") == std::string::npos;
}

// 0: ordinary field, 1: always hide, 2: "...token" (in this app it may also be a coin).
inline int SensitiveKey(const std::string& key) {
    std::string k;
    for (const char c : Lower(key)) {
        if (c != '-' && c != '_') k += c;
    }
    for (const char* part : { "password", "passwd", "secret", "privatekey", "mnemonic", "seedphrase",
                              "authorization", "cookie", "apikey", "sessionid", "credential" }) {
        if (k.find(part) != std::string::npos) return 1;
    }
    if (k == "seed" || k == "session" || k == "bearer" || k == "jwt") return 1;
    return k.size() >= 5 && k.compare(k.size() - 5, 5, "token") == 0 ? 2 : 0;
}

// Masks a parsed JSON tree by field name; the result is always valid JSON.
inline void ScrubJson(json::Value& v) {
    using json::Value;
    if (v.kind == Value::String) {
        v.s = CleanText(v.s);
        return;
    }
    // Header lists look like [{"name":"Authorization","value":"..."}].
    const bool secretPair = v.kind == Value::Object && SensitiveKey(v["name"].Str()) != 0;
    for (size_t i = 0; i < v.items.size(); ++i) {
        Value& item = v.items[i];
        int mode = 0;
        if (v.kind == Value::Object) {
            mode = secretPair && v.keys[i] == "value" ? 1 : SensitiveKey(v.keys[i]);
        }
        const bool scalar = item.kind == Value::String || item.kind == Value::Number;
        if ((mode == 1 && item.kind != Value::Null) ||
            (mode == 2 && scalar && !LooksLikeAddress(item.s))) {
            item = Value("[REDACTED]");
        } else {
            ScrubJson(item);
        }
    }
}

// Sign-in and wallet-export endpoints: their bodies and messages are never recorded.
// Errs on the side of hiding.
inline bool IsSensitiveUrl(const std::string& url) {
    std::string u = Lower(url.substr(0, url.find_first_of("?#")));
    const size_t scheme = u.find("://");
    if (scheme == std::string::npos) return false;
    const size_t slash = u.find('/', scheme + 3);
    std::string host = u.substr(scheme + 3, slash == std::string::npos ? std::string::npos : slash - scheme - 3);
    host = host.substr(host.find('@') == std::string::npos ? 0 : host.find('@') + 1);
    host = host.substr(0, host.find(':'));
    const std::string path = slash == std::string::npos ? std::string() : u.substr(slash);
    for (const char* h : { "turnkey.com", "accounts.google.com", "oauth.telegram.org", "firebaseapp.com",
                           "identitytoolkit.googleapis.com", "securetoken.googleapis.com", "auth" }) {
        if (host.find(h) != std::string::npos) return true;
    }
    for (const char* w : { "auth", "login", "logout", "signin", "sign-in", "signup", "session", "export",
                           "turnkey", "mnemonic", "seed", "private-key", "privatekey", "secret", "password",
                           "passkey", "otp", "2fa", "credential" }) {
        if (path.find(w) != std::string::npos) return true;
    }
    return false;
}

}  // namespace padre
