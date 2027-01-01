// recorder.h - session folder, writer thread and CDP event intake (portable).
// Everything is masked before it is handed to the writer thread.
#pragma once
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include "json.h"
#include "mask.h"
#include "report.h"

namespace padre {

struct BodyRequest {
    bool wanted = false;
    std::string requestId, url, mime;
};

class Recorder {
public:
    static constexpr size_t kMaxBody = 2u * 1024 * 1024;
    static constexpr size_t kMaxBodies = 200u * 1024 * 1024;
    static constexpr int kWsSamplesPerType = 20;

    Data d;
    std::filesystem::path dir;
    int tour = 1;  // 1 = measure, 2 = audit

    ~Recorder() { Stop(); }
    bool Active() const { return thread_.joinable(); }

    void Start(const std::filesystem::path& folder) {
        Stop();
        dir = folder;
        d = {};
        tour = 1;
        pending_.clear(); sockets_.clear(); sheets_.clear(); savedBodies_.clear();
        samples_.clear(); hiddenSessions_.clear();
        bodyBytes_ = 0; bodyCount_ = 0; done_ = false;
        std::filesystem::create_directories(dir / "raw" / "bodies");
        thread_ = std::thread([this] { Run(); });
    }
    void Stop() {
        if (!Active()) return;
        { std::lock_guard<std::mutex> lock(m_); done_ = true; }
        cv_.notify_one();
        thread_.join();
    }
    // Clears per-page state; called before the reload that starts a tour.
    void BeginTour(int n) {
        tour = n;
        pending_.clear(); sockets_.clear(); sheets_.clear();  // hidden sessions stay hidden
    }

    void Line(const std::string& file, json::Value v) {
        ScrubJson(v);
        Append("raw/" + file, json::Dump(v) + "\n");
    }
    // For text that is already masked.
    void Append(const std::string& file, std::string text) {
        if (!Active()) return;
        { std::lock_guard<std::mutex> lock(m_); queue_.emplace_back(file, std::move(text)); }
        cv_.notify_one();
    }

