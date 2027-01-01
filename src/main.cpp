// Padre Terminal - Win32 C++20 + WebView2 shell (for a 2-core / 4 GB machine).
// Sign-in is by cookie import only; Google, Telegram and Turnkey login windows are blocked.
// Pure logic: logic.h; recording: capture.h + recorder.h + report.h.
// Page scripts next to the exe: lite-main.js, recorder.js; control panel: panel.html.
// Log: %LOCALAPPDATA%/PadreTerminal/log.txt; recordings: Desktop/PadreTerminal-<time>/.

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <dwmapi.h>
#include <wrl.h>
#include <WebView2.h>
#include <WebView2EnvironmentOptions.h>

#include "logic.h"
#include "cookie_import.h"
#include "capture.h"
#include "resource.h"

#include <algorithm>
#include <ctime>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;
using padre::Utf8ToWide;
using padre::WideToUtf8;

namespace {

constexpr wchar_t kAppTitle[] = L"Padre Terminal";
constexpr wchar_t kMainClass[] = L"PadreTerminalMainWnd";
constexpr wchar_t kPopupClass[] = L"PadreTerminalPopupWnd";
constexpr wchar_t kPanelClass[] = L"PadreTerminalControlPanel";
constexpr wchar_t kStartUrl[] = L"https://trade.padre.gg/";
constexpr wchar_t kMutexName[] = L"Local\\PadreTerminalWrapper_SingleInstance_v1";

struct CoTaskStr {
    LPWSTR ptr = nullptr;
    ~CoTaskStr() { if (ptr) CoTaskMemFree(ptr); }
    CoTaskStr() = default;
    CoTaskStr(const CoTaskStr&) = delete;
    CoTaskStr& operator=(const CoTaskStr&) = delete;
};

struct PopupWindow {
    HWND hwnd = nullptr;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> webview;
};

HWND g_mainHwnd = nullptr;
ComPtr<ICoreWebView2Environment> g_env;
padre::Capture g_capture;
int g_minutesPerTour = 3;
ComPtr<ICoreWebView2Controller> g_mainController;
ComPtr<ICoreWebView2> g_mainWebView;
std::vector<std::unique_ptr<PopupWindow>> g_popups;
bool g_minimized = false;
HWND g_panelHwnd = nullptr;

constexpr UINT kMsgBrowserGone = WM_APP + 2;
constexpr UINT kMsgCrashLoop = WM_APP + 3;
constexpr UINT_PTR kTimerCapture = 1;

LRESULT CALLBACK PanelWndProc(HWND, UINT, WPARAM, LPARAM);
void OpenControlPanel();

using padre::ToLower;

padre::Options g_opt;
std::wstring g_currentMainUrl = kStartUrl;
std::wstring g_localStorageScript;
std::wstring g_baseTitle = kAppTitle;
double g_savedZoom = 0.0;  // 0 = not saved

std::wstring g_logPath;
bool g_logEnabled = false;
LARGE_INTEGER g_qpcFreq{};
LARGE_INTEGER g_qpcStart{};

std::wstring Hex(unsigned long v) {
    wchar_t buf[16]{};
    swprintf_s(buf, L"%08lX", v);
    return buf;
}

double ElapsedMs() {
    if (g_qpcFreq.QuadPart == 0) return 0.0;
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart - g_qpcStart.QuadPart) * 1000.0 /
           static_cast<double>(g_qpcFreq.QuadPart);
}

// %LOCALAPPDATA%\PadreTerminal\log.txt (UTF-8, rotates to log.old.txt at 1 MB).
// URLs go through padre::RedactUrl; cookie and token contents are never written.
void Log(const std::wstring& msg) {
    if (!g_logEnabled || g_logPath.empty()) return;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t head[80]{};
    swprintf_s(head, L"%04d-%02d-%02d %02d:%02d:%02d.%03d +%7.0fms  ",
               static_cast<int>(st.wYear), static_cast<int>(st.wMonth), static_cast<int>(st.wDay),
               static_cast<int>(st.wHour), static_cast<int>(st.wMinute),
               static_cast<int>(st.wSecond), static_cast<int>(st.wMilliseconds), ElapsedMs());
    const std::wstring line = std::wstring(head) + msg + L"\r\n";
    const int n = WideCharToMultiByte(CP_UTF8, 0, line.c_str(), static_cast<int>(line.size()),
                                      nullptr, 0, nullptr, nullptr);
    if (n <= 0) return;
    std::string utf8(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, line.c_str(), static_cast<int>(line.size()),
                        utf8.data(), n, nullptr, nullptr);
    HANDLE h = CreateFileW(g_logPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    CloseHandle(h);
}

std::wstring ReadTextFileUtf8(const std::wstring& path) {
    std::ifstream f(std::filesystem::path(path), std::ios::binary);
    if (!f.good()) return std::wstring();
    std::ostringstream ss;
    ss << f.rdbuf();
    std::string bytes = ss.str();
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB && static_cast<unsigned char>(bytes[2]) == 0xBF) {
        bytes.erase(0, 3);
    }
    if (bytes.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), out.data(), n);
    return out;
}

std::wstring BuildLocalStorageScript(
    const std::vector<padre::LocalStorageRecord>& entries) {
    if (entries.empty()) return {};

    std::string script =
        "(function(){"
        "if(location.hostname!==\"trade.padre.gg\"&&"
        "!location.hostname.endsWith(\".padre.gg\"))return;"
        "const entries={";
    for (const auto& entry : entries) {
        script += padre::json::Dump(entry.key) + ":" + padre::json::Dump(entry.value) + ",";
    }
    script += "};for(const key in entries)localStorage.setItem(key,entries[key]);})();";
    return Utf8ToWide(script);
}

std::wstring BuildOptimizerConfigScript(const padre::Options& o) {
    auto b = [](bool v) { return v ? L"true" : L"false"; };
    return L"window.__PADRE_OPT__={"
           L"blockTelemetry:" + std::wstring(b(!o.noBlockTelemetry)) +
           L",staticThumbs:" + b(o.staticThumbs) +
           L",perfCss:" + b(o.perfCss) +
           L",hideBars:" + b(o.hideBars) +
           L",blockRules:" + padre::BlockRulesJs() +
           L"};";
}

std::wstring GetAppDataDir() {
    PWSTR localAppData = nullptr;
    std::wstring base = L".";
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) && localAppData) {
        base = localAppData;
    }
    CoTaskMemFree(localAppData);
    return base + L"\\PadreTerminal";
}

std::wstring GetIsolatedUdfPath() {
    return GetAppDataDir() + L"\\EBWebView";
}

std::wstring GetExeDir() {
    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring path(exePath);
    size_t pos = path.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"." : path.substr(0, pos);
}

COREWEBVIEW2_COOKIE_SAME_SITE_KIND CookieSameSite(const std::string& sameSite) {
    if (sameSite == "none" || sameSite == "no_restriction") {
        return COREWEBVIEW2_COOKIE_SAME_SITE_KIND_NONE;
    }
    if (sameSite == "strict") return COREWEBVIEW2_COOKIE_SAME_SITE_KIND_STRICT;
    return COREWEBVIEW2_COOKIE_SAME_SITE_KIND_LAX;
}

