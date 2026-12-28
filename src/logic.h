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

inline bool ParseStrictInt(const std::wstring& s, int& out) {
    if (s.empty()) return false;
    long long acc = 0;
    for (wchar_t c : s) {
        if (c < L'0' || c > L'9') return false;
        acc = acc * 10 + (c - L'0');
        if (acc > 1000000) return false;
    }
    out = static_cast<int>(acc);
    return true;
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

// https://host[:port]/path?query#frag -> kucuk harf "/path" (query/frag atilir).
inline bool ExtractHttpsPath(const std::wstring& uri, std::wstring& outPath) {
    std::wstring host;
    if (!ExtractHttpsHost(uri, host)) return false;

    constexpr size_t kPrefixLen = 8;
    const size_t authEnd = uri.find_first_of(L"/\\?#", kPrefixLen);
    if (authEnd == std::wstring::npos || (uri[authEnd] != L'/' && uri[authEnd] != L'\\')) {
        outPath = L"/";
        return true;
    }
    const size_t qf = uri.find_first_of(L"?#", authEnd);
    std::wstring p = (qf == std::wstring::npos) ? uri.substr(authEnd) : uri.substr(authEnd, qf - authEnd);
    std::replace(p.begin(), p.end(), L'\\', L'/');
    outPath = ToLower(p);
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

// Cloudflare Image Resizing kurali (padre-optimizer background.js ile birebir):
// https://trade.padre.gg/cdn-cgi/image/width=<N>,height=<M>,<pre>anim=true<post>/<rest>
// -> https://trade.padre.gg/cdn-cgi/image/width=64,height=64,<pre>anim=false<post>/<rest>
// <rest> kisminin buyuk/kucuk harf duyarliligi korunur.
inline bool RewriteStaticThumbUrl(const std::wstring& uri, std::wstring& outUri) {
    const std::wstring lower = ToLower(uri);
    const std::wstring prefix = L"https://trade.padre.gg/cdn-cgi/image/width=";
    if (!StartsWith(lower, prefix)) return false;

    size_t pos = prefix.size();
    const size_t wStart = pos;
    while (pos < lower.size() && lower[pos] >= L'0' && lower[pos] <= L'9') ++pos;
    if (pos == wStart) return false;

    const std::wstring mid = L",height=";
    if (lower.compare(pos, mid.size(), mid) != 0) return false;
    pos += mid.size();

    const size_t hStart = pos;
    while (pos < lower.size() && lower[pos] >= L'0' && lower[pos] <= L'9') ++pos;
    if (pos == hStart || pos >= lower.size() || lower[pos] != L',') return false;
    ++pos;  // options baslangici

    const size_t optsStart = pos;
    const size_t optsEnd = lower.find(L'/', optsStart);
    if (optsEnd == std::wstring::npos || optsEnd + 1 >= uri.size()) return false;

    const std::wstring needle = L"anim=true";
    size_t animPos = optsStart;
    bool found = false;
    while ((animPos = lower.find(needle, animPos)) != std::wstring::npos && animPos < optsEnd) {
        const bool leftOk = (animPos == optsStart || lower[animPos - 1] == L',');
        const size_t after = animPos + needle.size();
        const bool rightOk = (after == optsEnd || lower[after] == L',');
        if (leftOk && rightOk) {
            found = true;
            break;
        }
        ++animPos;
    }
    if (!found) return false;

    const std::wstring preOpts = uri.substr(optsStart, animPos - optsStart);
    const std::wstring postOpts = uri.substr(animPos + needle.size(), optsEnd - (animPos + needle.size()));
    const std::wstring rest = uri.substr(optsEnd);  // '/' dahil

    outUri = L"https://trade.padre.gg/cdn-cgi/image/width=64,height=64," +
             preOpts + L"anim=false" + postOpts + rest;
    return true;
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

// Konsol/log metinlerinde olasi Bearer/token/secret kaliplarini maskeler.
inline std::wstring RedactSecrets(const std::wstring& text) {
    std::wstring out = text;
    const std::wstring lower = ToLower(out);
    auto maskAfter = [&](const std::wstring& needle) {
        size_t pos = 0;
        while ((pos = lower.find(needle, pos)) != std::wstring::npos) {
            const size_t valStart = pos + needle.size();
            size_t valEnd = valStart;
            while (valEnd < out.size()) {
                const wchar_t c = out[valEnd];
                if (std::iswspace(static_cast<wint_t>(c)) || c == L'"' || c == L'\'' ||
                    c == L',' || c == L'}' || c == L'&' || c == L';') {
                    break;
                }
                ++valEnd;
            }
            if (valEnd > valStart) {
                out.replace(valStart, valEnd - valStart, L"[REDACTED]");
                return;
            }
            pos = valStart;
        }
    };
    maskAfter(L"bearer ");
    maskAfter(L"refreshtoken\":\"");
    maskAfter(L"accesstoken\":\"");
    maskAfter(L"idtoken\":\"");
    maskAfter(L"api_key=");
    maskAfter(L"apikey=");
    if (out.size() > 512) out = out.substr(0, 512) + L"...";
    return out;
}

inline bool IsTrenchesPath(const std::wstring& uri) {
    std::wstring host;
    std::wstring path;
    if (!ExtractHttpsHost(uri, host) || !ExtractHttpsPath(uri, path)) return false;
    if (!HostMatchesSuffix(host, L"padre.gg") && host != L"terminal.pump.fun") return false;
    return path == L"/trenches" || StartsWith(path, L"/trenches/");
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

inline bool IsTelegramUri(const std::wstring& uri) {
    return StartsWith(ToLower(uri), L"tg:");
}

// ------------------------------------------------------------ komut satiri

struct Options {
    // Temel
    bool safe = false;             // bayrak, sayfa script'i ve istek engelleme yok
    bool devtools = false;         // F12 acik
    bool noEco = false;            // Windows EcoQoS kisitlamasini kapat
    bool keepSmartScreen = false;  // SmartScreen URL kontrolunu acik birak
    bool noBlockTelemetry = false; // A/B olcum icin telemetri engellemeyi kapat
    bool help = false;
    bool explicitArgs = false;
    int maxHeapMb = 384;           // V8 --max-old-space-size (128..4096)

    // Debugging / tracking (WebView2 + CDP + Profiler)
    bool debug = false;            // native process + CDP Performance/Runtime/Log + WRR response
    bool debugNetwork = false;     // CDP Network.enable (zero-body-buffer, WS frame/byte sayaci)
    bool profile = false;          // sayfa ici tam Profiler (LoAF/LT, FPS/jank, DOM churn, WS/HTTP/SSE/Worker)
    bool debugAll = false;         // debug + debugNetwork + profile + devtools
    bool trace = false;            // acilista CDP Tracing.start
    int cdpPort = 0;               // 1..65535 -> 127.0.0.1 remote debugging port

    // padre-optimizer ozellikleri (yalnizca /trenches'te etkin; varsayilan KAPALI)
    bool staticThumbs = false;     // /cdn-cgi/image/... anim=true -> anim=false, 64x64
    bool perfCss = false;          // sonsuz animasyon, transition, backdrop-filter kapat
    bool blockTwitter = false;     // /trenches'te twitter-public.padre.gg engelle
    bool blockChartPreload = false;// /trenches'te charting_library beklet (cikinca yukle)
    bool hideBars = false;         // /trenches'te barlari gizle + 3 kolon tam ekran
    bool hideThumbs = false;       // /trenches'te thumbnails.padre.gg engelle + gizle
    int batchMs = 0;               // /trenches'te WS paketleme (0 = kapali, 0..2000)

    std::wstring extraArgs;
    std::vector<std::wstring> allowHosts;
    std::vector<std::wstring> unknown;
};

// ------------------------------------------------------------ telemetri engelleme

enum class BlockCategory {
    None = 0,
    FrontendLogs,
    HoverTelemetry,
    Datadog,
    Mixpanel,
    CloudflareInsights,
    Analytics,
    Sentry,
    TwitterTrenches,
    ThumbnailsTrenches,
    Count_
};

inline const wchar_t* BlockCategoryName(BlockCategory cat) {
    switch (cat) {
        case BlockCategory::FrontendLogs:       return L"frontend_logs";
        case BlockCategory::HoverTelemetry:     return L"hover_telemetry";
        case BlockCategory::Datadog:            return L"datadog";
        case BlockCategory::Mixpanel:           return L"mixpanel";
        case BlockCategory::CloudflareInsights: return L"cloudflare_rum";
        case BlockCategory::Analytics:          return L"analytics";
        case BlockCategory::Sentry:             return L"sentry";
        case BlockCategory::TwitterTrenches:    return L"twitter_trenches";
        case BlockCategory::ThumbnailsTrenches: return L"thumbnails_trenches";
        default:                                return L"none";
    }
}

struct MockResponseSpec {
    int statusCode = 204;
    const wchar_t* reason = L"No Content";
    const wchar_t* contentType = L"";
    const char* body = "";
};

inline MockResponseSpec GetMockResponseForCategory(BlockCategory cat, bool isOptions, bool isScript, bool isStyle) {
    if (isOptions) return { 204, L"No Content", L"", "" };
    if (cat == BlockCategory::TwitterTrenches) return { 403, L"Forbidden", L"", "" };
    if (cat == BlockCategory::ThumbnailsTrenches) return { 204, L"No Content", L"", "" };
    if (isScript) return { 200, L"OK", L"application/javascript; charset=utf-8", "/*blocked*/" };
    if (isStyle) return { 200, L"OK", L"text/css; charset=utf-8", "" };

    // optimizer.js ile birebir SDK uyumlu yanitlar
    switch (cat) {
        case BlockCategory::Datadog:
            return { 202, L"Accepted", L"text/plain", "" };
        case BlockCategory::Mixpanel:
            return { 200, L"OK", L"text/plain", "1" };
        default:
            return { 204, L"No Content", L"", "" };
    }
}

// Kati host+path eslesmesi. Trading API/WS/assets/auth adresleri ASLA engellenmez.
inline BlockCategory ClassifyBlockedRequest(const std::wstring& uri,
                                            const std::wstring& currentPageUri,
                                            const Options& opt) {
    if (opt.safe) return BlockCategory::None;

    std::wstring host;
    std::wstring path;
    if (!ExtractHttpsHost(uri, host) || !ExtractHttpsPath(uri, path)) {
        return BlockCategory::None;
    }

    const bool onTrenches = IsTrenchesPath(currentPageUri);

    // Opsiyonel /trenches kurallari (--no-block-telemetry'den bagimsiz acilabilir)
    if (onTrenches) {
        if (opt.hideThumbs && host == L"thumbnails.padre.gg") {
            return BlockCategory::ThumbnailsTrenches;
        }
        if (opt.blockTwitter && host == L"twitter-public.padre.gg") {
            return BlockCategory::TwitterTrenches;
        }
    }

    if (opt.noBlockTelemetry) return BlockCategory::None;

    // Padre / Pump telemetri & Cloudflare RUM uc noktalari
    if (host == L"trade.padre.gg" || host == L"terminal.pump.fun") {
        if (path == L"/frontend-logs" || StartsWith(path, L"/frontend-logs/")) {
            return BlockCategory::FrontendLogs;
        }
        if (StartsWith(path, L"/token-interactions/hover")) {
            return BlockCategory::HoverTelemetry;
        }
        if (path == L"/cdn-cgi/rum") {
            return BlockCategory::CloudflareInsights;
        }
    }

    if (host == L"static.cloudflareinsights.com") {
        return BlockCategory::CloudflareInsights;
    }

    // Datadog (dd.padre.gg ve datadoghq alan adlari)
    if (host == L"dd.padre.gg" ||
        HostMatchesSuffix(host, L"datadoghq.com") ||
        HostMatchesSuffix(host, L"datadoghq.eu") ||
        HostMatchesSuffix(host, L"datadoghq-browser-agent.com")) {
        return BlockCategory::Datadog;
    }

    // Mixpanel (hem mixpanel.com hem alt alan adlari)
    if (HostMatchesSuffix(host, L"mixpanel.com")) {
        return BlockCategory::Mixpanel;
    }

    if (HostMatchesSuffix(host, L"sentry.io")) {
        return BlockCategory::Sentry;
    }

    if (HostMatchesSuffix(host, L"google-analytics.com") ||
        HostMatchesSuffix(host, L"analytics.google.com") ||
        HostMatchesSuffix(host, L"googletagmanager.com") ||
        HostMatchesSuffix(host, L"amplitude.com") ||
        HostMatchesSuffix(host, L"posthog.com") ||
        HostMatchesSuffix(host, L"hotjar.com") ||
        HostMatchesSuffix(host, L"segment.io") ||
        HostMatchesSuffix(host, L"segment.com")) {
        return BlockCategory::Analytics;
    }

    return BlockCategory::None;
}

// ------------------------------------------------------------ arguman ayristirma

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
        else if (key == L"--keep-smartscreen") o.keepSmartScreen = true;
        else if (key == L"--no-block-telemetry") o.noBlockTelemetry = true;
        else if (key == L"--debug") o.debug = true;
        else if (key == L"--debug-network") { o.debug = true; o.debugNetwork = true; }
        else if (key == L"--profile") { o.debug = true; o.profile = true; }
        else if (key == L"--debug-all") {
            o.debug = true;
            o.debugNetwork = true;
            o.profile = true;
            o.devtools = true;
            o.debugAll = true;
        }
        else if (key == L"--trace") { o.debug = true; o.trace = true; }
        else if (key == L"--trenches-opt") {
            // padre-optimizer v3 varsayilan paketi (/trenches disina dokunmaz)
            o.staticThumbs = true;
            o.perfCss = true;
            o.blockTwitter = true;
            o.blockChartPreload = true;
            o.hideBars = true;
            o.batchMs = 250;
        }
        else if (key == L"--static-thumbs") o.staticThumbs = true;
        else if (key == L"--perf-css") o.perfCss = true;
        else if (key == L"--block-twitter") o.blockTwitter = true;
        else if (key == L"--block-chart-preload") o.blockChartPreload = true;
        else if (key == L"--hide-bars") o.hideBars = true;
        else if (key == L"--hide-thumbs") o.hideThumbs = true;
        else if (key == L"--cdp-port") {
            int p = 0;
            if (ParseStrictInt(val, p) && p >= 1 && p <= 65535) o.cdpPort = p;
            else o.unknown.push_back(arg);
        } else if (key == L"--max-heap") {
            int mb = 0;
            if (ParseStrictInt(val, mb) && mb >= 128 && mb <= 4096) o.maxHeapMb = mb;
            else o.unknown.push_back(arg);
        } else if (key == L"--batch-ms") {
            int ms = 0;
            if (ParseStrictInt(val, ms) && ms >= 0 && ms <= 2000) o.batchMs = ms;
            else o.unknown.push_back(arg);
        } else if (key == L"--help" || key == L"-h" || key == L"-?") o.help = true;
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
inline std::wstring BuildBrowserArgs(const Options& o) {
    std::wstring a;
    if (!o.safe) {
        std::wstring features =
            L"msWebOOUI,msPdfOOUI,"
            L"msEdgeEnableNurturingFramework,msEdgeShoppingUI,msEdgeTranslate,"
            L"Translate,MediaRouter,OptimizationHints,"
            L"InterestFeedContentSuggestions,AutofillServerCommunication,"
            L"HeavyAdIntervention";
        if (!o.keepSmartScreen) features += L",msSmartScreenProtection";
        if (o.noEco) features += L",UseEcoQoSForBackgroundProcess";

        a = L"--disable-features=" + features;
        a += L" --js-flags=--max-old-space-size=" + std::to_wstring(o.maxHeapMb);
        a += L" --disable-background-networking";
        a += L" --disable-component-update";
        a += L" --disable-domain-reliability";
        a += L" --disable-client-side-phishing-detection";
        a += L" --disable-sync";
        a += L" --disable-default-apps";
        a += L" --no-first-run";
        a += L" --no-default-browser-check";
        a += L" --metrics-recording-only";
        a += L" --disable-breakpad";
    }
    if (o.cdpPort > 0) {
        if (!a.empty()) a += L" ";
        a += L"--remote-debugging-address=127.0.0.1 --remote-debugging-port=" +
             std::to_wstring(o.cdpPort);
    }
    const std::wstring ex = Trim(o.extraArgs);
    if (!ex.empty()) {
        if (!a.empty()) a += L" ";
        a += ex;
    }
    return a;
}

inline std::wstring BuildControlPanelArgs(const Options& o) {
    std::wstring a;
    auto add = [&a](const std::wstring& arg) {
        if (!a.empty()) a += L" ";
        a += arg;
    };

    if (o.safe) add(L"--safe");
    if (o.devtools) add(L"--devtools");
    if (o.noEco) add(L"--no-eco");
    if (o.keepSmartScreen) add(L"--keep-smartscreen");
    if (o.noBlockTelemetry) add(L"--no-block-telemetry");

    if (o.debugAll) {
        add(L"--debug-all");
    } else {
        if (o.debug) add(L"--debug");
        if (o.debugNetwork) add(L"--debug-network");
        if (o.profile) add(L"--profile");
        if (o.trace) add(L"--trace");
    }

    if (o.staticThumbs) add(L"--static-thumbs");
    if (o.perfCss) add(L"--perf-css");
    if (o.blockTwitter) add(L"--block-twitter");
    if (o.blockChartPreload) add(L"--block-chart-preload");
    if (o.hideBars) add(L"--hide-bars");
    if (o.hideThumbs) add(L"--hide-thumbs");
    if (o.batchMs > 0) add(L"--batch-ms=" + std::to_wstring(o.batchMs));

    if (o.maxHeapMb != 384) add(L"--max-heap=" + std::to_wstring(o.maxHeapMb));
    if (o.cdpPort > 0) add(L"--cdp-port=" + std::to_wstring(o.cdpPort));

    if (!o.allowHosts.empty()) {
        std::wstring hosts;
        for (const auto& host : o.allowHosts) {
            if (!hosts.empty()) hosts += L",";
            hosts += host;
        }
        add(L"--allow-host=" + hosts);
    }
    const std::wstring extra = Trim(o.extraArgs);
    if (!extra.empty()) add(L"--extra-args=\"" + extra + L"\"");
    return a;
}

inline std::wstring UsageText() {
    return
        L"PadreTerminal.exe [anahtarlar]\n\n"
        L"Temel (orijinal web deneyimi + arka plan temizligi):\n"
        L"  --safe                  bayraksız, yama ve engelleme yok\n"
        L"  --no-eco                EcoQoS kısıtlamasını kapat\n"
        L"  --keep-smartscreen      SmartScreen URL kontrolünü açık bırak\n"
        L"  --no-block-telemetry    telemetri engellemeyi kapat (A/B ölçüm)\n"
        L"  --max-heap=MB           V8 bellek tavanı (varsayılan: 384)\n"
        L"  --devtools              F12 açık\n"
        L"  --allow-host=a.com,b    ek izinli host'lar\n"
        L"  --extra-args=\"...\"      ek Chromium bayrağı\n\n"
        L"Debugging & Tracking:\n"
        L"  --debug                 süreç RAM/CPU + CDP Performance/Runtime/Log\n"
        L"  --debug-network         + CDP Network & WS sayaçları (payload yok)\n"
        L"  --profile               + tam Profiler (LoAF/LT/FPS/DOM/WS/HTTP/SSE/Worker)\n"
        L"  --debug-all             tümü + DevTools açık\n"
        L"  --trace                 açılışta CDP Tracing başlat (Ctrl+Shift+T)\n"
        L"  --cdp-port=PORT         127.0.0.1 üzerinde uzaktan CDP portu\n\n"
        L"Padre Optimizer (/trenches kapsamlı):\n"
        L"  --trenches-opt          tüm v3 paket (batch=250ms, staticThumbs, perfCss,\n"
        L"                          hideBars, blockTwitter, blockChartPreload)\n"
        L"  --static-thumbs         /cdn-cgi/image anim=true -> anim=false, 64x64\n"
        L"  --perf-css              animasyon / transition / blur kapat\n"
        L"  --block-twitter         twitter-public.padre.gg engelle\n"
        L"  --block-chart-preload   charting_library beklet (çıkınca yükle)\n"
        L"  --hide-bars             barları gizle + 3 kolon tam ekran\n"
        L"  --hide-thumbs           thumbnails.padre.gg engelle + gizle\n"
        L"  --batch-ms=MS           WS mesaj paketleme (0 = kapalı)\n\n"
        L"Kısayollar: Ctrl+Shift+M (Task Mgr), Ctrl+Shift+E (JSON+Profiler dump),\n"
        L"            Ctrl+Shift+T (Trace aç/kapat), Ctrl+Shift+G (GC),\n"
        L"            Ctrl+Shift+Up (Kontrol Paneli)\n"
        L"Log/Döküm:  %LOCALAPPDATA%\\PadreTerminal\\";
}

}  // namespace padre