    // Returns a body request when the audit tour should fetch a response body.
    BodyRequest OnEvent(const std::string& method, const json::Value& p, const std::string& session) {
        using json::Value;
        BodyRequest body;
        if (!Active()) return body;
        const std::string id = p["requestId"].Str();
        const std::string key = session + "/" + id;

        if (method == "Network.requestWillBeSent") {
            const std::string raw = p["request"]["url"].Str();
            if (raw.rfind("data:", 0) == 0 || raw.rfind("blob:", 0) == 0) return body;
            Pending r;
            r.url = StripQueries(raw);
            r.hidden = IsSensitiveUrl(raw) || hiddenSessions_.count(session) > 0;
            r.type = p["type"].Str();
            r.start = p["timestamp"].Num();
            const Value& frame = p["initiator"]["stack"]["callFrames"].At(0);
            r.initiator = StripQueries(frame["url"].Str().empty() ? p["initiator"]["url"].Str() : frame["url"].Str());
            ++d.liveRequests;
            if (tour == 1) {
                ++d.requests;
                UrlStat& s = d.urls[r.url];
                ++s.count;
                s.type = r.type;
                if (!r.initiator.empty()) s.initiator = r.initiator;
            }
            pending_[key] = std::move(r);
        } else if (method == "Network.responseReceived") {
            const auto it = pending_.find(key);
            if (it == pending_.end()) return body;
            const Value& res = p["response"];
            it->second.status = static_cast<int>(res["status"].Num());
            it->second.mime = res["mimeType"].Str();
            if (res["fromDiskCache"].b) it->second.cached = true;
        } else if (method == "Network.requestServedFromCache") {
            const auto it = pending_.find(key);
            if (it != pending_.end()) it->second.cached = true;
        } else if (method == "Network.loadingFinished" || method == "Network.loadingFailed") {
            const auto it = pending_.find(key);
            if (it == pending_.end()) return body;
            const Pending r = it->second;
            pending_.erase(it);
            const bool failed = method == "Network.loadingFailed";
            const double bytes = p["encodedDataLength"].Num();
            const double ms = r.start > 0 ? (p["timestamp"].Num() - r.start) * 1000.0 : 0;
            d.liveBytes += bytes;
            if (tour == 1) {
                UrlStat& s = d.urls[r.url];
                if (failed) { ++d.failed; ++s.failed; }
                if (r.cached) { ++d.cached; ++s.cached; }
                d.bytes += bytes;
                s.bytes += bytes;
                s.ms += ms;
            }
            Value line = Value::Obj();
            line.Set("tour", tour).Set("url", r.url).Set("type", r.type).Set("status", r.status)
                .Set("bytes", bytes).Set("ms", ms).Set("cached", r.cached).Set("initiator", r.initiator);
            if (failed) line.Set("error", p["errorText"].Str());
            Line("requests.jsonl", std::move(line));
            const bool textual = r.type == "Script" || r.type == "Stylesheet" || r.type == "Document" ||
                                 r.type == "XHR" || r.type == "Fetch";
            if (tour == 2 && !failed && !r.hidden && textual && bytes <= kMaxBody && bodyBytes_ < kMaxBodies &&
                !savedBodies_.count(r.url)) {
                body = { true, id, r.url, r.mime };
            }
        } else if (method == "Network.webSocketCreated") {
            const std::string raw = p["url"].Str();
            sockets_[key] = { StripQueries(raw), IsSensitiveUrl(raw) || hiddenSessions_.count(session) > 0 };
        } else if (method == "Network.webSocketFrameReceived" || method == "Network.webSocketFrameSent") {
            const Value& frame = p["response"];
            const std::string& data = frame["payloadData"].Str();
            const bool binary = frame["opcode"].Num() == 2;
            const auto it = sockets_.find(key);
            // A socket opened before recording has no known URL, so its content is never sampled.
            const Socket s = it != sockets_.end() ? it->second : Socket{ "(opened before recording)", true };
            Message(s, data, binary ? data.size() * 3 / 4 : data.size(), binary, method.back() == 'd', "");
        } else if (method == "Network.eventSourceMessageReceived") {
            const auto it = pending_.find(key);
            if (it == pending_.end()) return body;
            const std::string& data = p["data"].Str();
            Message({ it->second.url, it->second.hidden }, data, data.size(), false, true, p["eventName"].Str());
        } else if (method == "Target.attachedToTarget") {
            // Chrome often reports no URL yet for a cross-origin iframe (Turnkey is one), so the content of
            // every iframe, and of anything it starts, is left out. URLs and sizes are still counted.
            const Value& target = p["targetInfo"];
            if (target["type"].Str() == "iframe" || hiddenSessions_.count(session) ||
                IsSensitiveUrl(target["url"].Str())) {
                hiddenSessions_.insert(p["sessionId"].Str());
            }
        } else if (method == "Runtime.exceptionThrown") {
            const Value& e = p["exceptionDetails"];
            const std::string desc = e["exception"]["description"].Str();
            Error(desc.empty() ? e["text"].Str() : desc, session);
        } else if (method == "Runtime.consoleAPICalled") {
            if (p["type"].Str() != "error" && p["type"].Str() != "warning") return body;
            if (IsSensitiveUrl(p["stackTrace"]["callFrames"].At(0)["url"].Str())) return body;
            const Value& a = p["args"].At(0);
            Error(a["value"].Str().empty() ? a["description"].Str() : a["value"].Str(), session);
        } else if (method == "Log.entryAdded") {
            const Value& e = p["entry"];
            if (e["level"].Str() != "error") return body;
            Error(e["text"].Str() + " " + e["url"].Str(), session);
        } else if (method == "CSS.styleSheetAdded") {
            const Value& h = p["header"];
            const std::string url = StripQueries(h["sourceURL"].Str());
            if (!url.empty()) {
                sheets_[h["styleSheetId"].Str()] = url;
                d.css[url].length = static_cast<size_t>(h["length"].Num());
            }
        }
        return body;
    }

    // Result of Network.getResponseBody. Binary content is never stored.
    void OnBody(const BodyRequest& r, const json::Value& result) {
        const std::string& raw = result["body"].Str();
        if (!Active() || raw.empty() || result["base64Encoded"].b || raw.size() > kMaxBody ||
            bodyBytes_ + raw.size() > kMaxBodies || !savedBodies_.insert(r.url).second) {
            return;
        }
        const std::string mime = Lower(r.mime);
        std::string clean, ext = "txt";
        json::Value parsed;
        if (mime.find("javascript") != std::string::npos || mime.find("css") != std::string::npos) {
            // Public static files: field-name masking would destroy the source.
            ext = mime.find("css") != std::string::npos ? "css" : "js";
            clean = MaskJwts(raw);
        } else if (json::Parse(raw, parsed)) {
            ScrubJson(parsed);
            clean = json::Dump(parsed);
            ext = "json";
        } else {
            clean = CleanText(raw);
            if (mime.find("html") != std::string::npos) ext = "html";
        }
        const std::string name = "bodies/" + std::to_string(++bodyCount_) + "." + ext;
        bodyBytes_ += raw.size();
        json::Value line = json::Value::Obj();
        line.Set("file", name).Set("url", r.url).Set("chars", raw.size());
        Line("bodies.jsonl", std::move(line));
        Append("raw/" + name, std::move(clean));
    }