// Kept next to the WebView2 profile so that the panel knows about the session after a restart.
void SaveSessionMarker(const std::wstring& names) {
    const std::wstring path = GetAppDataDir() + L"\\session.ini";
    WritePrivateProfileStringW(L"session", L"cookies", names.empty() ? nullptr : names.c_str(), path.c_str());
}

std::wstring LoadSessionMarker() {
    const std::wstring path = GetAppDataDir() + L"\\session.ini";
    std::vector<wchar_t> buf(16384);
    GetPrivateProfileStringW(L"session", L"cookies", L"", buf.data(), static_cast<DWORD>(buf.size()), path.c_str());
    return buf.data();
}

std::wstring ImportCookiesText(ICoreWebView2* webview, const std::wstring& text,
                       const std::wstring& label) {
    g_localStorageScript.clear();
    std::vector<padre::CookieRecord> cookies;
    std::vector<padre::LocalStorageRecord> localStorage;
    if (text.empty() ||
        !padre::ParseCookieImportText(WideToUtf8(text), cookies, &localStorage)) {
        Log(L"COOKIE: file unreadable or format invalid: " + label);
        return L"Could not read the file. Expected: Netscape cookies.txt, or JSON with a cookies array.";
    }
    g_localStorageScript = BuildLocalStorageScript(localStorage);
    if (cookies.empty() && localStorage.empty()) {
        Log(L"COOKIE: no cookies found in file: " + label);
        return L"No usable cookie in the file. Expected: Netscape cookies.txt, or JSON with a cookies array.";
    }

    std::wstring status = L"Cookies: none. localStorage entries: " + std::to_wstring(localStorage.size()) + L".";
    int added = 0;
    if (!cookies.empty()) {
        ComPtr<ICoreWebView2_2> webview2;
        ComPtr<ICoreWebView2CookieManager> manager;
        if (FAILED(webview->QueryInterface(IID_PPV_ARGS(&webview2))) || !webview2 ||
            FAILED(webview2->get_CookieManager(&manager)) || !manager) {
            Log(L"COOKIE: CookieManager unavailable");
            return L"The WebView2 cookie manager is unavailable.";
        } else {
            int imported = 0;
            int failed = 0;
            int expired = 0;
            const double now = static_cast<double>(std::time(nullptr));
            for (const auto& record : cookies) {
                const std::wstring name = Utf8ToWide(record.name);
                const std::wstring value = Utf8ToWide(record.value);
                const std::wstring domain = Utf8ToWide(record.domain);
                const std::wstring path = Utf8ToWide(record.path);
                if (domain.empty() || name.empty() || path.empty()) {
                    ++failed;
                    continue;
                }

                if (!record.session && record.expirationDate > 0.0 && record.expirationDate < now) {
                    ++expired;
                    continue;
                }

                ComPtr<ICoreWebView2Cookie> cookie;
                if (FAILED(manager->CreateCookie(name.c_str(), value.c_str(), domain.c_str(),
                                                 path.c_str(), &cookie)) || !cookie) {
                    ++failed;
                    continue;
                }

                HRESULT cookieHr = cookie->put_IsHttpOnly(record.httpOnly ? TRUE : FALSE);
                cookieHr = FAILED(cookieHr) ? cookieHr :
                           cookie->put_IsSecure(record.secure ? TRUE : FALSE);
                if (!record.session && record.expirationDate > 0.0 && SUCCEEDED(cookieHr)) {
                    cookieHr = cookie->put_Expires(record.expirationDate);
                }
                if (SUCCEEDED(cookieHr)) {
                    cookieHr = cookie->put_SameSite(CookieSameSite(record.sameSite));
                }
                if (FAILED(cookieHr)) {
                    ++failed;
                    continue;
                }

                if (FAILED(manager->AddOrUpdateCookie(cookie.Get()))) ++failed;
                else ++imported;
            }

            Log(L"COOKIE: " + std::to_wstring(imported) + L" added, " +
                std::to_wstring(failed) + L" failed");
            status = L"Added " + std::to_wstring(imported) + L", expired " +
                     std::to_wstring(expired) + L", invalid " + std::to_wstring(failed) + L".";
            added = imported;
            if (imported > 0) SaveSessionMarker(Utf8ToWide(padre::CookieNameList(cookies)));
        }
    }

    // A file with localStorage only has no cookie to look for later.
    if (cookies.empty()) SaveSessionMarker(L";localStorage;");

    if (!g_localStorageScript.empty()) {
        const std::wstring script = g_localStorageScript + L"location.reload();";
        webview->ExecuteScript(
            script.c_str(),
            Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
                [](HRESULT hr, PCWSTR) -> HRESULT {
                    if (FAILED(hr)) Log(L"LOCAL_STORAGE: apply failed hr=0x" +
                                        Hex(static_cast<unsigned long>(hr)));
                    return S_OK;
                }).Get());
    } else if (added > 0) {
        webview->Reload();
    }
    g_localStorageScript.clear();
    return status;
}

const std::wstring& GetInjectedScript() {
    static bool built = false;
    static std::wstring script;
    if (built) return script;
    built = true;
    const std::wstring path = GetExeDir() + L"\\lite-main.js";
    script = ReadTextFileUtf8(path);
    Log((script.empty() ? L"LITE: file missing or empty: " : L"LITE: ") + path);
    return script;
}

void ApplyLockedSettings(ICoreWebView2* wv, bool allowDevTools) {
    ComPtr<ICoreWebView2Settings> s;
    if (FAILED(wv->get_Settings(&s)) || !s) return;

    s->put_IsScriptEnabled(TRUE);
    s->put_AreDefaultScriptDialogsEnabled(TRUE);
    s->put_IsWebMessageEnabled(FALSE);   // security: recording data is pulled with ExecuteScript
    s->put_AreHostObjectsAllowed(FALSE);
    s->put_AreDevToolsEnabled(allowDevTools ? TRUE : FALSE);
    s->put_AreDefaultContextMenusEnabled(TRUE);
    s->put_IsStatusBarEnabled(FALSE);
    s->put_IsZoomControlEnabled(TRUE);
    s->put_IsBuiltInErrorPageEnabled(TRUE);

    ComPtr<ICoreWebView2Settings3> s3;
    if (SUCCEEDED(s.As(&s3))) s3->put_AreBrowserAcceleratorKeysEnabled(TRUE);
    ComPtr<ICoreWebView2Settings4> s4;
    if (SUCCEEDED(s.As(&s4))) {
        s4->put_IsPasswordAutosaveEnabled(FALSE);
        s4->put_IsGeneralAutofillEnabled(FALSE);
    }
    ComPtr<ICoreWebView2Settings6> s6;
    if (SUCCEEDED(s.As(&s6))) s6->put_IsSwipeNavigationEnabled(FALSE);
    ComPtr<ICoreWebView2Settings8> s8;
    if (SUCCEEDED(s.As(&s8))) {
        // Avoids a URL reputation request to Microsoft, and its delay, on every navigation.
        s8->put_IsReputationCheckingRequired(FALSE);
    }
}

bool AllowAutoReload() {
    static ULONGLONG windowStart = 0;
    static int count = 0;
    const ULONGLONG now = GetTickCount64();
    if (windowStart == 0 || now - windowStart > 60000) {
        windowStart = now;
        count = 0;
    }
    return ++count <= 3;
}

