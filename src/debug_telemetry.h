// debug_telemetry.h - WebView2 + CDP + Native Process izleme ve Tracing modulu.
// Veri gizliligi: Cookie, auth token ve WebSocket payload icerikleri ASLA yazilmaz.
#pragma once

#include <windows.h>
#include <psapi.h>
#include <wrl.h>
#include <WebView2.h>

#include "logic.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace padre {

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace telem_util {

inline std::string ToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                      nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                        out.data(), n, nullptr, nullptr);
    return out;
}

inline std::wstring FromUtf8(const std::string& text) {
    if (text.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                      nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                        out.data(), n);
    return out;
}

inline std::string JsonEscape(const std::string& s) {
    std::string out = "\"";
    out.reserve(s.size() + 8);
    for (unsigned char ch : s) {
        switch (ch) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    char buf[7]{};
                    snprintf(buf, sizeof(buf), "\\u%04X", static_cast<unsigned int>(ch));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(ch));
                }
        }
    }
    out.push_back('"');
    return out;
}

inline std::string JsonEscapeW(const std::wstring& s) {
    return JsonEscape(ToUtf8(s));
}

inline bool ExtractJsonStringField(const std::string& json, const char* key, std::string& out) {
    const std::string needle = std::string("\"") + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return false;
    pos += needle.size();
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == ':')) ++pos;
    if (pos >= json.size() || json[pos] != '"') return false;
    ++pos;
    out.clear();
    while (pos < json.size()) {
        const char ch = json[pos++];
        if (ch == '"') return true;
        if (ch == '\\' && pos < json.size()) {
            const char esc = json[pos++];
            switch (esc) {
                case '"':  out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/'); break;
                case 'n':  out.push_back(' '); break;
                case 'r':  out.push_back(' '); break;
                case 't':  out.push_back(' '); break;
                default:   out.push_back(esc); break;
            }
        } else {
            out.push_back(ch);
        }
    }
    return false;
}

// Yalnizca "payloadData" uzunlugunu olcer; icerigi KOPYALAMAZ / LOGLAMAZ.
inline size_t MeasureJsonStringFieldLength(const std::string& json, const char* key) {
    const std::string needle = std::string("\"") + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return 0;
    pos += needle.size();
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == ':')) ++pos;
    if (pos >= json.size() || json[pos] != '"') return 0;
    ++pos;
    size_t len = 0;
    while (pos < json.size()) {
        const char ch = json[pos++];
        if (ch == '"') return len;
        if (ch == '\\' && pos < json.size()) {
            ++pos;
            ++len;
        } else {
            ++len;
        }
    }
    return len;
}

inline bool ExtractJsonArrayInner(const std::string& json, const char* key,
                                  size_t& outStart, size_t& outLen) {
    const std::string needle = std::string("\"") + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return false;
    pos += needle.size();
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == ':')) ++pos;
    if (pos >= json.size() || json[pos] != '[') return false;
    const size_t start = ++pos;
    int depth = 1;
    bool inStr = false;
    while (pos < json.size()) {
        const char ch = json[pos++];
        if (inStr) {
            if (ch == '\\' && pos < json.size()) ++pos;
            else if (ch == '"') inStr = false;
            continue;
        }
        if (ch == '"') inStr = true;
        else if (ch == '[') ++depth;
        else if (ch == ']') {
            --depth;
            if (depth == 0) {
                outStart = start;
                outLen = (pos - 1 > start) ? (pos - 1 - start) : 0;
                return true;
            }
        }
    }
    return false;
}

inline void ParseCdpMetrics(const std::string& json, std::map<std::string, double>& out) {
    out.clear();
    size_t pos = 0;
    while ((pos = json.find("\"name\"", pos)) != std::string::npos) {
        std::string name;
        const size_t nameObjStart = pos;
        pos += 6;
        while (pos < json.size() && (json[pos] == ' ' || json[pos] == ':')) ++pos;
        if (pos >= json.size() || json[pos] != '"') continue;
        ++pos;
        while (pos < json.size() && json[pos] != '"') name.push_back(json[pos++]);
        const size_t valKey = json.find("\"value\"", pos);
        if (valKey == std::string::npos || valKey - nameObjStart > 128) continue;
        size_t vp = valKey + 7;
        while (vp < json.size() && (json[vp] == ' ' || json[vp] == ':')) ++vp;
        double v = 0.0;
        const auto res = std::from_chars(json.data() + vp, json.data() + json.size(),
                                         v, std::chars_format::general);
        if (res.ec == std::errc{}) out[name] = v;
        pos = vp;
    }
}

