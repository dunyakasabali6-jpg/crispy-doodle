// capture.h - connects WebView2 / CDP to the Recorder (Windows only).
// While nothing is recorded there are no listeners, no page script and no timer.
#pragma once
#include <windows.h>
#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wrl.h>
#include <WebView2.h>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "recorder.h"

namespace padre {

inline std::string WideToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                      nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                        out.data(), n, nullptr, nullptr);
    return out;
}

inline std::wstring Utf8ToWide(const std::string& text) {
    if (text.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.c_str(),
                                      static_cast<int>(text.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.c_str(),
                        static_cast<int>(text.size()), out.data(), n);
    return out;
}

class Capture {
    template <class T>
    using ComPtr = Microsoft::WRL::ComPtr<T>;
    using Done = std::function<void(const json::Value&)>;
    enum class Phase { Idle, Measure, Audit, Finishing };

public:
    void Init(HWND hwnd, UINT_PTR timerId, const std::wstring& title, ICoreWebView2Environment* env,
              ICoreWebView2* webview, const std::wstring& pageScript) {
        hwnd_ = hwnd;
        timerId_ = timerId;
        title_ = title;
        env_ = env;
        wv_ = webview;
        script_ = pageScript;
    }

    // Two tours: measure (light), then audit (coverage and bodies). Each starts with a reload.
    bool Start(int minutesPerTour) {
        if (phase_ != Phase::Idle || tracing_ || !wv_ || !NewSession()) return false;
        tourMs_ = static_cast<ULONGLONG>(std::clamp(minutesPerTour, 1, 30)) * 60000;
        ticks_ = 0;
        cpuTimes_.clear();
        sampledAt_ = 0;
        BeginTour(Phase::Measure);
        return true;
    }

    // Takes the last numbers, then writes the report.
    void Stop() {
        if (phase_ != Phase::Measure && phase_ != Phase::Audit) return;
        Durations();
        const bool audit = phase_ == Phase::Audit;
        phase_ = Phase::Finishing;
        finishBy_ = GetTickCount64() + 10000;  // a hung page must not block the report
        Drain([this, audit] {
            if (audit) TakeCoverage([this] { Finalize(); });
            else Finalize();
        });
    }

    // The app is closing: write what is already here without waiting for the page.
    // Also releases the WebView2 objects, which must happen before COM shuts down.
    void Shutdown() {
        if (rec_.Active()) {
            if (phase_ != Phase::Idle) {
                Durations();
                rec_.WriteReport();
            }
            if (tracing_) rec_.Append(traceName_, "]}");
        }
        tracing_ = false;
        phase_ = Phase::Idle;
        ++session_;
        Unsubscribe();
        rec_.Stop();
        wv_.Reset();
        env_.Reset();
    }

    bool Trace() {
        if (tracing_ || !wv_ || phase_ == Phase::Finishing) return false;
        if (!rec_.Active() && !NewSession()) return false;
        tracing_ = true;
        traceEnding_ = false;
        traceFirst_ = true;
        traceAt_ = GetTickCount64() + 10000;
        ++traces_;
        traceName_ = "raw/trace-" + std::to_string(traces_) + ".json";
        rec_.Append(traceName_, "{\"traceEvents\":[");
        Call(L"Tracing.start",
             "{\"categories\":\"devtools.timeline,disabled-by-default-devtools.timeline,v8.execute,"
             "blink.user_timing,toplevel\",\"transferMode\":\"ReportEvents\"}");
        message_ = "Tracing for 10 s...";
        return true;
    }

    // Writes the report now and opens its folder. False when there is nothing to show.
    bool Export() {
        if (rec_.dir.empty()) {
            message_ = "Nothing recorded yet.";
            return false;
        }
        if (phase_ != Phase::Idle) {
            Durations();
            rec_.WriteReport();
        }
        message_ = "Saved in " + WideToUtf8(rec_.dir.wstring());
        ShellExecuteW(nullptr, L"open", rec_.dir.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return true;
    }

    // Called once a second while something is being recorded.
    void Tick() {
        const ULONGLONG now = GetTickCount64();
        if (tracing_ && now >= traceAt_) {
            if (!traceEnding_) EndTrace();
            else FinishTrace();  // no answer within 30 s
        }
        if (phase_ == Phase::Measure || phase_ == Phase::Audit) {
            ++ticks_;
            const unsigned s = static_cast<unsigned>((now - tourStart_) / 1000);
            wchar_t clock[32]{};
            swprintf_s(clock, L"  \x25CF REC %02u:%02u", s / 60, s % 60);
            SetWindowTextW(hwnd_, (title_ + clock).c_str());
            if (ticks_ % 2 == 0) Sample();
            if (phase_ == Phase::Audit && ticks_ % 30 == 0) TakeCoverage(nullptr);
            if (ticks_ % 30 == 0) {  // a crash still leaves a recent report
                Durations();
                rec_.WriteReport();
            }
            if (now - tourStart_ >= tourMs_) {
                if (phase_ == Phase::Measure) {
                    Durations();
                    BeginTour(Phase::Audit);
                } else {
                    Stop();
                }
            }
        } else if (phase_ == Phase::Finishing && now >= finishBy_) {
            Finalize();
        }
        if (phase_ == Phase::Idle && !tracing_) {
            CloseIfDone();
            KillTimer(hwnd_, timerId_);
        }
    }

    void OnBlocked(const std::wstring& category, const std::wstring& method, const std::wstring& url) {
        if (phase_ == Phase::Idle) return;
        rec_.OnBlocked("native", WideToUtf8(category), WideToUtf8(method), WideToUtf8(url));
    }
    void OnThumbRewritten() {
        if (phase_ == Phase::Measure) ++rec_.d.thumbsRewritten;
    }
    void Note(const std::string& text) {
        if (phase_ == Phase::Idle) return;
        rec_.Note(text + " (" + std::to_string((GetTickCount64() - tourStart_) / 1000) + " s into tour " +
                  std::to_string(rec_.tour) + ")");
    }

    // Everything the panel shows. Missing values stay null so it can print a dash.
    json::Value Status() const {
        using json::Value;
        const bool on = phase_ == Phase::Measure || phase_ == Phase::Audit;
        const Data& d = rec_.d;
        Value v = Value::Obj();
        v.Set("type", "live").Set("recording", on).Set("busy", on || tracing_ || phase_ == Phase::Finishing)
            .Set("tracing", tracing_).Set("message", message_);
        v.Set("state", phase_ == Phase::Measure ? "Recording: measure tour"
                       : phase_ == Phase::Audit ? "Recording: audit tour"
                       : phase_ == Phase::Finishing ? "Saving..."
                       : tracing_ ? "Tracing..." : "Ready");
        if (!on) return v;
        const double elapsed = (GetTickCount64() - tourStart_) / 1000.0;
        v.Set("tour", rec_.tour).Set("elapsed", elapsed).Set("length", tourMs_ / 1000);
        if (d.lastRam > 0) v.Set("cpu", d.lastCpu).Set("ram", d.lastRam);
        if (d.fpsSamples > 0) v.Set("fps", d.lastFps).Set("jank", d.liveJank);
        v.Set("requestRate", requestRate_).Set("messageRate", messageRate_)
            .Set("bytes", d.liveBytes).Set("blocked", d.liveBlocked);
        std::vector<std::pair<double, std::string>> top;
        for (const auto& [url, s] : d.urls) top.emplace_back(s.bytes, url);
        std::sort(top.rbegin(), top.rend());
        Value list = Value::Arr();
        for (size_t i = 0; i < top.size() && i < 5; ++i) {
            Value item = Value::Obj();
            item.Set("url", top[i].second).Set("bytes", top[i].first);
            list.Push(std::move(item));
        }
        v.Set("top", std::move(list));
        return v;
    }

private:
    bool NewSession() {
        PWSTR desktop = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desktop))) {
            message_ = "The Desktop folder is unavailable.";
            return false;
        }
        SYSTEMTIME st{};
        GetLocalTime(&st);
        wchar_t name[64]{};
        swprintf_s(name, L"PadreTerminal-%04d%02d%02d-%02d%02d%02d", st.wYear, st.wMonth, st.wDay,
                   st.wHour, st.wMinute, st.wSecond);
        const std::filesystem::path folder = std::filesystem::path(desktop) / name;
        CoTaskMemFree(desktop);
        try {
            rec_.Start(folder);
        } catch (const std::exception&) {
            message_ = "Could not create the session folder.";
            return false;
        }
        traces_ = 0;
        message_.clear();
        Subscribe();
        SetTimer(hwnd_, timerId_, 1000, nullptr);
        return true;
    }

    const char* NetworkParams() const {
        // Response bodies need a buffer; only the audit tour pays for one.
        return rec_.tour == 2
            ? "{\"maxTotalBufferSize\":33554432,\"maxResourceBufferSize\":2097152,\"maxPostDataSize\":0}"
            : "{\"maxTotalBufferSize\":0,\"maxResourceBufferSize\":0,\"maxPostDataSize\":0}";
    }
    static constexpr const char* kAutoAttach =
        "{\"autoAttach\":true,\"waitForDebuggerOnStart\":false,\"flatten\":true}";

    void BeginTour(Phase phase) {
        phase_ = phase;
        rec_.BeginTour(phase == Phase::Audit ? 2 : 1);
        tourStart_ = GetTickCount64();
        Call(L"Network.disable");
        Call(L"Network.enable", NetworkParams());
        Call(L"Runtime.enable");
        Call(L"Log.enable");
        Call(L"Performance.enable");
        Call(L"Target.setAutoAttach", kAutoAttach);  // workers and cross-origin iframes
        if (phase == Phase::Audit) {
            Call(L"Profiler.enable");
            Call(L"Profiler.startPreciseCoverage", "{\"callCount\":false,\"detailed\":false}");
            Call(L"DOM.enable");
            Call(L"CSS.enable");
            Call(L"CSS.startRuleUsageTracking");
        }
        if (!scriptId_.empty()) {
            wv_->Reload();
            return;
        }
        const unsigned id = session_;
        const HRESULT hr = wv_->AddScriptToExecuteOnDocumentCreated(
            script_.c_str(),
            Microsoft::WRL::Callback<ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
                [this, id](HRESULT result, PCWSTR scriptId) -> HRESULT {
                    const bool ok = SUCCEEDED(result) && scriptId;
                    if (id != session_) {  // stopped in the meantime
                        if (ok) wv_->RemoveScriptToExecuteOnDocumentCreated(scriptId);
                        return S_OK;
                    }
                    if (ok) scriptId_ = scriptId;
                    wv_->Reload();
                    return S_OK;
                }).Get());
        if (FAILED(hr)) wv_->Reload();
    }

    void Finalize() {
        if (phase_ == Phase::Idle) return;
        phase_ = Phase::Idle;
        ++session_;  // late callbacks are ignored
        if (!scriptId_.empty()) wv_->RemoveScriptToExecuteOnDocumentCreated(scriptId_.c_str());
        scriptId_.clear();
        wv_->ExecuteScript(L"window.__PR&&window.__PR.stop()", nullptr);
        for (const wchar_t* method : { L"Network.disable", L"Runtime.disable", L"Log.disable",
                                       L"Performance.disable", L"Profiler.stopPreciseCoverage", L"Profiler.disable",
                                       L"CSS.stopRuleUsageTracking", L"CSS.disable", L"DOM.disable" }) {
            Call(method);
        }
        Call(L"Target.setAutoAttach", "{\"autoAttach\":false,\"waitForDebuggerOnStart\":false,\"flatten\":true}");
        rec_.WriteReport();
        message_ = "Report saved in " + WideToUtf8(rec_.dir.wstring());
        SetWindowTextW(hwnd_, (title_ + L"  - report saved to Desktop").c_str());
        if (tracing_) EndTrace();
        CloseIfDone();
    }

    void CloseIfDone() {
        if (phase_ != Phase::Idle || tracing_) return;
        Unsubscribe();
        rec_.Stop();
    }

    void EndTrace() {
        if (traceEnding_) return;
        traceEnding_ = true;
        traceAt_ = GetTickCount64() + 30000;
        Call(L"Tracing.end");
    }

    void FinishTrace() {
        if (!tracing_) return;
        tracing_ = false;
        rec_.Append(traceName_, "]}");
        if (phase_ == Phase::Idle) message_ = "Saved in " + WideToUtf8(rec_.dir.wstring());
        // Tick() closes the session: listeners must not be removed from inside their own call.
    }

    void Subscribe() {
        if (!receivers_.empty()) return;
        for (const wchar_t* name : {
                 L"Network.requestWillBeSent", L"Network.responseReceived", L"Network.requestServedFromCache",
                 L"Network.loadingFinished", L"Network.loadingFailed", L"Network.webSocketCreated",
                 L"Network.webSocketFrameReceived", L"Network.webSocketFrameSent",
                 L"Network.eventSourceMessageReceived", L"Runtime.exceptionThrown", L"Runtime.consoleAPICalled",
                 L"Log.entryAdded", L"Target.attachedToTarget", L"CSS.styleSheetAdded",
                 L"Tracing.dataCollected", L"Tracing.tracingComplete" }) {
            ComPtr<ICoreWebView2DevToolsProtocolEventReceiver> receiver;
            EventRegistrationToken token{};
            if (FAILED(wv_->GetDevToolsProtocolEventReceiver(name, &receiver)) || !receiver) continue;
            receiver->add_DevToolsProtocolEventReceived(
                Microsoft::WRL::Callback<ICoreWebView2DevToolsProtocolEventReceivedEventHandler>(
                    [this, method = WideToUtf8(name)](
                        ICoreWebView2*, ICoreWebView2DevToolsProtocolEventReceivedEventArgs* args) -> HRESULT {
                        LPWSTR raw = nullptr;
                        if (FAILED(args->get_ParameterObjectAsJson(&raw)) || !raw) return S_OK;
                        json::Value params;
                        const bool ok = json::Parse(WideToUtf8(raw), params);
                        CoTaskMemFree(raw);
                        std::string session;
                        ComPtr<ICoreWebView2DevToolsProtocolEventReceivedEventArgs2> args2;
                        LPWSTR sid = nullptr;
                        if (SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(&args2))) && args2 &&
                            SUCCEEDED(args2->get_SessionId(&sid)) && sid) {
                            session = WideToUtf8(sid);
                            CoTaskMemFree(sid);
                        }
                        if (ok) OnCdp(method, params, session);
                        return S_OK;
                    }).Get(),
                &token);
            receivers_.emplace_back(receiver, token);
        }
    }

    void Unsubscribe() {
        for (auto& [receiver, token] : receivers_) receiver->remove_DevToolsProtocolEventReceived(token);
        receivers_.clear();
    }

    void OnCdp(const std::string& method, const json::Value& params, const std::string& session) {
        if (method == "Tracing.tracingComplete") return FinishTrace();
        if (method == "Tracing.dataCollected") {
            if (!tracing_) return;
            std::string chunk;
            for (json::Value event : params["value"].items) {
                ScrubJson(event);
                if (!traceFirst_) chunk += ',';
                traceFirst_ = false;
                chunk += json::Dump(event);
            }
            rec_.Append(traceName_, std::move(chunk));
            return;
        }
        if (phase_ == Phase::Idle) return;
        const BodyRequest body = rec_.OnEvent(method, params, session);
        if (method == "Target.attachedToTarget") {
            const std::string child = params["sessionId"].Str();
            Call(L"Network.enable", NetworkParams(), child);
            Call(L"Runtime.enable", "{}", child);
            Call(L"Target.setAutoAttach", kAutoAttach, child);
        }
        if (body.wanted) {
            json::Value p = json::Value::Obj();
            p.Set("requestId", body.requestId);
            Call(L"Network.getResponseBody", json::Dump(p), session,
                 [this, body](const json::Value& result) { rec_.OnBody(body, result); });
        }
    }

    // done always runs (with null on failure) unless the recording has ended.
    void Call(const wchar_t* method, const std::string& params = "{}", const std::string& session = {},
              Done done = nullptr) {
        ComPtr<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler> handler;
        if (done) {
            handler = Microsoft::WRL::Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
                [this, id = session_, done](HRESULT hr, PCWSTR result) -> HRESULT {
                    json::Value v;
                    if (SUCCEEDED(hr) && result) json::Parse(WideToUtf8(result), v);
                    if (id == session_) done(v);
                    return S_OK;
                });
        }
        HRESULT hr = E_NOINTERFACE;
        if (session.empty()) {
            hr = wv_->CallDevToolsProtocolMethod(method, Utf8ToWide(params).c_str(), handler.Get());
        } else {
            ComPtr<ICoreWebView2_11> wv11;
            if (SUCCEEDED(wv_.As(&wv11)) && wv11) {
                hr = wv11->CallDevToolsProtocolMethodForSession(Utf8ToWide(session).c_str(), method,
                                                                Utf8ToWide(params).c_str(), handler.Get());
            }
        }
        if (FAILED(hr) && done) done(json::Value());
    }

    void Drain(std::function<void()> done) {
        const HRESULT hr = wv_->ExecuteScript(
            L"window.__PR?window.__PR.drain():null",
            Microsoft::WRL::Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
                [this, id = session_, done](HRESULT result, PCWSTR text) -> HRESULT {
                    if (id != session_) return S_OK;
                    json::Value v;
                    if (SUCCEEDED(result) && text && json::Parse(WideToUtf8(text), v)) rec_.OnPage(v);
                    if (done) done();
                    return S_OK;
                }).Get());
        if (FAILED(hr) && done) done();
    }

    // Precise coverage resets on every take; the Recorder merges the results.
    void TakeCoverage(std::function<void()> done) {
        Call(L"Profiler.takePreciseCoverage", "{}", {}, [this, done](const json::Value& js) {
            rec_.OnJsCoverage(js);
            Call(L"CSS.takeCoverageDelta", "{}", {}, [this, done](const json::Value& css) {
                rec_.OnCssCoverage(css);
                if (done) done();
            });
        });
    }

    void Sample() {
        ComPtr<ICoreWebView2Environment8> env8;
        ComPtr<ICoreWebView2ProcessInfoCollection> list;
        if (env_ && SUCCEEDED(env_.As(&env8)) && env8 && SUCCEEDED(env8->GetProcessInfos(&list)) && list) {
            UINT count = 0;
            list->get_Count(&count);
            std::map<DWORD, ULONGLONG> times;
            ULONGLONG used = 0;
            double ram = 0;
            for (UINT i = 0; i < count; ++i) {
                ComPtr<ICoreWebView2ProcessInfo> info;
                INT32 pid = 0;
                if (FAILED(list->GetValueAtIndex(i, &info)) || !info || FAILED(info->get_ProcessId(&pid))) continue;
                HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE,
                                       static_cast<DWORD>(pid));
                if (!h) continue;
                PROCESS_MEMORY_COUNTERS mem{};
                if (GetProcessMemoryInfo(h, &mem, sizeof(mem))) ram += mem.WorkingSetSize / 1048576.0;
                FILETIME created{}, exited{}, kernel{}, user{};
                if (GetProcessTimes(h, &created, &exited, &kernel, &user)) {
                    const DWORD key = static_cast<DWORD>(pid);
                    times[key] = ((static_cast<ULONGLONG>(kernel.dwHighDateTime) << 32) | kernel.dwLowDateTime) +
                                 ((static_cast<ULONGLONG>(user.dwHighDateTime) << 32) | user.dwLowDateTime);
                    const auto before = cpuTimes_.find(key);  // new processes start at the next sample
                    if (before != cpuTimes_.end() && times[key] >= before->second) used += times[key] - before->second;
                }
                CloseHandle(h);
            }
            const ULONGLONG now = GetTickCount64();
            SYSTEM_INFO si{};
            GetSystemInfo(&si);
            if (sampledAt_ && now > sampledAt_) {
                const double seconds = (now - sampledAt_) / 1000.0;
                // FILETIME counts 100 ns units; the result is a share of all cores.
                rec_.OnSample(used / 100000.0 / seconds / si.dwNumberOfProcessors, ram);
                requestRate_ = (rec_.d.liveRequests - std::min(seenRequests_, rec_.d.liveRequests)) / seconds;
                messageRate_ = (rec_.d.liveMessages - std::min(seenMessages_, rec_.d.liveMessages)) / seconds;
            }
            seenRequests_ = rec_.d.liveRequests;
            seenMessages_ = rec_.d.liveMessages;
            sampledAt_ = now;
            cpuTimes_ = std::move(times);
        }
        Call(L"Performance.getMetrics", "{}", {}, [this](const json::Value& v) { rec_.OnMetrics(v); });
        Drain(nullptr);
    }

    void Durations() {
        const double seconds = (GetTickCount64() - tourStart_) / 1000.0;
        if (phase_ == Phase::Measure) rec_.d.measureSec = seconds;
        else if (phase_ == Phase::Audit) rec_.d.auditSec = seconds;
    }

    HWND hwnd_ = nullptr;
    UINT_PTR timerId_ = 0;
    std::wstring title_, script_, scriptId_;
    ComPtr<ICoreWebView2Environment> env_;
    ComPtr<ICoreWebView2> wv_;
    std::vector<std::pair<ComPtr<ICoreWebView2DevToolsProtocolEventReceiver>, EventRegistrationToken>> receivers_;
    Recorder rec_;
    Phase phase_ = Phase::Idle;
    unsigned session_ = 0, ticks_ = 0;
    ULONGLONG tourStart_ = 0, tourMs_ = 180000, finishBy_ = 0, sampledAt_ = 0, traceAt_ = 0;
    std::map<DWORD, ULONGLONG> cpuTimes_;
    size_t seenRequests_ = 0, seenMessages_ = 0;
    double requestRate_ = 0, messageRate_ = 0;
    bool tracing_ = false, traceEnding_ = false, traceFirst_ = true;
    int traces_ = 0;
    std::string traceName_, message_;
};

}  // namespace padre