void AttachSecurityAndPerfHandlers(ICoreWebView2* wv, bool isPopup, HWND ownerHwnd);

bool PopupAlive(const PopupWindow* p) {
    for (const auto& u : g_popups) {
        if (u.get() == p) return true;
    }
    return false;
}

void SpawnPopupWindow(ICoreWebView2NewWindowRequestedEventArgs* args) {
    ComPtr<ICoreWebView2Deferral> deferral;
    if (FAILED(args->GetDeferral(&deferral))) {
        args->put_Handled(TRUE);
        return;
    }
    if (!g_env) {
        args->put_Handled(TRUE);
        deferral->Complete();
        return;
    }

    auto popup = std::make_unique<PopupWindow>();
    HWND hwnd = CreateWindowExW(
        0, kPopupClass, L"Padre Terminal",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 520, 680,
        g_mainHwnd, nullptr, GetModuleHandleW(nullptr), popup.get());

    if (!hwnd) {
        Log(L"POPUP window could not be created");
        args->put_Handled(TRUE);
        deferral->Complete();
        return;
    }
    popup->hwnd = hwnd;
    PopupWindow* rawPopup = popup.get();
    g_popups.push_back(std::move(popup));

    const HRESULT callHr = g_env->CreateCoreWebView2Controller(
        hwnd,
        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [rawPopup, args = ComPtr<ICoreWebView2NewWindowRequestedEventArgs>(args), deferral](
                HRESULT hr, ICoreWebView2Controller* ctrl) -> HRESULT {
                bool ok = false;
                if (PopupAlive(rawPopup) && SUCCEEDED(hr) && ctrl) {
                    rawPopup->controller = ctrl;
                    ctrl->get_CoreWebView2(&rawPopup->webview);
                    if (rawPopup->webview) {
                        RECT rc{};
                        GetClientRect(rawPopup->hwnd, &rc);
                        ctrl->put_Bounds(rc);
                        ApplyLockedSettings(rawPopup->webview.Get(), g_opt.devtools);
                        AttachSecurityAndPerfHandlers(rawPopup->webview.Get(), true, rawPopup->hwnd);
                        args->put_NewWindow(rawPopup->webview.Get());
                        ok = true;
                    }
                }
                if (!ok) {
                    Log(L"POPUP controller setup failed hr=0x" + Hex(static_cast<unsigned long>(hr)));
                    if (PopupAlive(rawPopup)) PostMessageW(rawPopup->hwnd, WM_CLOSE, 0, 0);
                }
                args->put_Handled(TRUE);
                deferral->Complete();
                return S_OK;
            }).Get());

    if (FAILED(callHr)) {
        Log(L"POPUP CreateCoreWebView2Controller call failed hr=0x" + Hex(static_cast<unsigned long>(callHr)));
        args->put_Handled(TRUE);
        DestroyWindow(hwnd);
        deferral->Complete();
    }
}

void AttachDiagnosticHotkeys(ICoreWebView2Controller* ctrl) {
    if (!ctrl) return;
    ctrl->add_AcceleratorKeyPressed(
        Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
            [](ICoreWebView2Controller*, ICoreWebView2AcceleratorKeyPressedEventArgs* args) -> HRESULT {
                COREWEBVIEW2_KEY_EVENT_KIND kind{};
                UINT vk = 0;
                if (FAILED(args->get_KeyEventKind(&kind)) || FAILED(args->get_VirtualKey(&vk))) {
                    return S_OK;
                }
                if (kind != COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN &&
                    kind != COREWEBVIEW2_KEY_EVENT_KIND_SYSTEM_KEY_DOWN) {
                    return S_OK;
                }
                const bool ctrlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                const bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                if (!ctrlDown || !shiftDown) return S_OK;

                switch (vk) {
                case VK_UP:
                    OpenControlPanel();
                    args->put_Handled(TRUE);
                    break;
                case 'E':
                    if (!g_capture.Export()) OpenControlPanel();  // the panel says why
                    args->put_Handled(TRUE);
                    break;
                default:
                    break;
                }
                return S_OK;
            }).Get(),
        nullptr);
}

std::wstring ResolveSafeCorsOrigin(ICoreWebView2WebResourceRequest* req) {
    ComPtr<ICoreWebView2HttpRequestHeaders> reqHeaders;
    if (req && SUCCEEDED(req->get_Headers(&reqHeaders)) && reqHeaders) {
        CoTaskStr origin;
        if (SUCCEEDED(reqHeaders->GetHeader(L"Origin", &origin.ptr)) && origin.ptr) {
            std::wstring o(origin.ptr);
            std::wstring host;
            if (padre::ExtractHttpsHost(o, host) &&
                (padre::HostMatchesSuffix(host, L"padre.gg") || host == L"terminal.pump.fun")) {
                return o;
            }
        }
    }
    return L"https://trade.padre.gg";
}