inline std::wstring NowStamp() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[32]{};
    swprintf_s(buf, L"%04d%02d%02d-%02d%02d%02d",
               static_cast<int>(st.wYear), static_cast<int>(st.wMonth), static_cast<int>(st.wDay),
               static_cast<int>(st.wHour), static_cast<int>(st.wMinute), static_cast<int>(st.wSecond));
    return buf;
}

inline std::string IsoTimestamp() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char buf[40]{};
    snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d.%03d",
             static_cast<int>(st.wYear), static_cast<int>(st.wMonth), static_cast<int>(st.wDay),
             static_cast<int>(st.wHour), static_cast<int>(st.wMinute),
             static_cast<int>(st.wSecond), static_cast<int>(st.wMilliseconds));
    return buf;
}

inline unsigned long long FileTimeToU64(const FILETIME& ft) {
    return (static_cast<unsigned long long>(ft.dwHighDateTime) << 32) |
           static_cast<unsigned long long>(ft.dwLowDateTime);
}

inline const char* ProcessKindName(COREWEBVIEW2_PROCESS_KIND kind) {
    switch (kind) {
        case COREWEBVIEW2_PROCESS_KIND_BROWSER:        return "browser";
        case COREWEBVIEW2_PROCESS_KIND_RENDERER:       return "renderer";
        case COREWEBVIEW2_PROCESS_KIND_UTILITY:        return "utility";
        case COREWEBVIEW2_PROCESS_KIND_SANDBOX_HELPER: return "sandbox";
        case COREWEBVIEW2_PROCESS_KIND_GPU:            return "gpu";
        case COREWEBVIEW2_PROCESS_KIND_PPAPI_PLUGIN:   return "ppapi_plugin";
        case COREWEBVIEW2_PROCESS_KIND_PPAPI_BROKER:   return "ppapi_broker";
        default:                                       return "other";
    }
}

}  // namespace telem_util

class DebugTelemetry {
public:
    using LogFn = std::function<void(const std::wstring&)>;

    void Init(const std::wstring& appDir, const Options& opt, HWND mainHwnd, LogFn logFn) {
        appDir_ = appDir;
        opt_ = opt;
        mainHwnd_ = mainHwnd;
        logFn_ = std::move(logFn);
        jsonlPath_ = appDir_ + L"\\debug-telemetry.jsonl";
        if (opt_.debug) RotateFileIfLarge(jsonlPath_, 4ULL << 20, appDir_ + L"\\debug-telemetry.old.jsonl");
    }

    void AttachEnvironment(ICoreWebView2Environment* env) {
        env_ = env;
        if (!env_) return;

        ComPtr<ICoreWebView2Environment11> env11;
        if (SUCCEEDED(env_->QueryInterface(IID_PPV_ARGS(&env11))) && env11) {
            LPWSTR folder = nullptr;
            if (SUCCEEDED(env11->get_FailureReportFolderPath(&folder)) && folder) {
                failureReportFolder_ = folder;
                CoTaskMemFree(folder);
                if (opt_.debug) Log(L"DIAG: minidump klasörü = " + failureReportFolder_);
            }
        }

        ComPtr<ICoreWebView2Environment8> env8;
        if (opt_.debug && SUCCEEDED(env_->QueryInterface(IID_PPV_ARGS(&env8))) && env8) {
            env8->add_ProcessInfosChanged(
                Callback<ICoreWebView2ProcessInfosChangedEventHandler>(
                    [this](ICoreWebView2Environment*, IUnknown*) -> HRESULT {
                        SampleProcesses(false);
                        return S_OK;
                    }).Get(),
                nullptr);
        }
    }

