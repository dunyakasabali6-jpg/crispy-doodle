// logic.h - Windows-independent pure logic (tested by tests/logic_test.cpp).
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

// Extracts the host from https://<host>[:port]/...
// Strict rules: no userinfo ('@'); a backslash ends the authority
// (Chromium treats '\\' like '/'); host is [a-z0-9.-] only; port is digits only.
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

// https://host[:port]/path?query#frag -> lower-case "/path" (query and fragment dropped).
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

// Cloudflare Image Resizing rule:
// https://trade.padre.gg/cdn-cgi/image/width=<N>,height=<M>,<pre>anim=true<post>/<rest>
// -> https://trade.padre.gg/cdn-cgi/image/width=64,height=64,<pre>anim=false<post>/<rest>
// The letter case of <rest> is preserved.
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
    ++pos;  // start of options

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
    const std::wstring rest = uri.substr(optsEnd);  // includes the '/'

    outUri = L"https://trade.padre.gg/cdn-cgi/image/width=64,height=64," +
             preOpts + L"anim=false" + postOpts + rest;
    return true;
}

// For logs: drops query, fragment and userinfo, and limits the length.
// OAuth codes and state values are never logged.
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

// Masks every Bearer/token/secret pattern in console and log text.
inline std::wstring RedactSecrets(const std::wstring& text) {
    std::wstring out = text;
    std::wstring lower = ToLower(out);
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
                const size_t len = valEnd - valStart;
                out.replace(valStart, len, L"[REDACTED]");
                lower.replace(valStart, len, L"[REDACTED]");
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

// allow lists

inline bool IsAppHost(const std::wstring& host, const std::vector<std::wstring>& extra) {
    if (HostMatchesSuffix(host, L"padre.gg") || host == L"terminal.pump.fun") {
        return true;
    }
    for (const auto& d : extra) {
        if (!d.empty() && HostMatchesSuffix(host, d)) return true;
    }
    return false;
}

// Sign-in happens only through cookie import. These login targets are blocked
// outright: no popup window and no hand-off to the default browser or Telegram.
inline bool IsBlockedLoginUrl(const std::wstring& uri) {
    if (StartsWith(ToLower(uri), L"tg:")) return true;
    std::wstring host;
    if (!ExtractHttpsHost(uri, host)) return false;
    if (host == L"accounts.google.com" || host == L"oauth.telegram.org" ||
        HostMatchesSuffix(host, L"turnkey.com")) {
        return true;
    }
    return HostMatchesSuffix(host, L"firebaseapp.com") && uri.find(L"/__/auth/") != std::wstring::npos;
}

inline bool IsMainNavAllowed(const std::wstring& uri, const std::vector<std::wstring>& extra = {}) {
    if (ToLower(uri) == L"about:blank") return true;
    if (IsBlockedLoginUrl(uri)) return false;
    std::wstring host;
    return ExtractHttpsHost(uri, host) && IsAppHost(host, extra);
}

inline bool IsPopupUrlAllowed(const std::wstring& uri, const std::vector<std::wstring>& extra = {}) {
    if (StartsWith(ToLower(uri), L"about:blank")) return true;
    return IsMainNavAllowed(uri, extra);
}

// command line

struct Options {
    // Basic
    bool devtools = false;         // F12 enabled
    bool noEco = false;            // turn off Windows EcoQoS throttling
    bool noBlockTelemetry = false; // turn off telemetry blocking for A/B measurement
    bool help = false;
    bool explicitArgs = false;
    int maxHeapMb = 0;             // V8 --max-old-space-size (128..4096), 0 = no limit set

    int cdpPort = 0;               // 1..65535 -> 127.0.0.1 remote debugging port

    // optimizer features (active on /trenches only; OFF by default)
    bool staticThumbs = false;     // /cdn-cgi/image/... anim=true -> anim=false, 64x64
    bool perfCss = false;          // turn off infinite animations, transitions, backdrop-filter
    bool hideBars = false;         // hide bars on /trenches + full-width 3 columns

    std::wstring extraArgs;
    std::vector<std::wstring> allowHosts;
    std::vector<std::wstring> unknown;
};

// telemetry blocking

enum class BlockCategory {
    None = 0,
    FrontendLogs,
    HoverTelemetry,
    Datadog,
    Mixpanel,
    CloudflareInsights,
    Analytics,
    Sentry,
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
    if (isScript) return { 200, L"OK", L"application/javascript; charset=utf-8", "/*blocked*/" };
    if (isStyle) return { 200, L"OK", L"text/css; charset=utf-8", "" };

    // SDK-compatible mock responses
    switch (cat) {
        case BlockCategory::Datadog:
            return { 202, L"Accepted", L"text/plain", "" };
        case BlockCategory::Mixpanel:
            return { 200, L"OK", L"text/plain", "1" };
        default:
            return { 204, L"No Content", L"", "" };
    }
}

// THE block list. Native blocking, WebView2 filters and the page script all read it.
// Trading API/WS/assets/auth addresses must NEVER be added.
enum class PathMatch { Any, Exact, Segment, Prefix };
struct BlockRule {
    const wchar_t* host;
    bool subdomains;
    const wchar_t* path;
    PathMatch match;
    BlockCategory cat;
};
inline constexpr BlockRule kBlockRules[] = {
    { L"trade.padre.gg", false, L"/frontend-logs", PathMatch::Segment, BlockCategory::FrontendLogs },
    { L"trade.padre.gg", false, L"/token-interactions/hover", PathMatch::Prefix, BlockCategory::HoverTelemetry },
    { L"trade.padre.gg", false, L"/cdn-cgi/rum", PathMatch::Exact, BlockCategory::CloudflareInsights },
    { L"terminal.pump.fun", false, L"/frontend-logs", PathMatch::Segment, BlockCategory::FrontendLogs },
    { L"terminal.pump.fun", false, L"/token-interactions/hover", PathMatch::Prefix, BlockCategory::HoverTelemetry },
    { L"terminal.pump.fun", false, L"/cdn-cgi/rum", PathMatch::Exact, BlockCategory::CloudflareInsights },
    { L"static.cloudflareinsights.com", false, L"", PathMatch::Any, BlockCategory::CloudflareInsights },
    { L"dd.padre.gg", false, L"", PathMatch::Any, BlockCategory::Datadog },
    { L"datadoghq.com", true, L"", PathMatch::Any, BlockCategory::Datadog },
    { L"datadoghq.eu", true, L"", PathMatch::Any, BlockCategory::Datadog },
    { L"datadoghq-browser-agent.com", true, L"", PathMatch::Any, BlockCategory::Datadog },
    { L"mixpanel.com", true, L"", PathMatch::Any, BlockCategory::Mixpanel },
    { L"sentry.io", true, L"", PathMatch::Any, BlockCategory::Sentry },
    { L"google-analytics.com", true, L"", PathMatch::Any, BlockCategory::Analytics },
    { L"analytics.google.com", true, L"", PathMatch::Any, BlockCategory::Analytics },
    { L"googletagmanager.com", true, L"", PathMatch::Any, BlockCategory::Analytics },
    { L"amplitude.com", true, L"", PathMatch::Any, BlockCategory::Analytics },
    { L"posthog.com", true, L"", PathMatch::Any, BlockCategory::Analytics },
    { L"hotjar.com", true, L"", PathMatch::Any, BlockCategory::Analytics },
    { L"segment.io", true, L"", PathMatch::Any, BlockCategory::Analytics },
    { L"segment.com", true, L"", PathMatch::Any, BlockCategory::Analytics },
};

inline BlockCategory ClassifyBlockedRequest(const std::wstring& uri, const Options& opt) {
    if (opt.noBlockTelemetry) return BlockCategory::None;
    std::wstring host;
    std::wstring path;
    if (!ExtractHttpsHost(uri, host) || !ExtractHttpsPath(uri, path)) return BlockCategory::None;
    for (const BlockRule& r : kBlockRules) {
        if (!(r.subdomains ? HostMatchesSuffix(host, r.host) : host == r.host)) continue;
        const std::wstring p = r.path;
        if (r.match == PathMatch::Any ||
            (r.match == PathMatch::Exact && path == p) ||
            (r.match == PathMatch::Segment && (path == p || StartsWith(path, p + L"/"))) ||
            (r.match == PathMatch::Prefix && StartsWith(path, p))) {
            return r.cat;
        }
    }
    return BlockCategory::None;
}

// URL patterns for AddWebResourceRequestedFilter.
inline std::vector<std::wstring> BlockFilterPatterns() {
    std::vector<std::wstring> out;
    for (const BlockRule& r : kBlockRules) {
        const std::wstring tail = *r.path ? std::wstring(r.path) + L"*" : std::wstring(L"/*");
        out.push_back(L"https://" + std::wstring(r.host) + tail);
        if (r.subdomains) out.push_back(L"https://*." + std::wstring(r.host) + tail);
    }
    return out;
}

// The same rules as a JavaScript array for lite-main.js.
inline std::wstring BlockRulesJs() {
    std::wstring js = L"[";
    for (const BlockRule& r : kBlockRules) {
        const MockResponseSpec spec = GetMockResponseForCategory(r.cat, false, false, false);
        const std::string body = spec.body;
        js += L"{h:\"" + std::wstring(r.host) + L"\",s:" + (r.subdomains ? L"true" : L"false") +
              L",p:\"" + r.path + L"\",m:" + std::to_wstring(static_cast<int>(r.match)) +
              L",c:\"" + BlockCategoryName(r.cat) + L"\",status:" + std::to_wstring(spec.statusCode) +
              L",body:\"" + std::wstring(body.begin(), body.end()) + L"\",ct:\"" + spec.contentType + L"\"},";
    }
    return js + L"]";
}

// argument parsing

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

        if (key == L"--devtools") o.devtools = true;
        else if (key == L"--no-eco") o.noEco = true;
        else if (key == L"--no-block-telemetry") o.noBlockTelemetry = true;
        else if (key == L"--trenches-opt") {
            // default optimizer package (affects /trenches only)
            o.staticThumbs = true;
            o.perfCss = true;
            o.hideBars = true;
        }
        else if (key == L"--static-thumbs") o.staticThumbs = true;
        else if (key == L"--perf-css") o.perfCss = true;
        else if (key == L"--hide-bars") o.hideBars = true;
        else if (key == L"--cdp-port") {
            int p = 0;
            if (ParseStrictInt(val, p) && p >= 1 && p <= 65535) o.cdpPort = p;
            else o.unknown.push_back(arg);
        } else if (key == L"--max-heap") {
            int mb = 0;
            if (ParseStrictInt(val, mb) && mb >= 128 && mb <= 4096) o.maxHeapMb = mb;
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

// Chromium flags
inline std::wstring BuildBrowserArgs(const Options& o) {
    std::wstring features =
        L"msWebOOUI,msPdfOOUI,"
        L"msEdgeEnableNurturingFramework,msEdgeShoppingUI,msEdgeTranslate,"
        L"Translate,MediaRouter,OptimizationHints,"
        L"InterestFeedContentSuggestions,AutofillServerCommunication,"
        L"HeavyAdIntervention,msSmartScreenProtection";
    if (o.noEco) features += L",UseEcoQoSForBackgroundProcess";

    std::wstring a = L"--disable-features=" + features;
    if (o.maxHeapMb > 0) {
        a += L" --js-flags=--max-old-space-size=" + std::to_wstring(o.maxHeapMb);
    }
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

    if (o.devtools) add(L"--devtools");
    if (o.noEco) add(L"--no-eco");
    if (o.noBlockTelemetry) add(L"--no-block-telemetry");

    if (o.staticThumbs) add(L"--static-thumbs");
    if (o.perfCss) add(L"--perf-css");
    if (o.hideBars) add(L"--hide-bars");

    if (o.maxHeapMb > 0) add(L"--max-heap=" + std::to_wstring(o.maxHeapMb));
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
        L"PadreTerminal.exe [switches]\n\n"
        L"Basic:\n"
        L"  --no-eco                turn off EcoQoS throttling\n"
        L"  --no-block-telemetry    turn off telemetry blocking (A/B test)\n"
        L"  --max-heap=MB           V8 memory limit (default: none)\n"
        L"  --devtools              enable F12\n"
        L"  --allow-host=a.com,b    extra allowed hosts\n"
        L"  --extra-args=\"...\"      extra Chromium flags\n"
        L"  --cdp-port=PORT         127.0.0.1 remote CDP port\n\n"
        L"Padre Optimizer (/trenches only):\n"
        L"  --trenches-opt          staticThumbs + perfCss + hideBars\n"
        L"  --static-thumbs         /cdn-cgi/image anim=true -> anim=false, 64x64\n"
        L"  --perf-css              turn off animations / transitions / blur\n"
        L"  --hide-bars             hide bars + full-width 3 columns\n\n"
        L"Shortcuts: Ctrl+Shift+Up (control panel), Ctrl+Shift+E (export report)\n"
        L"Recordings: Desktop\\PadreTerminal-<time>\\   Log: %LOCALAPPDATA%\\PadreTerminal\\";
}

}  // namespace padre