void AttachSecurityAndPerfHandlers(ICoreWebView2* wv, bool isPopup, HWND ownerHwnd) {
    wv->add_NavigationStarting(
        Callback<ICoreWebView2NavigationStartingEventHandler>(
            [isPopup, ownerHwnd](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                CoTaskStr uri;
                if (SUCCEEDED(args->get_Uri(&uri.ptr)) && uri.ptr) {
                    const std::wstring url(uri.ptr);
                    const bool allowed =
                        isPopup ? padre::IsPopupUrlAllowed(url, g_opt.allowHosts)
                                : padre::IsMainNavAllowed(url, g_opt.allowHosts);
                    if (!allowed) {
                        args->put_Cancel(TRUE);
                        // A login flow that began on about:blank would leave an empty window behind.
                        if (isPopup && padre::IsBlockedLoginUrl(url)) {
                            PostMessageW(ownerHwnd, WM_CLOSE, 0, 0);
                        }
                    } else if (!isPopup && padre::ToLower(url) != L"about:blank") {
                        g_currentMainUrl = url;
                    }
                    Log(std::wstring(isPopup ? L"NAV(popup) " : L"NAV ") +
                        (allowed ? L"allowed  " : L"BLOCKED  ") + padre::RedactUrl(url));
                }
                return S_OK;
            }).Get(),
        nullptr);

    wv->add_NewWindowRequested(
        Callback<ICoreWebView2NewWindowRequestedEventHandler>(
            [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                CoTaskStr uri;
                BOOL userInitiated = FALSE;
                args->get_IsUserInitiated(&userInitiated);
                std::wstring url;
                if (SUCCEEDED(args->get_Uri(&uri.ptr)) && uri.ptr) url = uri.ptr;

                const bool allowed = padre::IsPopupUrlAllowed(url, g_opt.allowHosts);
                Log(std::wstring(L"POPUP request: ") + padre::RedactUrl(url) +
                    (allowed ? L"  [allowed]" : L"  [blocked]") + (userInitiated ? L"  user" : L""));

                if (allowed) {
                    SpawnPopupWindow(args);
                    return S_OK;
                }

                args->put_Handled(TRUE);
                std::wstring host;
                if (userInitiated && !padre::IsBlockedLoginUrl(url) &&
                    padre::ExtractHttpsHost(url, host)) {
                    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                }
                return S_OK;
            }).Get(),
        nullptr);

    if (isPopup) {
        wv->add_WindowCloseRequested(
            Callback<ICoreWebView2WindowCloseRequestedEventHandler>(
                [ownerHwnd](ICoreWebView2*, IUnknown*) -> HRESULT {
                    PostMessageW(ownerHwnd, WM_CLOSE, 0, 0);
                    return S_OK;
                }).Get(),
            nullptr);
        return;
    }

    // Keeps g_currentMainUrl current on SPA route changes (pushState), for /trenches detection.
    wv->add_SourceChanged(
        Callback<ICoreWebView2SourceChangedEventHandler>(
            [](ICoreWebView2* sender, ICoreWebView2SourceChangedEventArgs*) -> HRESULT {
                CoTaskStr src;
                if (SUCCEEDED(sender->get_Source(&src.ptr)) && src.ptr) {
                    g_currentMainUrl = src.ptr;
                }
                return S_OK;
            }).Get(),
        nullptr);

    wv->add_ProcessFailed(
        Callback<ICoreWebView2ProcessFailedEventHandler>(
            [ownerHwnd](ICoreWebView2* sender, ICoreWebView2ProcessFailedEventArgs* args) -> HRESULT {
                COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
                if (FAILED(args->get_ProcessFailedKind(&kind))) return S_OK;

                std::wstring detail = L"kind=" + std::to_wstring(static_cast<int>(kind));
                ComPtr<ICoreWebView2ProcessFailedEventArgs2> args2;
                if (SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(&args2))) && args2) {
                    COREWEBVIEW2_PROCESS_FAILED_REASON reason{};
                    int exitCode = 0;
                    if (SUCCEEDED(args2->get_Reason(&reason))) {
                        detail += L" reason=" + std::to_wstring(static_cast<int>(reason));
                    }
                    if (SUCCEEDED(args2->get_ExitCode(&exitCode))) {
                        detail += L" exit=0x" + Hex(static_cast<unsigned long>(exitCode));
                    }
                }
                Log(L"PROCESS FAILED " + detail);
                g_capture.Note("WebView2 process failed: " + WideToUtf8(detail));

                switch (kind) {
                case COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED:
                    PostMessageW(ownerHwnd, kMsgBrowserGone, 0, 0);
                    break;
                case COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED:
                case COREWEBVIEW2_PROCESS_FAILED_KIND_FRAME_RENDER_PROCESS_EXITED:
                    if (AllowAutoReload()) {
                        sender->Reload();
                        SYSTEMTIME st{};
                        GetLocalTime(&st);
                        wchar_t hm[16]{};
                        swprintf_s(hm, L"%02d:%02d", static_cast<int>(st.wHour), static_cast<int>(st.wMinute));
                        SetWindowTextW(ownerHwnd,
                            (g_baseTitle + L"  - page reloaded " + hm).c_str());
                        Log(L"page reloaded automatically");
                    } else {
                        PostMessageW(ownerHwnd, kMsgCrashLoop, 0, 0);
                    }
                    break;
                default:
                    break;
                }
                return S_OK;
            }).Get(),
        nullptr);

    // Telemetry / RUM blocking + optional /trenches rules (WebResourceRequested).
    const bool enableWrr = !g_opt.noBlockTelemetry || g_opt.staticThumbs;
    if (enableWrr) {
        std::vector<std::wstring> blockPatterns;
        if (!g_opt.noBlockTelemetry) {
            blockPatterns = padre::BlockFilterPatterns();
        }
        if (g_opt.staticThumbs) blockPatterns.push_back(L"https://trade.padre.gg/cdn-cgi/image/*");

        ComPtr<ICoreWebView2_22> wv22;
        if (SUCCEEDED(wv->QueryInterface(IID_PPV_ARGS(&wv22))) && wv22) {
            for (const auto& pat : blockPatterns) {
                wv22->AddWebResourceRequestedFilterWithRequestSourceKinds(
                    pat.c_str(),
                    COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL,
                    COREWEBVIEW2_WEB_RESOURCE_REQUEST_SOURCE_KINDS_ALL);
            }
        } else {
            for (const auto& pat : blockPatterns) {
                wv->AddWebResourceRequestedFilter(pat.c_str(), COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
            }
        }

        wv->add_WebResourceRequested(
            Callback<ICoreWebView2WebResourceRequestedEventHandler>(
                [](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
                    if (!g_env) return S_OK;
                    ComPtr<ICoreWebView2WebResourceRequest> req;
                    CoTaskStr uri;
                    if (FAILED(args->get_Request(&req)) || !req ||
                        FAILED(req->get_Uri(&uri.ptr)) || !uri.ptr) {
                        return S_OK;
                    }

                    // 1) /trenches staticThumbs: /cdn-cgi/image/... anim=true -> 64x64 anim=false (307)
                    if (g_opt.staticThumbs && padre::IsTrenchesPath(g_currentMainUrl)) {
                        std::wstring rewritten;
                        if (padre::RewriteStaticThumbUrl(uri.ptr, rewritten)) {
                            g_capture.OnThumbRewritten();
                            const std::wstring redirHeaders =
                                L"Location: " + rewritten + L"\r\n"
                                L"Cache-Control: public, max-age=3600";
                            ComPtr<IStream> empty;
                            empty.Attach(SHCreateMemStream(nullptr, 0));
                            ComPtr<ICoreWebView2WebResourceResponse> resp;
                            if (SUCCEEDED(g_env->CreateWebResourceResponse(
                                    empty.Get(), 307, L"Temporary Redirect",
                                    redirHeaders.c_str(), &resp))) {
                                args->put_Response(resp.Get());
                            }
                            return S_OK;
                        }
                    }

                    // 2) Telemetry blocking
                    const padre::BlockCategory cat =
                        padre::ClassifyBlockedRequest(uri.ptr, g_opt);
                    if (cat == padre::BlockCategory::None) return S_OK;

                    CoTaskStr method;
                    bool isOptions = false;
                    if (SUCCEEDED(req->get_Method(&method.ptr)) && method.ptr) {
                        isOptions = (padre::ToLower(method.ptr) == L"options");
                    }
                    g_capture.OnBlocked(padre::BlockCategoryName(cat), method.ptr ? method.ptr : L"",
                                        padre::RedactUrl(uri.ptr));
                    COREWEBVIEW2_WEB_RESOURCE_CONTEXT ctx = COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL;
                    args->get_ResourceContext(&ctx);
                    const bool isScript = (ctx == COREWEBVIEW2_WEB_RESOURCE_CONTEXT_SCRIPT);
                    const bool isStyle = (ctx == COREWEBVIEW2_WEB_RESOURCE_CONTEXT_STYLESHEET);

                    const padre::MockResponseSpec spec =
                        padre::GetMockResponseForCategory(cat, isOptions, isScript, isStyle);

                    const std::wstring origin = ResolveSafeCorsOrigin(req.Get());
                    std::wstring headers =
                        L"Access-Control-Allow-Origin: " + origin + L"\r\n"
                        L"Access-Control-Allow-Credentials: true\r\n"
                        L"Access-Control-Allow-Methods: GET, POST, PUT, OPTIONS\r\n"
                        L"Access-Control-Allow-Headers: *\r\n"
                        L"Cache-Control: no-store";
                    if (spec.contentType && spec.contentType[0] != L'\0') {
                        headers += L"\r\nContent-Type: ";
                        headers += spec.contentType;
                    }

                    const UINT bodyLen = static_cast<UINT>(strlen(spec.body));
                    ComPtr<IStream> stream;
                    stream.Attach(SHCreateMemStream(
                        bodyLen ? reinterpret_cast<const BYTE*>(spec.body) : nullptr, bodyLen));
                    ComPtr<ICoreWebView2WebResourceResponse> resp;
                    if (SUCCEEDED(g_env->CreateWebResourceResponse(
                            stream.Get(), spec.statusCode, spec.reason,
                            headers.c_str(), &resp))) {
                        args->put_Response(resp.Get());
                    }
                    return S_OK;
                }).Get(),
            nullptr);
        Log(L"C++ telemetry blocking / rewrite (WRR) ON (" +
            std::to_wstring(blockPatterns.size()) + L" filters)");
    } else {
        Log(L"C++ request blocking (WRR) OFF");
    }
}