    void AttachWebView(ICoreWebView2* webview) {
        wv_ = webview;
        if (!wv_) return;

        if (opt_.debug) {
            ComPtr<ICoreWebView2_2> wv2;
            if (SUCCEEDED(wv_->QueryInterface(IID_PPV_ARGS(&wv2))) && wv2) {
                wv2->add_WebResourceResponseReceived(
                    Callback<ICoreWebView2WebResourceResponseReceivedEventHandler>(
                        [this](ICoreWebView2*,
                               ICoreWebView2WebResourceResponseReceivedEventArgs* args) -> HRESULT {
                            ComPtr<ICoreWebView2WebResourceResponseView> resp;
                            int status = 0;
                            if (SUCCEEDED(args->get_Response(&resp)) && resp &&
                                SUCCEEDED(resp->get_StatusCode(&status))) {
                                ++httpResponses_;
                                if (status >= 400) {
                                    ++httpErrors_;
                                    ComPtr<ICoreWebView2WebResourceRequest> req;
                                    LPWSTR uri = nullptr;
                                    std::wstring safeUrl;
                                    if (SUCCEEDED(args->get_Request(&req)) && req &&
                                        SUCCEEDED(req->get_Uri(&uri)) && uri) {
                                        safeUrl = RedactUrl(uri);
                                        CoTaskMemFree(uri);
                                    }
                                    WriteEvent("http_error",
                                        "{\"status\":" + std::to_string(status) +
                                        ",\"url\":" + telem_util::JsonEscapeW(safeUrl) + "}");
                                }
                            }
                            return S_OK;
                        }).Get(),
                    nullptr);
            }
        }

        if (!opt_.debug && !opt_.trace) return;

        CallCdp(L"Performance.enable", L"{}");
        CallCdp(L"Runtime.enable", L"{}");
        SubscribeCdp(L"Runtime.exceptionThrown", [this](const std::string& json) {
            ++jsExceptions_;
            if (jsExceptions_ > 200) return;
            std::string desc, detail;
            telem_util::ExtractJsonStringField(json, "text", desc);
            if (telem_util::ExtractJsonStringField(json, "description", detail) && !detail.empty()) {
                desc = detail;
            }
            const std::wstring safe = RedactSecrets(telem_util::FromUtf8(desc));
            Log(L"JS EXCEPTION: " + safe);
            WriteEvent("js_exception", "{\"msg\":" + telem_util::JsonEscapeW(safe) + "}");
        });
        SubscribeCdp(L"Runtime.consoleAPICalled", [this](const std::string& json) {
            std::string level;
            telem_util::ExtractJsonStringField(json, "type", level);
            if (level != "error" && level != "warning") return;
            if (++consoleWarnings_ > 200) return;
            std::string val;
            telem_util::ExtractJsonStringField(json, "value", val);
            if (val.empty()) telem_util::ExtractJsonStringField(json, "description", val);
            const std::wstring safe = RedactSecrets(telem_util::FromUtf8(val));
            WriteEvent("console",
                       "{\"level\":" + telem_util::JsonEscape(level) +
                       ",\"msg\":" + telem_util::JsonEscapeW(safe) + "}");
        });

        CallCdp(L"Log.enable", L"{}");
        SubscribeCdp(L"Log.entryAdded", [this](const std::string& json) {
            if (++browserLogEntries_ > 300) return;
            std::string level, source, text, url;
            telem_util::ExtractJsonStringField(json, "level", level);
            telem_util::ExtractJsonStringField(json, "source", source);
            telem_util::ExtractJsonStringField(json, "text", text);
            telem_util::ExtractJsonStringField(json, "url", url);
            const std::wstring safeText = RedactSecrets(telem_util::FromUtf8(text));
            const std::wstring safeUrl = url.empty() ? L"" : RedactUrl(telem_util::FromUtf8(url));
            WriteEvent("browser_log",
                       "{\"level\":" + telem_util::JsonEscape(level) +
                       ",\"source\":" + telem_util::JsonEscape(source) +
                       ",\"text\":" + telem_util::JsonEscapeW(safeText) +
                       ",\"url\":" + telem_util::JsonEscapeW(safeUrl) + "}");
        });

        if (opt_.debugNetwork) {
            CallCdp(L"Network.enable",
                    L"{\"maxTotalBufferSize\":0,\"maxResourceBufferSize\":0,\"maxPostDataSize\":0}");
            SubscribeCdp(L"Network.requestWillBeSent", [this](const std::string&) {
                ++netRequests_;
            });
            SubscribeCdp(L"Network.loadingFailed", [this](const std::string& json) {
                ++netFailed_;
                std::string errText, type;
                telem_util::ExtractJsonStringField(json, "errorText", errText);
                telem_util::ExtractJsonStringField(json, "type", type);
                if (errText != "net::ERR_ABORTED") {
                    WriteEvent("net_failed",
                               "{\"type\":" + telem_util::JsonEscape(type) +
                               ",\"err\":" + telem_util::JsonEscape(errText) + "}");
                }
            });
            SubscribeCdp(L"Network.webSocketCreated", [this](const std::string& json) {
                std::string reqId, url;
                telem_util::ExtractJsonStringField(json, "requestId", reqId);
                telem_util::ExtractJsonStringField(json, "url", url);
                const std::wstring safeUrl = RedactUrl(telem_util::FromUtf8(url));
                wsUrls_[reqId] = telem_util::ToUtf8(safeUrl);
                WriteEvent("ws_open", "{\"url\":" + telem_util::JsonEscapeW(safeUrl) + "}");
            });
            SubscribeCdp(L"Network.webSocketClosed", [this](const std::string& json) {
                std::string reqId;
                telem_util::ExtractJsonStringField(json, "requestId", reqId);
                const auto it = wsUrls_.find(reqId);
                if (it != wsUrls_.end()) {
                    WriteEvent("ws_close", "{\"url\":" + telem_util::JsonEscape(it->second) + "}");
                    wsUrls_.erase(it);
                }
            });
            SubscribeCdp(L"Network.webSocketFrameReceived", [this](const std::string& json) {
                ++wsFramesRecv_;
                wsBytesRecv_ += telem_util::MeasureJsonStringFieldLength(json, "payloadData");
            });
            SubscribeCdp(L"Network.webSocketFrameSent", [this](const std::string& json) {
                ++wsFramesSent_;
                wsBytesSent_ += telem_util::MeasureJsonStringFieldLength(json, "payloadData");
            });
        }

        SubscribeCdp(L"Tracing.dataCollected", [this](const std::string& json) {
            OnTraceDataCollected(json);
        });
        SubscribeCdp(L"Tracing.tracingComplete", [this](const std::string&) {
            OnTraceComplete();
        });

        Log(L"DIAG: CDP aktif (perf=1, runtime=1, log=1, net=" +
            std::to_wstring(opt_.debugNetwork ? 1 : 0) + L", profile=" +
            std::to_wstring(opt_.profile ? 1 : 0) + L")");

        if (opt_.trace) StartTrace();
    }