    // Result of Profiler.takePreciseCoverage. Counters reset on every take, so results are merged.
    void OnJsCoverage(const json::Value& result) {
        for (const auto& script : result["result"].items) {
            const std::string url = StripQueries(script["url"].Str());
            if (url.rfind("http", 0) != 0) continue;
            auto& fns = d.js[url].functions;
            for (const auto& fn : script["functions"].items) {
                const auto& r = fn["ranges"].At(0);
                bool& ran = fns[{ static_cast<size_t>(r["startOffset"].Num()), static_cast<size_t>(r["endOffset"].Num()) }];
                ran = ran || r["count"].Num() > 0;
            }
        }
    }
    // Result of CSS.takeCoverageDelta.
    void OnCssCoverage(const json::Value& result) {
        for (const auto& rule : result["coverage"].items) {
            const auto it = sheets_.find(rule["styleSheetId"].Str());
            if (it == sheets_.end() || !rule["used"].b) continue;
            d.css[it->second].used.insert({ static_cast<size_t>(rule["startOffset"].Num()),
                                            static_cast<size_t>(rule["endOffset"].Num()) });
        }
    }

    // Native process sample, every 2 s.
    void OnSample(double cpuPct, double ramMb) {
        d.lastCpu = cpuPct;
        d.lastRam = ramMb;
        if (tour == 1) {
            ++d.samples;
            d.cpuSum += cpuPct;
            d.ramPeak = std::max(d.ramPeak, ramMb);
        }
        json::Value line = json::Value::Obj();
        line.Set("tour", tour).Set("cpu", cpuPct).Set("ramMB", ramMb);
        Line("metrics.jsonl", std::move(line));
    }
    // Result of Performance.getMetrics.
    void OnMetrics(const json::Value& result) {
        for (const auto& m : result["metrics"].items) {
            if (tour == 1 && m["name"].Str() == "JSHeapUsedSize") d.heapPeak = std::max(d.heapPeak, m["value"].Num() / 1048576.0);
        }
    }
    // One drain() of recorder.js.
    void OnPage(const json::Value& v) {
        if (!Active() || v.kind != json::Value::Object) return;
        for (const auto& b : v["blocked"].items) {
            OnBlocked("page", b["category"].Str(), b["method"].Str(), b["url"].Str());
        }
        d.lastFps = v["fps"].Num();
        d.liveJank += static_cast<size_t>(v["jank"].Num());
        const std::string path = Lower(v["path"].Str());
        if (tour != 1) return;
        if (!v["hidden"].b) {  // a minimized window draws no frames
            ++d.fpsSamples;
            d.fpsSum += v["fps"].Num();
            d.mutationSum += v["mutationsPerSec"].Num();
        }
        d.jank += static_cast<size_t>(v["jank"].Num());
        d.longTasks += static_cast<size_t>(v["longTasks"].Num());
        d.longMs += v["longMs"].Num();
        d.nodesPeak = std::max(d.nodesPeak, v["nodes"].Num());
        if (path == "/trenches" || path.rfind("/trenches/", 0) == 0) d.trenchesSec += v["seconds"].Num();
        const json::Value& scripts = v["scripts"];
        for (size_t i = 0; i < scripts.keys.size(); ++i) d.scriptMs[StripQueries(scripts.keys[i])] += scripts.items[i].Num();
    }
    void OnBlocked(const std::string& source, const std::string& category, const std::string& method,
                   const std::string& url) {
        if (!Active()) return;
        const std::string clean = StripQueries(url);
        ++d.liveBlocked;
        if (tour == 1) {
            ++d.blockedTotal;
            ++d.blocked[{ category, clean }];
        }
        json::Value line = json::Value::Obj();
        line.Set("tour", tour).Set("source", source).Set("category", category).Set("method", method).Set("url", clean);
        Line("blocked.jsonl", std::move(line));
    }
    void Note(const std::string& text) {
        if (Active()) d.notes.push_back(text);
    }