void SetMainMinimized(bool minimized) {
    if (g_minimized == minimized) return;
    g_minimized = minimized;

    if (g_mainController) {
        g_mainController->put_IsVisible(minimized ? FALSE : TRUE);
    }
    if (g_mainWebView) {
        ComPtr<ICoreWebView2_19> wv19;
        if (SUCCEEDED(g_mainWebView.As(&wv19)) && wv19) {
            wv19->put_MemoryUsageTargetLevel(
                minimized ? COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW
                          : COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
        }
    }
    Log(minimized ? L"window minimized (IsVisible=false, memory LOW)"
                  : L"window restored (IsVisible=true, memory NORMAL)");
}

// --- Window state: position / size / maximized / zoom ---
std::wstring GetStatePath() { return GetAppDataDir() + L"\\window.ini"; }

bool ReadIniInt(const wchar_t* key, long& out) {
    const std::wstring path = GetStatePath();
    wchar_t buf[32]{};
    GetPrivateProfileStringW(L"window", key, L"", buf, 32, path.c_str());
    if (buf[0] == L'\0') return false;
    out = _wtol(buf);
    return true;
}

struct SavedWindow {
    bool valid = false;
    RECT rc{};
    bool maximized = false;
    double zoom = 0.0;
};

SavedWindow LoadWindowState() {
    SavedWindow s;
    long z = 0;
    if (ReadIniInt(L"zoom", z) && z >= 25 && z <= 500) s.zoom = static_cast<double>(z) / 100.0;

    long x = 0, y = 0, w = 0, h = 0, mx = 0;
    if (!ReadIniInt(L"x", x) || !ReadIniInt(L"y", y) || !ReadIniInt(L"w", w) || !ReadIniInt(L"h", h)) return s;
    if (w < 400 || h < 300 || w > 10000 || h > 10000) return s;
    s.rc = RECT{ x, y, x + w, y + h };
    if (!MonitorFromRect(&s.rc, MONITOR_DEFAULTTONULL)) return s;
    s.valid = true;
    if (ReadIniInt(L"max", mx)) s.maximized = (mx != 0);
    return s;
}

void SaveWindowState(HWND hwnd) {
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (!GetWindowPlacement(hwnd, &wp)) return;
    const std::wstring path = GetStatePath();
    auto put = [&path](const wchar_t* key, long value) {
        WritePrivateProfileStringW(L"window", key, std::to_wstring(value).c_str(), path.c_str());
    };
    put(L"x", wp.rcNormalPosition.left);
    put(L"y", wp.rcNormalPosition.top);
    put(L"w", wp.rcNormalPosition.right - wp.rcNormalPosition.left);
    put(L"h", wp.rcNormalPosition.bottom - wp.rcNormalPosition.top);
    put(L"max", wp.showCmd == SW_SHOWMAXIMIZED ? 1 : 0);
    if (g_mainController) {
        double zoom = 1.0;
        if (SUCCEEDED(g_mainController->get_ZoomFactor(&zoom))) {
            put(L"zoom", static_cast<long>(zoom * 100.0 + 0.5));
        }
    }
}

void ApplyDarkTitleBar(HWND hwnd) {
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    const COLORREF caption = RGB(11, 14, 20);
    DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
}

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        ApplyDarkTitleBar(hwnd);
        return 0;
    case WM_TIMER:
        if (wParam == kTimerCapture) g_capture.Tick();
        return 0;
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) {
            SetMainMinimized(true);
        } else {
            SetMainMinimized(false);
            if (g_mainController) {
                RECT rc{};
                GetClientRect(hwnd, &rc);
                g_mainController->put_Bounds(rc);
            }
        }
        return 0;
    case WM_MOVE:
        if (g_mainController) g_mainController->NotifyParentWindowPositionChanged();
        return 0;
    case WM_SETFOCUS:
        if (g_mainController) g_mainController->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        return 0;
    case kMsgBrowserGone:
        MessageBoxW(hwnd, L"The WebView2 process exited. The app will close; open it again.",
                    kAppTitle, MB_OK | MB_ICONERROR);
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        return 0;
    case kMsgCrashLoop:
        MessageBoxW(hwnd,
            g_opt.maxHeapMb > 0
                ? L"The page keeps crashing. Try a higher JS memory limit, "
                  L"or set it to 0 (no limit) in the control panel."
                : L"The page keeps crashing. Close other applications and restart Padre Terminal.",
            kAppTitle, MB_OK | MB_ICONWARNING);
        return 0;
    case WM_CLOSE:
        SaveWindowState(hwnd);
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        g_capture.Shutdown();
        KillTimer(hwnd, kTimerCapture);
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

void RestartWithPanelArgs(const std::wstring& args) {
    wchar_t exePath[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, exePath, MAX_PATH)) {
        MessageBoxW(g_panelHwnd, L"The exe path is unavailable.", kAppTitle, MB_OK | MB_ICONERROR);
        return;
    }

    std::wstring command = L"cmd.exe /d /c \"timeout /t 1 /nobreak >nul & start \"\" \"";
    command += exePath;
    command += L"\" ";
    command += args;
    command += L"\"";

    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        MessageBoxW(g_panelHwnd, L"The app could not be restarted.",
                    kAppTitle, MB_OK | MB_ICONERROR);
        return;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (g_panelHwnd) DestroyWindow(g_panelHwnd);
    if (g_mainHwnd) PostMessageW(g_mainHwnd, WM_CLOSE, 0, 0);
}

ComPtr<ICoreWebView2Controller> g_panelController;

void PostToPanel(ICoreWebView2* panel, const padre::json::Value& v) {
    panel->PostWebMessageAsJson(Utf8ToWide(padre::json::Dump(v)).c_str());
}

void PostSession(ICoreWebView2* panel, bool signedIn) {
    padre::json::Value v = padre::json::Value::Obj();
    v.Set("type", "session").Set("signedIn", signedIn);
    PostToPanel(panel, v);
}