    void RecordBlocked(BlockCategory cat) {
        if (cat == BlockCategory::None || cat == BlockCategory::Count_) return;
        ++totalBlocked_;
        ++blockedByCategory_[static_cast<size_t>(cat)];
    }

    void RecordThumbRewritten() {
        ++thumbsRewritten_;
    }

    void OnProcessFailed(const std::wstring& detail) {
        WriteEvent("process_failed",
                   "{\"detail\":" + telem_util::JsonEscapeW(detail) +
                   ",\"dumpDir\":" + telem_util::JsonEscapeW(failureReportFolder_) + "}");
        if (!failureReportFolder_.empty()) {
            Log(L"DIAG: olası minidump klasörü -> " + failureReportFolder_);
        }
    }

    void Tick() {
        if (!opt_.debug) return;
        SampleProcesses(true);
        SampleCdpMetrics();
        if (opt_.profile) PullInPageProfiler(false);
    }

    void ToggleTrace() {
        if (tracingActive_) StopTrace();
        else StartTrace();
    }

    void TriggerGarbageCollection() {
        if (!wv_) return;
        CallCdp(L"HeapProfiler.collectGarbage", L"{}");
        Log(L"DIAG: HeapProfiler.collectGarbage tetiklendi");
    }

    void OpenTaskManager() {
        if (!wv_) return;
        ComPtr<ICoreWebView2_6> wv6;
        if (SUCCEEDED(wv_->QueryInterface(IID_PPV_ARGS(&wv6))) && wv6) {
            wv6->OpenTaskManagerWindow();
            Log(L"DIAG: Browser Task Manager açıldı");
        }
    }