    void WriteReport() const {
        if (dir.empty()) return;
        std::ofstream(dir / "report.md", std::ios::binary) << BuildReport(d);
        json::Value files = json::Value::Arr();
        auto add = [&files](const std::string& url, Size s) {
            json::Value v = json::Value::Obj();
            v.Set("url", url).Set("chars", s.total).Set("unusedChars", s.unused);
            files.Push(std::move(v));
        };
        for (const auto& [url, c] : d.js) add(url, JsSize(c));
        for (const auto& [url, c] : d.css) add(url, CssSize(c));
        std::ofstream(dir / "raw" / "coverage.json", std::ios::binary) << json::Dump(files);
    }

private:
    struct Pending {
        std::string url, type, mime, initiator;
        double start = 0;
        int status = 0;
        bool cached = false, hidden = false;
    };
    struct Socket { std::string url; bool hidden = false; };

    void Error(const std::string& message, const std::string& session) {
        if (message.empty() || hiddenSessions_.count(session)) return;
        const std::string clean = CleanText(message).substr(0, 300);
        ++d.errorTotal;
        if (d.errors.count(clean) || d.errors.size() < 500) {
            if (++d.errors[clean] == 1) {
                json::Value line = json::Value::Obj();
                line.Set("tour", tour).Set("message", clean);
                Line("errors.jsonl", std::move(line));
            }
        }
    }

    // A short message type such as "trade" or "ping"; never the content itself.
    static std::string MessageType(const std::string& data, const json::Value& parsed) {
        std::string label;
        for (const char* k : { "type", "event", "channel", "method", "op", "action" }) {
            if (parsed[k].kind == json::Value::String) { label = parsed[k].Str(); break; }
        }
        if (label.empty() && data.rfind("42[\"", 0) == 0) label = data.substr(4, data.find('"', 4) - 4);
        if (label.empty()) label = parsed.kind != json::Value::Null ? "json" : "text";
        return CleanText(label).substr(0, 40);
    }

    void Message(const Socket& s, const std::string& data, size_t bytes, bool binary, bool incoming,
                 const std::string& eventName) {
        json::Value parsed;
        const bool isJson = !binary && json::Parse(data, parsed);
        if (!isJson) parsed = json::Value();
        const std::string label = s.hidden ? "(hidden)" : binary ? "binary"
            : !eventName.empty() && eventName != "message" ? CleanText(eventName).substr(0, 40)
            : MessageType(data, parsed);
        ++d.liveMessages;
        if (tour == 1) {
            WsStat& w = d.ws[s.url];
            ++(incoming ? w.in : w.out);
            (incoming ? w.bytesIn : w.bytesOut) += static_cast<double>(bytes);
            auto& t = w.types[w.types.size() < 100 || w.types.count(label) ? label : "(other)"];
            ++t.first;
            t.second += static_cast<double>(bytes);
        }
        json::Value line = json::Value::Obj();
        line.Set("tour", tour).Set("url", s.url).Set("in", incoming).Set("bytes", bytes).Set("kind", label);
        if (tour == 2 && !s.hidden && !binary && data.size() <= 64 * 1024 &&
            samples_[s.url + "|" + label]++ < kWsSamplesPerType) {
            if (isJson) line.Set("sample", parsed);  // Line() scrubs it by field name
            else line.Set("sample", CleanText(data).substr(0, 2048));
        }
        Line("ws.jsonl", std::move(line));
    }

    void Run() {
        for (;;) {
            std::deque<std::pair<std::string, std::string>> batch;
            bool done;
            {
                std::unique_lock<std::mutex> lock(m_);
                cv_.wait(lock, [this] { return done_ || !queue_.empty(); });
                batch.swap(queue_);
                done = done_;
            }
            std::map<std::string, std::string> files;  // one open per file per batch
            for (auto& [file, text] : batch) files[file] += text;
            for (const auto& [file, text] : files) {
                std::ofstream(dir / std::filesystem::path(file), std::ios::binary | std::ios::app) << text;
            }
            if (done) return;
        }
    }

    std::map<std::string, Pending> pending_;
    std::map<std::string, Socket> sockets_;
    std::map<std::string, std::string> sheets_;
    std::set<std::string> savedBodies_, hiddenSessions_;
    std::map<std::string, int> samples_;
    size_t bodyBytes_ = 0, bodyCount_ = 0;

    std::thread thread_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::pair<std::string, std::string>> queue_;
    bool done_ = false;
};

}  // namespace padre