// Signed in = at least one imported cookie is still in the profile. The site itself is not asked.
void SendSessionState(ICoreWebView2* panel) {
    const std::wstring names = LoadSessionMarker();
    if (names.empty()) return PostSession(panel, false);
    if (names == L";localStorage;") return PostSession(panel, true);

    ComPtr<ICoreWebView2_2> webview2;
    ComPtr<ICoreWebView2CookieManager> manager;
    if (!g_mainWebView || FAILED(g_mainWebView.As(&webview2)) ||
        FAILED(webview2->get_CookieManager(&manager)) || !manager) {
        return PostSession(panel, false);
    }
    manager->GetCookies(kStartUrl,
        Callback<ICoreWebView2GetCookiesCompletedHandler>(
            [target = ComPtr<ICoreWebView2>(panel), list = WideToUtf8(names)](
                HRESULT hr, ICoreWebView2CookieList* cookies) -> HRESULT {
                bool found = false;
                UINT count = 0;
                if (SUCCEEDED(hr) && cookies) cookies->get_Count(&count);
                for (UINT i = 0; i < count && !found; ++i) {
                    ComPtr<ICoreWebView2Cookie> cookie;
                    CoTaskStr name;
                    if (SUCCEEDED(cookies->GetValueAtIndex(i, &cookie)) && cookie &&
                        SUCCEEDED(cookie->get_Name(&name.ptr)) && name.ptr) {
                        found = padre::ListHasCookie(list, WideToUtf8(name.ptr));
                    }
                }
                PostSession(target.Get(), found);
                return S_OK;
            }).Get());
}

// Removes cookies and site storage (a token may live in either). The HTTP cache is kept.
void ClearSession(ICoreWebView2* panel) {
    ComPtr<ICoreWebView2_13> webview13;
    ComPtr<ICoreWebView2Profile> profile;
    ComPtr<ICoreWebView2Profile2> profile2;
    HRESULT hr = E_FAIL;
    if (g_mainWebView && SUCCEEDED(g_mainWebView.As(&webview13)) &&
        SUCCEEDED(webview13->get_Profile(&profile)) && profile && SUCCEEDED(profile.As(&profile2))) {
        hr = profile2->ClearBrowsingData(
            static_cast<COREWEBVIEW2_BROWSING_DATA_KINDS>(
                COREWEBVIEW2_BROWSING_DATA_KINDS_COOKIES | COREWEBVIEW2_BROWSING_DATA_KINDS_ALL_DOM_STORAGE),
            Callback<ICoreWebView2ClearBrowsingDataCompletedHandler>(
                [target = ComPtr<ICoreWebView2>(panel)](HRESULT result) -> HRESULT {
                    padre::json::Value v = padre::json::Value::Obj();
                    v.Set("type", "msg").Set("text", SUCCEEDED(result) ? "Cookies cleared." : "Could not clear cookies.");
                    PostToPanel(target.Get(), v);
                    if (SUCCEEDED(result)) {
                        SaveSessionMarker(L"");
                        PostSession(target.Get(), false);
                        if (g_mainWebView) g_mainWebView->Reload();
                    }
                    return S_OK;
                }).Get());
    }
    if (FAILED(hr)) {
        padre::json::Value v = padre::json::Value::Obj();
        v.Set("type", "msg").Set("text", "Could not clear cookies.");
        PostToPanel(panel, v);
    }
}

void OnPanelMessage(ICoreWebView2* panel, const std::wstring& m) {
    using padre::json::Value;
    if (m == L"ready") {
        std::string flags;
        for (bool v : { g_opt.staticThumbs, g_opt.perfCss, g_opt.hideBars, g_opt.noEco, g_opt.devtools }) {
            flags += v ? '1' : '0';
        }
        Value state = Value::Obj();
        state.Set("type", "state").Set("flags", flags).Set("heap", g_opt.maxHeapMb).Set("minutes", g_minutesPerTour);
        PostToPanel(panel, state);
        SendSessionState(panel);
    } else if (m.rfind(L"full ", 0) == 0) {
        g_minutesPerTour = std::clamp(static_cast<int>(std::wcstol(m.c_str() + 5, nullptr, 10)), 1, 30);
        // The panel closes so that it does not disturb the measurement. The title shows the clock.
        if (g_capture.Start(g_minutesPerTour)) PostMessageW(g_panelHwnd, WM_CLOSE, 0, 0);
        else PostToPanel(panel, g_capture.Status());
    } else if (m == L"stop") {
        g_capture.Stop();
    } else if (m == L"trace") {
        g_capture.Trace();
    } else if (m == L"export") {
        g_capture.Export();
    } else if (m == L"live") {
        PostToPanel(panel, g_capture.Status());
    } else if (m.rfind(L"import\n", 0) == 0 && g_mainWebView) {
        Value v = Value::Obj();
        v.Set("type", "msg").Set("text", WideToUtf8(ImportCookiesText(g_mainWebView.Get(), m.substr(7), L"panel")));
        PostToPanel(panel, v);
        SendSessionState(panel);
    } else if (m == L"clear") {
        ClearSession(panel);  // the button is disabled while a capture is busy
    } else if (m.rfind(L"apply ", 0) == 0 && m.size() >= 13) {
        padre::Options o = g_opt;
        o.staticThumbs = m[6] == L'1';
        o.perfCss = m[7] == L'1';
        o.hideBars = m[8] == L'1';
        o.noEco = m[9] == L'1';
        o.devtools = m[10] == L'1';
        o.maxHeapMb = static_cast<int>(std::wcstol(m.c_str() + 12, nullptr, 10));
        if (o.maxHeapMb != 0 && (o.maxHeapMb < 128 || o.maxHeapMb > 4096)) o.maxHeapMb = 0;
        RestartWithPanelArgs(padre::BuildControlPanelArgs(o));
    }
}

HRESULT OnPanelController(HWND hwnd, HRESULT hr, ICoreWebView2Controller* ctrl) {
    if (FAILED(hr) || !ctrl) return hr;
    if (hwnd != g_panelHwnd) return ctrl->Close();
    g_panelController = ctrl;
    RECT rc{};
    GetClientRect(hwnd, &rc);
    ctrl->put_Bounds(rc);
    ComPtr<ICoreWebView2> web;
    ctrl->get_CoreWebView2(&web);
    web->add_WebMessageReceived(
        Callback<ICoreWebView2WebMessageReceivedEventHandler>(
            [](ICoreWebView2* sender, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                CoTaskStr text;
                if (SUCCEEDED(args->TryGetWebMessageAsString(&text.ptr)) && text.ptr) {
                    OnPanelMessage(sender, text.ptr);
                }
                return S_OK;
            }).Get(),
        nullptr);
    return web->NavigateToString(ReadTextFileUtf8(GetExeDir() + L"\\panel.html").c_str());
}