    void ExportDump() {
        SampleProcesses(false);
        const std::wstring path = appDir_ + L"\\telemetry-dump-" + telem_util::NowStamp() + L".json";
        std::ofstream f(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
        if (!f.good()) {
            Log(L"DIAG: döküm yazılamadı: " + path);
            return;
        }
        const std::string dump = BuildFullDumpJson();
        f.write(dump.data(), static_cast<std::streamsize>(dump.size()));
        f.close();
        Log(L"DIAG: telemetri dökümü yazıldı -> " + path + L" (" +
            std::to_wstring(dump.size()) + L" bayt)");
        WriteEvent("dump_exported", "{\"path\":" + telem_util::JsonEscapeW(path) + "}");
        if (opt_.profile) PullInPageProfiler(true);
    }

    void Shutdown() {
        if (tracingActive_) {
            tracingActive_ = false;
            CloseTraceStream();
        }
        if (opt_.debug || totalBlocked_ > 0 || thumbsRewritten_ > 0) {
            Log(L"DIAG özet: engellenen=" + std::to_wstring(totalBlocked_) +
                L" (" + telem_util::FromUtf8(FormatBlockedCounts()) + L")" +
                L"  thumbRewrite=" + std::to_wstring(thumbsRewritten_) +
                L"  httpResp=" + std::to_wstring(httpResponses_) +
                L"  httpErr=" + std::to_wstring(httpErrors_) +
                L"  jsErr=" + std::to_wstring(jsExceptions_) +
                L"  wsRxFrames=" + std::to_wstring(wsFramesRecv_) +
                L"  wsRxKB=" + std::to_wstring(wsBytesRecv_ / 1024));
        }
    }

private:
    struct CpuPrev {
        unsigned long long procTime100ns = 0;
        ULONGLONG wallTickMs = 0;
    };

    void Log(const std::wstring& msg) {
        if (logFn_) logFn_(msg);
    }

    void RotateFileIfLarge(const std::wstring& path, ULONGLONG maxBytes, const std::wstring& oldPath) {
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
            const ULONGLONG size = (static_cast<ULONGLONG>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
            if (size > maxBytes) {
                MoveFileExW(path.c_str(), oldPath.c_str(), MOVEFILE_REPLACE_EXISTING);
            }
        }
    }

    void WriteEvent(const char* type, const std::string& payloadJson) {
        if (!opt_.debug || jsonlPath_.empty()) return;
        std::string line = "{\"ts\":" + telem_util::JsonEscape(telem_util::IsoTimestamp()) +
                           ",\"type\":" + telem_util::JsonEscape(type) +
                           ",\"data\":" + payloadJson + "}\r\n";
        HANDLE h = CreateFileW(jsonlPath_.c_str(), FILE_APPEND_DATA,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return;
        DWORD written = 0;
        WriteFile(h, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
        CloseHandle(h);
    }

    void CallCdp(const wchar_t* method, const wchar_t* paramsJson) {
        if (!wv_) return;
        wv_->CallDevToolsProtocolMethod(method, paramsJson, nullptr);
    }

    void SubscribeCdp(const wchar_t* eventName, std::function<void(const std::string&)> handler) {
        if (!wv_) return;
        ComPtr<ICoreWebView2DevToolsProtocolEventReceiver> receiver;
        if (FAILED(wv_->GetDevToolsProtocolEventReceiver(eventName, &receiver)) || !receiver) {
            return;
        }
        EventRegistrationToken token{};
        receiver->add_DevToolsProtocolEventReceived(
            Callback<ICoreWebView2DevToolsProtocolEventReceivedEventHandler>(
                [handler = std::move(handler)](ICoreWebView2*,
                                               ICoreWebView2DevToolsProtocolEventReceivedEventArgs* args) -> HRESULT {
                    LPWSTR raw = nullptr;
                    if (SUCCEEDED(args->get_ParameterObjectAsJson(&raw)) && raw) {
                        handler(telem_util::ToUtf8(raw));
                        CoTaskMemFree(raw);
                    }
                    return S_OK;
                }).Get(),
            &token);
        receivers_.push_back(receiver);
    }

    void SampleProcesses(bool emitJsonl) {
        if (!env_) return;
        ComPtr<ICoreWebView2Environment8> env8;
        if (FAILED(env_->QueryInterface(IID_PPV_ARGS(&env8))) || !env8) return;

        ComPtr<ICoreWebView2ProcessInfoCollection> col;
        if (FAILED(env8->GetProcessInfos(&col)) || !col) return;

        UINT count = 0;
        col->get_Count(&count);
        const ULONGLONG nowMs = GetTickCount64();

        std::string procsJson = "[";
        double totalWsMb = 0.0;
        double totalPrivMb = 0.0;
        for (UINT i = 0; i < count; ++i) {
            ComPtr<ICoreWebView2ProcessInfo> info;
            if (FAILED(col->GetValueAtIndex(i, &info)) || !info) continue;
            INT32 pid = 0;
            COREWEBVIEW2_PROCESS_KIND kind{};
            info->get_ProcessId(&pid);
            info->get_Kind(&kind);

            double wsMb = 0.0, privMb = 0.0, cpuPct = 0.0;
            HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ,
                                       FALSE, static_cast<DWORD>(pid));
            if (!hProc) {
                hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,
                                    FALSE, static_cast<DWORD>(pid));
            }
            if (hProc) {
                PROCESS_MEMORY_COUNTERS_EX pmc{};
                pmc.cb = sizeof(pmc);
                if (GetProcessMemoryInfo(hProc, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc),
                                         sizeof(pmc))) {
                    wsMb = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
                    privMb = static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);
                }
                FILETIME cTime{}, eTime{}, kTime{}, uTime{};
                if (GetProcessTimes(hProc, &cTime, &eTime, &kTime, &uTime)) {
                    const unsigned long long total =
                        telem_util::FileTimeToU64(kTime) + telem_util::FileTimeToU64(uTime);
                    auto& prev = cpuPrev_[static_cast<DWORD>(pid)];
                    if (prev.wallTickMs > 0 && nowMs > prev.wallTickMs && total >= prev.procTime100ns) {
                        const double procMs = static_cast<double>(total - prev.procTime100ns) / 10000.0;
                        const double wallMs = static_cast<double>(nowMs - prev.wallTickMs);
                        cpuPct = (procMs / wallMs) * 100.0;
                    }
                    prev.procTime100ns = total;
                    prev.wallTickMs = nowMs;
                }
                CloseHandle(hProc);
            }
            totalWsMb += wsMb;
            totalPrivMb += privMb;

            if (i > 0) procsJson += ",";
            char item[220]{};
            snprintf(item, sizeof(item),
                     "{\"pid\":%d,\"kind\":\"%s\",\"wsMB\":%.1f,\"privMB\":%.1f,\"cpuPct\":%.1f}",
                     static_cast<int>(pid), telem_util::ProcessKindName(kind),
                     wsMb, privMb, cpuPct);
            procsJson += item;
        }
        procsJson += "]";
        lastProcessesJson_ = procsJson;
        lastTotalWsMb_ = totalWsMb;
        lastTotalPrivMb_ = totalPrivMb;

