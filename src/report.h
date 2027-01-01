// report.h - collected numbers, junk-candidate rules and report.md (portable).
#pragma once
#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include "mask.h"

namespace padre {

struct UrlStat {
    size_t count = 0, cached = 0, failed = 0;
    double bytes = 0, ms = 0;
    std::string type, initiator;
};
struct WsStat {
    size_t in = 0, out = 0;
    double bytesIn = 0, bytesOut = 0;
    std::map<std::string, std::pair<size_t, double>> types;  // label -> count, bytes
};
struct JsCoverage {
    std::map<std::pair<size_t, size_t>, bool> functions;  // source range -> ever ran
};
struct CssCoverage {
    size_t length = 0;
    std::set<std::pair<size_t, size_t>> used;
};

// Performance numbers come from tour 1 (Measure); coverage comes from tour 2 (Audit).
struct Data {
    double measureSec = 0, auditSec = 0;
    std::map<std::string, UrlStat> urls;
    size_t requests = 0, failed = 0, cached = 0;
    double bytes = 0;
    std::map<std::string, WsStat> ws;
    size_t samples = 0, fpsSamples = 0, jank = 0, longTasks = 0;
    double cpuSum = 0, ramPeak = 0, heapPeak = 0, fpsSum = 0, longMs = 0;
    double mutationSum = 0, nodesPeak = 0, trenchesSec = 0;
    // Panel only: counted in both tours.
    double lastCpu = 0, lastRam = 0, lastFps = 0, liveBytes = 0;
    size_t liveRequests = 0, liveMessages = 0, liveBlocked = 0, liveJank = 0;
    std::map<std::string, double> scriptMs;  // long-animation-frame attribution
    std::map<std::pair<std::string, std::string>, size_t> blocked;  // category, URL
    size_t blockedTotal = 0, thumbsRewritten = 0, errorTotal = 0;
    std::map<std::string, size_t> errors;
    std::map<std::string, JsCoverage> js;
    std::map<std::string, CssCoverage> css;
    std::vector<std::string> notes;
};

struct Size { size_t total = 0, unused = 0; };

inline size_t UnionLength(std::vector<std::pair<size_t, size_t>> r) {
    std::sort(r.begin(), r.end());
    size_t sum = 0, end = 0;
    for (const auto& [a, b] : r) {
        if (b <= end) continue;
        sum += b - std::max(a, end);
        end = b;
    }
    return sum;
}

inline Size JsSize(const JsCoverage& c) {
    Size s;
    std::vector<std::pair<size_t, size_t>> idle;
    for (const auto& [range, ran] : c.functions) {
        s.total = std::max(s.total, range.second);
        if (!ran) idle.push_back(range);
    }
    s.unused = UnionLength(std::move(idle));
    return s;
}

inline Size CssSize(const CssCoverage& c) {
    const size_t used = UnionLength({ c.used.begin(), c.used.end() });
    return { c.length, c.length > used ? c.length - used : 0 };
}

// Lower-case words of a URL part, split on punctuation.
inline bool HasWord(const std::string& text, std::initializer_list<const char*> words) {
    std::string cur;
    for (size_t i = 0; i <= text.size(); ++i) {
        const char c = i < text.size() ? text[i] : '/';
        if (std::isalnum(static_cast<unsigned char>(c))) {
            cur += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            continue;
        }
        for (const char* w : words) {
            if (cur == w) return true;
        }
        cur.clear();
    }
    return false;
}

struct Verdict { const char* action; const char* reason; };

// API, WebSocket, sign-in, chart data and trading endpoints are never marked "block".
inline Verdict Classify(const std::string& url, const UrlStat& s, double seconds, double unusedShare) {
    const size_t scheme = url.find("://");
    const size_t slash = scheme == std::string::npos ? std::string::npos : url.find('/', scheme + 3);
    const std::string host = scheme == std::string::npos ? url : url.substr(scheme + 3, slash - scheme - 3);
    const std::string path = slash == std::string::npos ? std::string() : url.substr(slash);
    const bool ownHost = HasWord(host, { "padre" }) || host == "terminal.pump.fun";
    const bool data = s.type == "XHR" || s.type == "Fetch" || s.type == "EventSource" || s.type == "Document";
    const bool polling = s.count >= 20 && seconds > 0 && s.count / seconds > 0.2;

    if (s.type == "WebSocket" || IsSensitiveUrl(url)) return { "keep", "live data or sign-in" };
    if (HasWord(path, { "chart", "charts", "ohlc", "ohlcv", "candle", "candles", "bars", "trade", "trades",
                        "order", "orders", "swap", "quote", "quotes", "wallet", "wallets", "tx",
                        "transaction", "transactions", "price", "prices", "rpc" }) ||
        HasWord(host, { "rpc" })) {
        return { polling ? "inspect" : "keep", polling ? "frequent polling of trading data" : "trading data" };
    }
    if (HasWord(host + path, { "analytics", "telemetry", "tracking", "track", "metrics", "collect", "beacon",
                               "rum", "logs", "logging", "sentry", "datadog", "mixpanel", "segment",
                               "amplitude", "hotjar", "clarity", "intercom", "doubleclick",
                               "googletagmanager", "fullstory", "posthog", "logrocket" })) {
        return { "block", "looks like telemetry" };
    }
    if (data) {
        if (polling) return { "inspect", "frequent polling" };
        return { "keep", "API or page" };
    }
    if (unusedShare >= 0.6 && s.bytes >= 50 * 1024) return { "inspect", "mostly unused code; defer, do not delete" };
    if (!ownHost && s.bytes >= 20 * 1024) return { "inspect", "third-party download" };
    if ((s.type == "Image" || s.type == "Media" || s.type == "Font") && s.bytes >= 500 * 1024) {
        return { "inspect", "heavy media" };
    }
    return { "keep", "" };
}

inline std::string Num(double v, int decimals = 0) {
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%.*f", decimals, v);
    return buf;
}

inline std::string Cell(std::string s) {
    s = CleanText(s);
    for (char& c : s) {
        if (c == '|' || c == '\n' || c == '\r') c = ' ';
    }
    if (s.size() > 140) s = s.substr(0, 140) + "...";
    return s;
}

// Tables are capped at 25 rows so the report can be pasted into an AI; raw/ has the rest.
inline std::string Table(const std::string& head, const std::vector<std::pair<double, std::string>>& rows,
                         const char* empty) {
    if (rows.empty()) return std::string("No data: ") + empty + "\n";
    auto sorted = rows;
    std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::string out = head + "\n|";
    for (size_t i = 1; i < head.size(); ++i) {
        if (head[i] == '|') out += "---|";
    }
    out += '\n';
    for (size_t i = 0; i < sorted.size() && i < 25; ++i) out += sorted[i].second + '\n';
    return out;
}

inline std::string BuildReport(const Data& d) {
    using Rows = std::vector<std::pair<double, std::string>>;
    const std::string none = "— (no samples)";
    const double sec = d.measureSec;
    std::string o = "# Padre Terminal report\n\n## 1. Summary (measure tour)\n\n";
    o += "- Duration: " + Num(sec) + " s measure, " + Num(d.auditSec) + " s audit\n";
    o += "- Average CPU %: " + (d.samples ? Num(d.cpuSum / d.samples, 1) : none) + "\n";
    o += "- Peak RAM MB: " + (d.samples ? Num(d.ramPeak) : none) + "\n";
    o += "- Peak JS heap MB: " + (d.heapPeak > 0 ? Num(d.heapPeak) : none) + "\n";
    o += "- Average FPS: " + (d.fpsSamples ? Num(d.fpsSum / d.fpsSamples) : none) + "\n";
    o += "- Jank frames (>50 ms): " + (d.fpsSamples ? Num(static_cast<double>(d.jank)) : none) + "\n";
    o += "- Long tasks: " + std::to_string(d.longTasks) + " (" + Num(d.longMs) + " ms)\n";
    o += "- Requests: " + std::to_string(d.requests) + " (failed " + std::to_string(d.failed) + ", from cache " +
         std::to_string(d.cached) + ")\n";
    o += "- Downloaded MB: " + Num(d.bytes / 1048576.0, 2) + "\n";

    Rows junk, scripts, unused, repeated, blocked, errors;
    size_t thumbs = 0, animated = 0, charts = 0, social = 0;
    double thumbBytes = 0, chartBytes = 0, socialBytes = 0;
    for (const auto& [url, s] : d.urls) {
        const auto js = d.js.find(url);
        const auto css = d.css.find(url);
        const Size size = js != d.js.end() ? JsSize(js->second) : css != d.css.end() ? CssSize(css->second) : Size{};
        const double share = size.total ? static_cast<double>(size.unused) / size.total : 0;
        const Verdict v = Classify(url, s, sec, share);
        const auto cpu = d.scriptMs.find(url);
        if (std::string(v.action) != "keep") {
            const double weight = (std::string(v.action) == "block" ? 1e12 : 0) + s.bytes +
                                  (cpu != d.scriptMs.end() ? cpu->second * 1024 : 0);
            junk.push_back({ weight, "| " + Cell(url) + " | " + std::to_string(s.count) + " | " + Num(s.bytes / 1024) +
                             " | " + (cpu != d.scriptMs.end() ? Num(cpu->second) : "—") + " | " +
                             (s.initiator.empty() ? "—" : Cell(s.initiator)) + " | " + v.action + ": " + v.reason + " |" });
        }
        if (s.count >= 10) {
            repeated.push_back({ static_cast<double>(s.count), "| " + Cell(url) + " | " + std::to_string(s.count) +
                                 " | " + (sec > 0 ? Num(s.count * 60.0 / sec, 1) : "—") + " | " + Num(s.bytes / 1024) + " |" });
        }
        const std::string low = Lower(url);
        if (s.type == "Image" && (low.find("thumb") != std::string::npos || low.find("/cdn-cgi/image/") != std::string::npos)) {
            ++thumbs;
            thumbBytes += s.bytes;
            if (low.find("anim=true") != std::string::npos) ++animated;
        }
        if (HasWord(url, { "chart", "charts", "ohlc", "ohlcv", "candle", "candles" })) { charts += s.count; chartBytes += s.bytes; }
        if (HasWord(url, { "twitter", "twimg", "tweet", "tweets" })) { social += s.count; socialBytes += s.bytes; }
    }
    o += "\n## 2. Junk candidates\n\n\"Not used in this recording\" does not mean \"safe to delete\".\n\n" +
         Table("| What | Count | KB | CPU ms | Loaded by | Suggestion |", junk, "no candidate matched the rules.");

    for (const auto& [key, n] : d.blocked) {
        blocked.push_back({ static_cast<double>(n), "| " + Cell(key.first) + " | " + Cell(key.second) + " | " + std::to_string(n) + " |" });
    }
    o += "\n## 3. Blocked (" + std::to_string(d.blockedTotal) + ")\n\n" +
         Table("| Category | URL | Count |", blocked, "nothing was blocked.");

    size_t wsMessages = 0;
    double wsBytes = 0;
    Rows wsRows;
    for (const auto& [url, w] : d.ws) {
        wsMessages += w.in + w.out;
        wsBytes += w.bytesIn + w.bytesOut;
        for (const auto& [label, t] : w.types) {
            wsRows.push_back({ t.second, "| " + Cell(url) + " | " + Cell(label) + " | " + std::to_string(t.first) + " | " + Num(t.second / 1024) + " |" });
        }
    }
    o += "\n## 4. /trenches\n\n";
    o += "- Time on /trenches: " + (d.trenchesSec > 0 ? Num(d.trenchesSec) + " s" : std::string("— (page not visited)")) + "\n";
    o += "- Thumbnails: " + std::to_string(thumbs) + " files (" + std::to_string(animated) + " animated), " +
         Num(thumbBytes / 1024) + " KB, rewritten " + std::to_string(d.thumbsRewritten) + "\n";
    o += "- Chart requests: " + std::to_string(charts) + ", " + Num(chartBytes / 1024) + " KB\n";
    o += "- Twitter requests: " + std::to_string(social) + ", " + Num(socialBytes / 1024) + " KB\n";
    o += "- WebSocket/SSE: " + std::to_string(wsMessages) + " messages, " + Num(wsBytes / 1024) + " KB" +
         (sec > 0 ? ", " + Num(wsMessages / sec, 1) + " msg/s" : std::string()) + "\n";
    o += "- DOM: peak " + Num(d.nodesPeak) + " nodes, " +
         (d.fpsSamples ? Num(d.mutationSum / d.fpsSamples) : std::string("—")) + " changes/s (sampled)\n\n";
    o += Table("| Socket | Message type | Count | KB |", wsRows, "no WebSocket or SSE message was seen.");

    for (const auto& [url, ms] : d.scriptMs) scripts.push_back({ ms, "| " + Cell(url) + " | " + Num(ms) + " |" });
    o += "\n## 5. Most expensive scripts (long animation frames)\n\n" +
         Table("| Script | ms |", scripts, "no frame longer than 50 ms was attributed to a script.");

    auto addUnused = [&unused](const std::string& url, Size s) {
        if (!s.total) return;
        unused.push_back({ static_cast<double>(s.unused), "| " + Cell(url) + " | " + Num(s.total / 1024.0, 1) + " | " +
                           Num(100.0 * s.unused / s.total) + "% |" });
    };
    for (const auto& [url, c] : d.js) addUnused(url, JsSize(c));
    for (const auto& [url, c] : d.css) addUnused(url, CssSize(c));
    o += "\n## 6. Unused JS/CSS per file (main page only)\n\n" +
         Table("| File | Size (K chars) | Unused |", unused, "the audit tour did not run.");

    o += "\n## 7. Repeated requests and polling\n\n" +
         Table("| URL | Count | Per minute | KB |", repeated, "no URL was requested 10 times or more.");

    for (const auto& [msg, n] : d.errors) errors.push_back({ static_cast<double>(n), "| " + std::to_string(n) + " | " + Cell(msg) + " |" });
    o += "\n## 8. Errors (" + std::to_string(d.errorTotal) + ")\n\n" + "Counted over both tours.\n\n" + Table("| Count | Message |", errors, "no errors were seen.");

    if (!d.notes.empty()) {
        o += "\n## Notes\n\n";
        for (const auto& n : d.notes) o += "- " + Cell(n) + "\n";
    }
    return o;
}

}  // namespace padre