LRESULT CALLBACK PanelWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_SIZE && g_panelController) {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        g_panelController->put_Bounds(rc);
        return 0;
    }
    if (msg == WM_DESTROY) {
        if (g_panelController) g_panelController->Close();
        g_panelController.Reset();
        g_panelHwnd = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void OpenControlPanel() {
    if (g_panelHwnd) {
        ShowWindow(g_panelHwnd, SW_RESTORE);
        SetForegroundWindow(g_panelHwnd);
        return;
    }
    if (!g_env) return;
    g_capture.Note("control panel opened during recording");

    // 940x520 logical pixels of content, shrunk to fit the work area of the current monitor.
    const UINT dpi = GetDpiForWindow(g_mainHwnd);
    MONITORINFO monitor{ sizeof(monitor) };
    GetMonitorInfoW(MonitorFromWindow(g_mainHwnd, MONITOR_DEFAULTTONEAREST), &monitor);
    const RECT& work = monitor.rcWork;
    RECT frame{ 0, 0, MulDiv(940, dpi, 96), MulDiv(520, dpi, 96) };
    AdjustWindowRectExForDpi(&frame, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
    const int width = std::min<int>(frame.right - frame.left, work.right - work.left);
    const int height = std::min<int>(frame.bottom - frame.top, work.bottom - work.top);
    g_panelHwnd = CreateWindowExW(
        0, kPanelClass, L"Padre Terminal - Control Panel", WS_OVERLAPPEDWINDOW,
        work.left + (work.right - work.left - width) / 2,
        work.top + (work.bottom - work.top - height) / 2, width, height,
        g_mainHwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_panelHwnd) return;
    ApplyDarkTitleBar(g_panelHwnd);
    ShowWindow(g_panelHwnd, SW_SHOW);
    const HWND hwnd = g_panelHwnd;
    g_env->CreateCoreWebView2Controller(
        hwnd, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [hwnd](HRESULT hr, ICoreWebView2Controller* ctrl) -> HRESULT {
                return OnPanelController(hwnd, hr, ctrl);
            }).Get());
}

LRESULT CALLBACK PopupWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    auto* popup = reinterpret_cast<PopupWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE:
        ApplyDarkTitleBar(hwnd);
        return 0;
    case WM_SIZE:
        if (popup && popup->controller) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            popup->controller->put_Bounds(rc);
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (popup) {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            if (popup->controller) popup->controller->Close();
            g_popups.erase(
                std::remove_if(g_popups.begin(), g_popups.end(),
                               [popup](const std::unique_ptr<PopupWindow>& p) { return p.get() == popup; }),
                g_popups.end());
        }
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

// --- Startup flow ---
void StartNavigation() {
    if (!g_mainWebView) return;
    Log(std::wstring(L"Navigate -> ") + kStartUrl);
    g_mainWebView->Navigate(kStartUrl);
}

void InjectThenNavigate() {
    const std::wstring& script = GetInjectedScript();
    const std::wstring optScript = BuildOptimizerConfigScript(g_opt);
    const std::wstring startupScript = optScript + script;
    const HRESULT addHr = startupScript.empty() ? S_FALSE :
        g_mainWebView->AddScriptToExecuteOnDocumentCreated(
            startupScript.c_str(),
            Callback<ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
                [](HRESULT hr, PCWSTR) -> HRESULT {
                    if (FAILED(hr)) Log(L"STARTUP_SCRIPT: registration failed hr=0x" +
                                        Hex(static_cast<unsigned long>(hr)));
                    StartNavigation();
                    return S_OK;
                }).Get());
    if (!startupScript.empty() && SUCCEEDED(addHr)) {
        return;
    }
    if (FAILED(addHr)) Log(L"STARTUP_SCRIPT: registration call failed hr=0x" +
                           Hex(static_cast<unsigned long>(addHr)));
    StartNavigation();
}

void AttachMainEventLogging() {
    if (!g_mainWebView) return;

    g_mainWebView->add_NavigationCompleted(
        Callback<ICoreWebView2NavigationCompletedEventHandler>(
            [](ICoreWebView2* sender, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
                BOOL ok = FALSE;
                args->get_IsSuccess(&ok);
                COREWEBVIEW2_WEB_ERROR_STATUS status = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
                args->get_WebErrorStatus(&status);
                CoTaskStr src;
                sender->get_Source(&src.ptr);
                if (src.ptr) g_currentMainUrl = src.ptr;
                Log(std::wstring(L"NAV done  ok=") + (ok ? L"1" : L"0") + L"  error=" +
                    std::to_wstring(static_cast<int>(status)) + L"  " +
                    (src.ptr ? padre::RedactUrl(src.ptr) : std::wstring()));
                return S_OK;
            }).Get(),
        nullptr);

    ComPtr<ICoreWebView2_2> wv2;
    if (SUCCEEDED(g_mainWebView.As(&wv2)) && wv2) {
        wv2->add_DOMContentLoaded(
            Callback<ICoreWebView2DOMContentLoadedEventHandler>(
                [](ICoreWebView2*, ICoreWebView2DOMContentLoadedEventArgs*) -> HRESULT {
                    Log(L"DOMContentLoaded");
                    return S_OK;
                }).Get(),
            nullptr);
    }
}

HRESULT OnControllerCreated(HRESULT ctrlHr, ICoreWebView2Controller* ctrl) {
    if (FAILED(ctrlHr) || !ctrl) {
        Log(L"WebView2 controller setup failed hr=0x" + Hex(static_cast<unsigned long>(ctrlHr)));
        MessageBoxW(g_mainHwnd, L"The WebView2 controller could not be created.", kAppTitle, MB_OK | MB_ICONERROR);
        PostQuitMessage(1);
        return ctrlHr;
    }
    g_mainController = ctrl;
    ctrl->get_CoreWebView2(&g_mainWebView);
    Log(L"controller ready");

    ComPtr<ICoreWebView2Controller2> ctrl2;
    if (SUCCEEDED(ctrl->QueryInterface(IID_PPV_ARGS(&ctrl2))) && ctrl2) {
        COREWEBVIEW2_COLOR dark{ 255, 11, 14, 20 };
        ctrl2->put_DefaultBackgroundColor(dark);
    }

    RECT rc{};
    GetClientRect(g_mainHwnd, &rc);
    ctrl->put_Bounds(rc);
    if (g_savedZoom > 0.0) ctrl->put_ZoomFactor(g_savedZoom);

    AttachDiagnosticHotkeys(ctrl);

    if (!g_mainWebView) return S_OK;

    ApplyLockedSettings(g_mainWebView.Get(), g_opt.devtools);

    AttachSecurityAndPerfHandlers(g_mainWebView.Get(), false, g_mainHwnd);
    AttachMainEventLogging();
    const std::wstring recorderScript = ReadTextFileUtf8(GetExeDir() + L"\\recorder.js");
    if (recorderScript.empty()) Log(L"RECORDER: recorder.js missing or empty; no FPS or long-task numbers");
    g_capture.Init(g_mainHwnd, kTimerCapture, g_baseTitle, g_env.Get(), g_mainWebView.Get(), recorderScript);
    InjectThenNavigate();
    return S_OK;
}