        if (emitJsonl) {
            char summary[160]{};
            snprintf(summary, sizeof(summary),
                     "{\"count\":%u,\"totalWsMB\":%.1f,\"totalPrivMB\":%.1f,\"procs\":",
                     count, totalWsMb, totalPrivMb);
            WriteEvent("processes", std::string(summary) + procsJson + "}");
        }
    }

    void SampleCdpMetrics() {
        if (!wv_) return;
        wv_->CallDevToolsProtocolMethod(
            L"Performance.getMetrics", L"{}",
            Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
                [this](HRESULT hr, PCWSTR resultJson) -> HRESULT {
                    if (FAILED(hr) || !resultJson) return S_OK;
                    const std::string json = telem_util::ToUtf8(resultJson);
                    std::map<std::string, double> cur;
                    telem_util::ParseCdpMetrics(json, cur);
                    if (cur.empty()) return S_OK;

                    const double dLayout = cur["LayoutCount"] - prevMetrics_["LayoutCount"];
                    const double dRecalc = cur["RecalcStyleCount"] - prevMetrics_["RecalcStyleCount"];
                    const double dScriptMs = (cur["ScriptDuration"] - prevMetrics_["ScriptDuration"]) * 1000.0;
                    const double dTaskMs = (cur["TaskDuration"] - prevMetrics_["TaskDuration"]) * 1000.0;
                    const double heapUsedMb = cur["JSHeapUsedSize"] / (1024.0 * 1024.0);
                    const double heapTotalMb = cur["JSHeapTotalSize"] / (1024.0 * 1024.0);

                    char buf[560]{};
                    snprintf(buf, sizeof(buf),
                             "{\"nodes\":%.0f,\"listeners\":%.0f,\"layoutObjects\":%.0f,"
                             "\"heapUsedMB\":%.2f,\"heapTotalMB\":%.2f,"
                             "\"detachedScripts\":%.0f,\"workers\":%.0f,"
                             "\"dLayoutCount\":%.0f,\"dRecalcStyleCount\":%.0f,"
                             "\"dScriptMs\":%.1f,\"dTaskMs\":%.1f,"
                             "\"blocked\":%llu,\"thumbRewrite\":%llu,"
                             "\"wsRxFrames\":%llu,\"wsRxKB\":%.1f}",
                             cur["Nodes"], cur["JSEventListeners"], cur["LayoutObjects"],
                             heapUsedMb, heapTotalMb,
                             cur["DetachedScriptStates"], cur["WorkerGlobalScopes"],
                             prevMetrics_.empty() ? 0.0 : dLayout,
                             prevMetrics_.empty() ? 0.0 : dRecalc,
                             prevMetrics_.empty() ? 0.0 : dScriptMs,
                             prevMetrics_.empty() ? 0.0 : dTaskMs,
                             totalBlocked_, thumbsRewritten_, wsFramesRecv_,
                             static_cast<double>(wsBytesRecv_) / 1024.0);
                    lastMetricsSummaryJson_ = buf;
                    prevMetrics_ = std::move(cur);
                    WriteEvent("cdp_metrics", lastMetricsSummaryJson_);
                    return S_OK;
                }).Get());
    }

    // fullReport=false: hafif 5sn ozeti, fullReport=true: tam profiler-dump-*.json
    void PullInPageProfiler(bool fullReport) {
        if (!wv_) return;
        const wchar_t* expr = fullReport
            ? L"window.__PADRE_PROF__?window.__PADRE_PROF__.report():null"
            : L"window.__PADRE_PROF__?window.__PADRE_PROF__.summary():null";
        wv_->ExecuteScript(
            expr,
            Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
                [this, fullReport](HRESULT hr, PCWSTR resultJson) -> HRESULT {
                    if (FAILED(hr) || !resultJson) return S_OK;
                    const std::string raw = telem_util::ToUtf8(resultJson);
                    if (raw == "null" || raw.empty()) return S_OK;
                    if (!fullReport) {
                        lastProfilerSummaryJson_ = raw;
                        WriteEvent("page_profiler", raw);
                    } else {
                        const std::wstring path =
                            appDir_ + L"\\profiler-dump-" + telem_util::NowStamp() + L".json";
                        std::ofstream f(std::filesystem::path(path),
                                        std::ios::binary | std::ios::trunc);
                        if (f.good()) {
                            f.write(raw.data(), static_cast<std::streamsize>(raw.size()));
                            f.close();
                            Log(L"DIAG: tam profiler raporu yazıldı -> " + path +
                                L" (" + std::to_wstring(raw.size()) + L" bayt)");
                        }
                    }
                    return S_OK;
                }).Get());
    }

    void StartTrace() {
        if (!wv_ || tracingActive_) return;
        tracePath_ = appDir_ + L"\\trace-" + telem_util::NowStamp() + L".json";
        traceFile_.open(std::filesystem::path(tracePath_), std::ios::binary | std::ios::trunc);
        if (!traceFile_.good()) {
            Log(L"DIAG: trace dosyası açılamadı: " + tracePath_);
            return;
        }
        traceFile_ << "{\"traceEvents\":[";
        traceFirstChunk_ = true;
        tracingActive_ = true;
        CallCdp(L"Tracing.start",
                L"{\"categories\":\"devtools.timeline,disabled-by-default-devtools.timeline,"
                L"v8.execute,blink.user_timing,toplevel,cc,renderer.scheduler,netlog\","
                L"\"transferMode\":\"ReportEvents\"}");
        Log(L"DIAG: TRACE başladı -> " + tracePath_ + L" (durdurmak için Ctrl+Shift+T)");
        if (mainHwnd_) SetWindowTextW(mainHwnd_, L"Padre Terminal  [REC TRACE]");
    }

    void StopTrace() {
        if (!wv_ || !tracingActive_) return;
        CallCdp(L"Tracing.end", L"{}");
        Log(L"DIAG: TRACE durduruluyor, dosya tamamlanıyor...");
    }

    void OnTraceDataCollected(const std::string& json) {
        if (!tracingActive_ || !traceFile_.is_open()) return;
        size_t start = 0, len = 0;
        if (!telem_util::ExtractJsonArrayInner(json, "value", start, len) || len == 0) return;
        if (!traceFirstChunk_) traceFile_.put(',');
        traceFile_.write(json.data() + start, static_cast<std::streamsize>(len));
        traceFirstChunk_ = false;
    }

    void OnTraceComplete() {
        tracingActive_ = false;
        CloseTraceStream();
        std::error_code ec;
        const auto bytes = std::filesystem::file_size(std::filesystem::path(tracePath_), ec);
        Log(L"DIAG: TRACE tamamlandı -> " + tracePath_ + L" (" +
            std::to_wstring(ec ? 0ULL : static_cast<unsigned long long>(bytes)) + L" bayt)");
        if (mainHwnd_) SetWindowTextW(mainHwnd_, L"Padre Terminal");
    }

    void CloseTraceStream() {
        if (!traceFile_.is_open()) return;
        traceFile_ << "]}";
        traceFile_.close();
    }

    std::string FormatBlockedCounts() const {
        std::string s;
        for (size_t i = 1; i < blockedByCategory_.size(); ++i) {
            if (blockedByCategory_[i] == 0) continue;
            if (!s.empty()) s += ", ";
            s += telem_util::ToUtf8(BlockCategoryName(static_cast<BlockCategory>(i)));
            s += "=" + std::to_string(blockedByCategory_[i]);
        }
        return s.empty() ? "yok" : s;
    }

    std::string BuildBlockedJson() const {
        std::string s = "{";
        bool first = true;
        for (size_t i = 1; i < blockedByCategory_.size(); ++i) {
            if (!first) s += ",";
            first = false;
            s += telem_util::JsonEscape(
                     telem_util::ToUtf8(BlockCategoryName(static_cast<BlockCategory>(i)))) +
                 ":" + std::to_string(blockedByCategory_[i]);
        }
        s += "}";
        return s;
    }

    std::string BuildFullDumpJson() const {
        char head[360]{};
        snprintf(head, sizeof(head),
                 "{\"ts\":\"%s\",\"totalWsMB\":%.1f,\"totalPrivMB\":%.1f,"
                 "\"totalBlocked\":%llu,\"thumbsRewritten\":%llu,"
                 "\"httpResponses\":%llu,\"httpErrors\":%llu,"
                 "\"jsExceptions\":%llu,\"consoleWarnings\":%llu,\"browserLogs\":%llu,"
                 "\"netRequests\":%llu,\"netFailed\":%llu,"
                 "\"wsFramesRecv\":%llu,\"wsBytesRecv\":%llu,"
                 "\"wsFramesSent\":%llu,\"wsBytesSent\":%llu,",
                 telem_util::IsoTimestamp().c_str(), lastTotalWsMb_, lastTotalPrivMb_,
                 totalBlocked_, thumbsRewritten_, httpResponses_, httpErrors_,
                 jsExceptions_, consoleWarnings_, browserLogEntries_,
                 netRequests_, netFailed_,
                 wsFramesRecv_, wsBytesRecv_, wsFramesSent_, wsBytesSent_);
        return std::string(head) +
               "\"blockedByCategory\":" + BuildBlockedJson() + "," +
               "\"processes\":" + (lastProcessesJson_.empty() ? "[]" : lastProcessesJson_) + "," +
               "\"cdpMetrics\":" + (lastMetricsSummaryJson_.empty() ? "{}" : lastMetricsSummaryJson_) + "," +
               "\"pageProfilerSummary\":" + (lastProfilerSummaryJson_.empty() ? "null" : lastProfilerSummaryJson_) + "," +
               "\"failureReportFolder\":" + telem_util::JsonEscapeW(failureReportFolder_) + "}";
    }

    std::wstring appDir_;
    std::wstring jsonlPath_;
    std::wstring failureReportFolder_;
    Options opt_;
    HWND mainHwnd_ = nullptr;
    LogFn logFn_;

    ComPtr<ICoreWebView2Environment> env_;
    ComPtr<ICoreWebView2> wv_;
    std::vector<ComPtr<ICoreWebView2DevToolsProtocolEventReceiver>> receivers_;

    std::unordered_map<DWORD, CpuPrev> cpuPrev_;
    std::unordered_map<std::string, std::string> wsUrls_;
    std::map<std::string, double> prevMetrics_;
    std::vector<unsigned long long> blockedByCategory_ =
        std::vector<unsigned long long>(static_cast<size_t>(BlockCategory::Count_), 0);

    std::string lastProcessesJson_;
    std::string lastMetricsSummaryJson_;
    std::string lastProfilerSummaryJson_;
    double lastTotalWsMb_ = 0.0;
    double lastTotalPrivMb_ = 0.0;

    unsigned long long totalBlocked_ = 0;
    unsigned long long thumbsRewritten_ = 0;
    unsigned long long httpResponses_ = 0;
    unsigned long long httpErrors_ = 0;
    unsigned long long jsExceptions_ = 0;
    unsigned long long consoleWarnings_ = 0;
    unsigned long long browserLogEntries_ = 0;
    unsigned long long netRequests_ = 0;
    unsigned long long netFailed_ = 0;
    unsigned long long wsFramesRecv_ = 0;
    unsigned long long wsBytesRecv_ = 0;
    unsigned long long wsFramesSent_ = 0;
    unsigned long long wsBytesSent_ = 0;

    bool tracingActive_ = false;
    bool traceFirstChunk_ = true;
    std::wstring tracePath_;
    std::ofstream traceFile_;
};

}  // namespace padre
