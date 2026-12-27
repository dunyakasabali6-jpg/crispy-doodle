// logic.h - Windows'tan bagimsiz saf mantik (tests/logic_test.cpp ile test edilir).
#pragma once

#include <algorithm>
#include <cwctype>
#include <string>
#include <vector>

namespace padre {

inline std::wstring ToLower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(std::towlower(static_cast<wint_t>(c)));
    });
    return s;
}

inline std::wstring Trim(const std::wstring& s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && std::iswspace(static_cast<wint_t>(s[b]))) ++b;
    while (e > b && std::iswspace(static_cast<wint_t>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

inline std::vector<std::wstring> Split(const std::wstring& s, wchar_t sep) {
    std::vector<std::wstring> out;
    std::wstring cur;
    for (wchar_t c : s) {
        if (c == sep) {
            out.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    out.push_back(cur);
    return out;
}

inline bool StartsWith(const std::wstring& s, const std::wstring& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

// ------------------------------------------------------------------ URL / host

// https://<host>[:port]/... biciminden host cikarir.
// Kati kurallar: userinfo ('@') yok; ters egik cizgi yetkiyi sonlandirir
// (Chromium '\' karakterini '/' gibi gorur); host yalnizca [a-z0-9.-]; port yalnizca rakam.
inline bool ExtractHttpsHost(const std::wstring& uri, std::wstring& outHost) {
    const std::wstring lower = ToLower(uri);
    constexpr size_t kPrefixLen = 8;  // "https://"
    if (lower.rfind(L"https://", 0) != 0) return false;

    const size_t end = lower.find_first_of(L"/\\?#", kPrefixLen);
    std::wstring authority = (end == std::wstring::npos)
        ? lower.substr(kPrefixLen)
        : lower.substr(kPrefixLen, end - kPrefixLen);

    if (authority.empty() || authority.find(L'@') != std::wstring::npos) return false;

    const size_t colon = authority.find(L':');
    if (colon != std::wstring::npos) {
        for (size_t i = colon + 1; i < authority.size(); ++i) {
            if (authority[i] < L'0' || authority[i] > L'9') return false;
        }
        authority.resize(colon);
    }
    if (authority.empty() || authority.front() == L'.' || authority.back() == L'.') return false;

    for (wchar_t ch : authority) {
        const bool ok = (ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9') || ch == L'.' || ch == L'-';
        if (!ok) return false;
    }
    outHost = authority;
    return true;
}

inline bool HostMatchesSuffix(const std::wstring& host, const std::wstring& domain) {
    if (host == domain) return true;
    if (host.size() > domain.size() + 1) {
        const size_t pos = host.size() - domain.size();
        return host[pos - 1] == L'.' && host.compare(pos, domain.size(), domain) == 0;
    }
    return false;
}

// Log icin: sorgu/parca ve userinfo atilir, uzunluk sinirlanir.
// OAuth kodlari / state degerleri log'a yazilmaz.
inline std::wstring RedactUrl(const std::wstring& uri) {
    std::wstring s = uri;
    const size_t scheme = s.find(L"://");
    if (scheme != std::wstring::npos) {
        const size_t authStart = scheme + 3;
        const size_t authEnd = s.find_first_of(L"/\\?#", authStart);
        const size_t limit = (authEnd == std::wstring::npos) ? s.size() : authEnd;
        const size_t at = s.rfind(L'@', limit == 0 ? 0 : limit - 1);
        if (at != std::wstring::npos && at >= authStart && at < limit) {
            s.erase(authStart, at + 1 - authStart);
        }
    }
    const size_t cut = s.find_first_of(L"?#");
    if (cut != std::wstring::npos) s = s.substr(0, cut) + L"?...";
    if (s.size() > 160) s = s.substr(0, 160) + L"...";
    return s;
}

// ------------------------------------------------------------- izin listeleri

inline bool IsAppHost(const std::wstring& host, const std::vector<std::wstring>& extra) {
    if (HostMatchesSuffix(host, L"padre.gg") || host == L"terminal.pump.fun" ||
        host == L"oauth.telegram.org") {
        return true;
    }
    for (const auto& d : extra) {
        if (!d.empty() && HostMatchesSuffix(host, d)) return true;
    }
    return false;
}

inline bool IsMainNavAllowed(const std::wstring& uri, const std::vector<std::wstring>& extra = {}) {
    if (ToLower(uri) == L"about:blank") return true;
    std::wstring host;
    return ExtractHttpsHost(uri, host) && IsAppHost(host, extra);
}

// Google girisi: accounts.google.com ya da Firebase'in giris isleyicisi.
inline bool IsGoogleLoginUrl(const std::wstring& uri) {
    std::wstring host;
    if (!ExtractHttpsHost(uri, host)) return false;
    if (host == L"accounts.google.com") return true;
    return HostMatchesSuffix(host, L"firebaseapp.com") && uri.find(L"/__/auth/") != std::wstring::npos;
}

inline bool IsPopupUrlAllowed(const std::wstring& uri, const std::vector<std::wstring>& extra = {}) {
    if (StartsWith(ToLower(uri), L"about:blank")) return true;
    std::wstring host;
    return ExtractHttpsHost(uri, host) &&
           (IsAppHost(host, extra) || HostMatchesSuffix(host, L"turnkey.com") ||
            IsGoogleLoginUrl(uri));
}

// Telegram uygulamasini acan baglanti (Windows/WebView2 ayrica onay sorar).
inline bool IsTelegramUri(const std::wstring& uri) {
    return StartsWith(ToLower(uri), L"tg:");
}

// ------------------------------------------------------------ komut satiri

struct Options {
    bool safe = false;          // bayrak, sayfa script'i ve istek engelleme yok
    bool devtools = false;      // F12 acik
    bool noEco = false;         // Windows EcoQoS kisitlamasini kapat (takilma olursa)
    bool help = false;
    bool explicitArgs = false;  // herhangi bir anahtar verildi mi
    std::wstring extraArgs;     // Chromium bayraklarina eklenir
    std::vector<std::wstring> allowHosts;
    std::vector<std::wstring> unknown;
};

// argv[0] (exe yolu) atlanir. Bicim: --anahtar veya --anahtar=deger
inline Options ParseArgs(const std::vector<std::wstring>& argv) {
    Options o;
    for (size_t i = 1; i < argv.size(); ++i) {
        const std::wstring& arg = argv[i];
        if (arg == L"/?") {
            o.help = true;
            o.explicitArgs = true;
            continue;
        }
        if (arg.size() < 2 || arg[0] != L'-') {
            o.unknown.push_back(arg);
            continue;
        }
        o.explicitArgs = true;
        const size_t eq = arg.find(L'=');
        const std::wstring key = ToLower(arg.substr(0, eq));
        const std::wstring val = (eq == std::wstring::npos) ? std::wstring() : arg.substr(eq + 1);

        if (key == L"--safe") o.safe = true;
        else if (key == L"--devtools") o.devtools = true;
        else if (key == L"--no-eco") o.noEco = true;
        else if (key == L"--help" || key == L"-h" || key == L"-?") o.help = true;
        else if (key == L"--extra-args") o.extraArgs = val;
        else if (key == L"--allow-host") {
            for (const auto& h : Split(val, L',')) {
                const std::wstring t = ToLower(Trim(h));
                if (!t.empty()) o.allowHosts.push_back(t);
            }
        } else {
            o.unknown.push_back(arg);
        }
    }
    return o;
}

// ------------------------------------------------------------ Chromium bayraklari
// --max-old-space-size bir TAVANdir, rezervasyon degil.
// --disable-features tek yerde birlestirilir (ayni anahtar iki kez verilirse sonuncusu gecer).
inline std::wstring BuildBrowserArgs(const Options& o) {
    std::wstring a;
    if (!o.safe) {
        a = L"--disable-features=msWebOOUI,msPdfOOUI";
        if (o.noEco) a += L",UseEcoQoSForBackgroundProcess";
        a += L" --js-flags=--max-old-space-size=384 --disable-background-networking";
    }
    const std::wstring ex = Trim(o.extraArgs);
    if (!ex.empty()) {
        if (!a.empty()) a += L" ";
        a += ex;
    }
    return a;
}

inline std::wstring UsageText() {
    return
        L"PadreTerminal.exe [anahtarlar]\n\n"
        L"--safe                 bayraksız, sayfa yaması ve istek engelleme yok\n"
        L"--no-eco               takılma/yavaşlık olursa: EcoQoS kısıtlamasını kapat\n"
        L"--devtools             F12 aç\n"
        L"--allow-host=a.com,b   ek izinli host'lar\n"
        L"--extra-args=\"...\"     ek Chromium bayrağı\n\n"
        L"Log: %LOCALAPPDATA%\\PadreTerminal\\log.txt";
}

}  // namespace padre