HRESULT OnEnvCreated(HRESULT envHr, ICoreWebView2Environment* env) {
    if (FAILED(envHr) || !env) {
        Log(L"WebView2 environment setup failed hr=0x" + Hex(static_cast<unsigned long>(envHr)));
        MessageBoxW(g_mainHwnd,
            L"Microsoft Edge WebView2 Runtime was not found or could not be started.",
            kAppTitle, MB_OK | MB_ICONERROR);
        PostQuitMessage(1);
        return envHr;
    }
    g_env = env;

    CoTaskStr ver;
    env->get_BrowserVersionString(&ver.ptr);
    Log(std::wstring(L"WebView2 runtime ") + (ver.ptr ? ver.ptr : L"?") + L"  - environment ready");

    const HRESULT hr = env->CreateCoreWebView2Controller(
        g_mainHwnd,
        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [](HRESULT ctrlHr, ICoreWebView2Controller* ctrl) -> HRESULT {
                return OnControllerCreated(ctrlHr, ctrl);
            }).Get());
    if (FAILED(hr)) {
        Log(L"CreateCoreWebView2Controller call failed hr=0x" + Hex(static_cast<unsigned long>(hr)));
        MessageBoxW(g_mainHwnd, L"The WebView2 controller could not be created.", kAppTitle, MB_OK | MB_ICONERROR);
        PostQuitMessage(1);
    }
    return S_OK;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    QueryPerformanceFrequency(&g_qpcFreq);
    QueryPerformanceCounter(&g_qpcStart);

    int argc = 0;
    LPWSTR* argvW = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> argv;
    if (argvW) {
        for (int i = 0; i < argc; ++i) argv.emplace_back(argvW[i]);
        LocalFree(argvW);
    }
    g_opt = padre::ParseArgs(argv);

    if (g_opt.help) {
        MessageBoxW(nullptr, padre::UsageText().c_str(), L"Padre Terminal - switches",
                    MB_OK | MB_ICONINFORMATION);
        return 0;
    }

    HANDLE hMutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (g_opt.explicitArgs) {
            MessageBoxW(nullptr,
                L"Padre Terminal is already running; the new switches were NOT applied.\n"
                L"Close the open window first, then start it again.",
                kAppTitle, MB_OK | MB_ICONINFORMATION);
        }
        HWND existing = FindWindowW(kMainClass, nullptr);
        if (existing) {
            if (IsIconic(existing)) ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
        }
        CloseHandle(hMutex);
        return 0;
    }

    const std::wstring appDir = GetAppDataDir();
    SHCreateDirectoryExW(nullptr, appDir.c_str(), nullptr);
    g_logPath = appDir + L"\\log.txt";
    g_logEnabled = true;
    {
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (GetFileAttributesExW(g_logPath.c_str(), GetFileExInfoStandard, &fad)) {
            const ULONGLONG size = (static_cast<ULONGLONG>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
            if (size > (1ULL << 20)) {
                MoveFileExW(g_logPath.c_str(), (appDir + L"\\log.old.txt").c_str(), MOVEFILE_REPLACE_EXISTING);
            }
        }
    }
    Log(L"==== Padre Terminal started ====");
    {
        std::wstring cl;
        for (size_t i = 1; i < argv.size(); ++i) {
            cl += L" ";
            cl += argv[i];
        }
        Log(L"command line:" + (cl.empty() ? std::wstring(L" (none)") : cl));
    }
    for (const auto& u : g_opt.unknown) Log(L"WARNING: unknown switch: " + u);

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    InitCommonControls();

    HBRUSH bgBrush = CreateSolidBrush(RGB(11, 14, 20));
    const HICON icon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP));
    const HICON iconSmall = static_cast<HICON>(LoadImageW(
        hInstance, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));

    WNDCLASSEXW mainWc{ sizeof(mainWc) };
    mainWc.hIcon = icon;
    mainWc.hIconSm = iconSmall;
    mainWc.style = CS_HREDRAW | CS_VREDRAW;
    mainWc.lpfnWndProc = MainWndProc;
    mainWc.hInstance = hInstance;
    mainWc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    mainWc.hbrBackground = bgBrush;
    mainWc.lpszClassName = kMainClass;
    RegisterClassExW(&mainWc);

    WNDCLASSEXW popupWc{ sizeof(popupWc) };
    popupWc.hIcon = icon;
    popupWc.hIconSm = iconSmall;
    popupWc.style = CS_HREDRAW | CS_VREDRAW;
    popupWc.lpfnWndProc = PopupWndProc;
    popupWc.hInstance = hInstance;
    popupWc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    popupWc.hbrBackground = bgBrush;
    popupWc.lpszClassName = kPopupClass;
    RegisterClassExW(&popupWc);

    WNDCLASSEXW panelWc{ sizeof(panelWc) };
    panelWc.style = CS_HREDRAW | CS_VREDRAW;
    panelWc.lpfnWndProc = PanelWndProc;
    panelWc.hInstance = hInstance;
    panelWc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    panelWc.hbrBackground = bgBrush;
    panelWc.lpszClassName = kPanelClass;
    RegisterClassExW(&panelWc);

    const SavedWindow saved = LoadWindowState();
    g_savedZoom = saved.zoom;
    int wx = CW_USEDEFAULT, wy = CW_USEDEFAULT, ww = 1024, wh = 700;
    if (saved.valid) {
        wx = saved.rc.left;
        wy = saved.rc.top;
        ww = saved.rc.right - saved.rc.left;
        wh = saved.rc.bottom - saved.rc.top;
    }

    g_mainHwnd = CreateWindowExW(
        0, kMainClass, g_baseTitle.c_str(),
        WS_OVERLAPPEDWINDOW,
        wx, wy, ww, wh,
        nullptr, nullptr, hInstance, nullptr);

    if (!g_mainHwnd) return 1;

    ShowWindow(g_mainHwnd, (saved.valid && saved.maximized) ? SW_SHOWMAXIMIZED : nCmdShow);
    UpdateWindow(g_mainHwnd);
    Log(L"window shown");

    auto options = Make<CoreWebView2EnvironmentOptions>();
    const std::wstring browserArgs = padre::BuildBrowserArgs(g_opt);
    options->put_AdditionalBrowserArguments(browserArgs.c_str());
    options->put_IsCustomCrashReportingEnabled(TRUE);
    options->put_ExclusiveUserDataFolderAccess(TRUE);

    // Turns off the extra tracking-prevention layer to save CPU (targeted blocking is active).
    ComPtr<ICoreWebView2EnvironmentOptions5> opts5;
    if (SUCCEEDED(options.As(&opts5)) && opts5) {
        opts5->put_EnableTrackingPrevention(FALSE);
    }

    const std::wstring udfPath = GetIsolatedUdfPath();
    Log(L"udf=" + udfPath);
    Log(L"browser flags: " + (browserArgs.empty() ? std::wstring(L"(none)") : browserArgs));

    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, udfPath.c_str(), options.Get(),
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [](HRESULT envHr, ICoreWebView2Environment* env) -> HRESULT {
                return OnEnvCreated(envHr, env);
            }).Get());

    if (FAILED(hr)) {
        Log(L"CreateCoreWebView2EnvironmentWithOptions failed hr=0x" + Hex(static_cast<unsigned long>(hr)));
        MessageBoxW(g_mainHwnd, L"The WebView2 environment could not be started.", kAppTitle, MB_OK | MB_ICONERROR);
        return 1;
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    Log(L"==== closing ====");
    if (g_mainController) g_mainController->Close();
    g_mainWebView.Reset();
    g_mainController.Reset();
    g_env.Reset();
    CoUninitialize();
    if (hMutex) CloseHandle(hMutex);
    return static_cast<int>(msg.wParam);
}
