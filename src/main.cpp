// Padre Terminal - Win32 C++20 + WebView2 kabugu (2 cekirdek / 4 GB makine icin).
// Telegram ve Google girisi icindir; Google popup icinde tamamlanir.
// Saf mantik logic.h'de; izleme/CDP debug_telemetry.h'de; sayfa script'i exe yanindaki lite-main.js'tir.
// Log & dokumler: %LOCALAPPDATA%\\PadreTerminal\\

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
#include "debug_telemetry.h"
#include "resource.h"

#include <algorithm>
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
ComPtr<ICoreWebView2Controller> g_mainController;
ComPtr<ICoreWebView2> g_mainWebView;
std::vector<std::unique_ptr<PopupWindow>> g_popups;
bool g_minimized = false;
HWND g_panelHwnd = nullptr;
HWND g_panelTooltipHwnd = nullptr;

constexpr UINT kMsgBrowserGone = WM_APP + 2;
constexpr UINT kMsgCrashLoop = WM_APP + 3;
constexpr UINT_PTR kTimerTelemetry = 1;
constexpr UINT_PTR kPanelStatsTimer = 2;
constexpr ULONG kCookieDropData = 0x50414443; // "PADC"

LRESULT CALLBACK PanelWndProc(HWND, UINT, WPARAM, LPARAM);
void OpenControlPanel();

using padre::ToLower;

padre::Options g_opt;
padre::DebugTelemetry g_telemetry;
std::wstring g_currentMainUrl = kStartUrl;
std::filesystem::path g_cookieImportPath;
std::wstring g_localStorageScript;
std::wstring g_baseTitle = kAppTitle;
double g_savedZoom = 0.0;  // 0 = kayit yok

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

// %LOCALAPPDATA%\PadreTerminal\log.txt (UTF-8, 1 MB'ta log.old.txt'ye doner).
// URL'ler padre::RedactUrl ile temizlenir; cookie / token icerigi ASLA yazilmaz.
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

std::string WideToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                      nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                        out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& text) {
    if (text.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.c_str(),
                                      static_cast<int>(text.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.c_str(),
                        static_cast<int>(text.size()), out.data(), n);
    return out;
}

std::string JsonEscapeString(const std::string& text) {
    return padre::telem_util::JsonEscape(text);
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
        script += JsonEscapeString(entry.key) + ":" + JsonEscapeString(entry.value) + ",";
    }
    script += "};for(const key in entries)localStorage.setItem(key,entries[key]);})();";
    return Utf8ToWide(script);
}

std::wstring BuildOptimizerConfigScript(const padre::Options& o) {
    if (o.safe) return {};
    auto b = [](bool v) { return v ? L"true" : L"false"; };
    return L"window.__PADRE_OPT__={"
           L"blockTelemetry:" + std::wstring(b(!o.noBlockTelemetry)) +
           L",staticThumbs:" + b(o.staticThumbs) +
           L",perfCss:" + b(o.perfCss) +
           L",blockTwitter:" + b(o.blockTwitter) +
           L",blockChartPreload:" + b(o.blockChartPreload) +
           L",hideBars:" + b(o.hideBars) +
           L",hideThumbs:" + b(o.hideThumbs) +
           L",batchMs:" + std::to_wstring(o.batchMs) +
           L",profiler:" + b(o.profile) +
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

std::filesystem::path FindCookieImportFile() {
    const std::filesystem::path dir(GetExeDir());
    const std::filesystem::path preferred[] = {
        dir / L"cookies.txt",
        dir / L"cookies.json",
    };
    for (const auto& path : preferred) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(path, ec)) return path;
    }

    std::vector<std::filesystem::path> jsonFiles;
    std::error_code dirEc;
    for (std::filesystem::directory_iterator it(dir, dirEc), end;
         !dirEc && it != end; it.increment(dirEc)) {
        std::error_code itemEc;
        if (!it->is_regular_file(itemEc)) continue;
        const std::wstring extension = padre::ToLower(it->path().extension().wstring());
        if (extension == L".json") jsonFiles.push_back(it->path());
    }
    std::sort(jsonFiles.begin(), jsonFiles.end());
    return jsonFiles.empty() ? std::filesystem::path() : jsonFiles.front();
}

std::filesystem::path FindCookieImportArg(const padre::Options& options) {
    for (const auto& arg : options.unknown) {
        const std::filesystem::path path(arg);
        const std::wstring extension = padre::ToLower(path.extension().wstring());
        if (extension != L".txt" && extension != L".json") continue;
        std::error_code ec;
        if (std::filesystem::is_regular_file(path, ec)) return path;
    }
    return {};
}

COREWEBVIEW2_COOKIE_SAME_SITE_KIND CookieSameSite(const std::string& sameSite) {
    if (sameSite == "none" || sameSite == "no_restriction") {
        return COREWEBVIEW2_COOKIE_SAME_SITE_KIND_NONE;
    }
    if (sameSite == "strict") return COREWEBVIEW2_COOKIE_SAME_SITE_KIND_STRICT;
    return COREWEBVIEW2_COOKIE_SAME_SITE_KIND_LAX;
}

void ImportCookiesFromPath(ICoreWebView2* webview,
                           const std::filesystem::path& cookiePath,
                           bool executeNow = false) {
    g_localStorageScript.clear();
    const std::wstring text = ReadTextFileUtf8(cookiePath.wstring());
    std::vector<padre::CookieRecord> cookies;
    std::vector<padre::LocalStorageRecord> localStorage;
    if (text.empty() ||
        !padre::ParseCookieImportText(WideToUtf8(text), cookies, &localStorage)) {
        Log(L"COOKIE: dosya okunamadı veya biçim geçersiz: " + cookiePath.wstring());
        MessageBoxW(g_mainHwnd,
            L"Cookie dosyası okunamadı veya biçimi geçersiz.\n\n"
            L"cookies.txt veya JSON içindeki cookies dizisini kontrol et.",
            kAppTitle, MB_OK | MB_ICONWARNING);
        return;
    }
    g_localStorageScript = BuildLocalStorageScript(localStorage);
    if (cookies.empty() && localStorage.empty()) {
        Log(L"COOKIE: dosyada cookie bulunamadı: " + cookiePath.wstring());
        MessageBoxW(g_mainHwnd, L"Cookie dosyasında kullanılabilir cookie bulunamadı.",
                    kAppTitle, MB_OK | MB_ICONWARNING);
        return;
    }

    if (!cookies.empty()) {
        ComPtr<ICoreWebView2_2> webview2;
        ComPtr<ICoreWebView2CookieManager> manager;
        if (FAILED(webview->QueryInterface(IID_PPV_ARGS(&webview2))) || !webview2 ||
            FAILED(webview2->get_CookieManager(&manager)) || !manager) {
            Log(L"COOKIE: CookieManager alınamadı");
            MessageBoxW(g_mainHwnd, L"WebView2 cookie yöneticisi alınamadı.",
                        kAppTitle, MB_OK | MB_ICONWARNING);
        } else {
            int imported = 0;
            int failed = 0;
            for (const auto& record : cookies) {
                const std::wstring name = Utf8ToWide(record.name);
                const std::wstring value = Utf8ToWide(record.value);
                const std::wstring domain = Utf8ToWide(record.domain);
                const std::wstring path = Utf8ToWide(record.path);
                if (domain.empty() || name.empty() || path.empty()) {
                    ++failed;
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

            Log(L"COOKIE: " + std::to_wstring(imported) + L" eklendi, " +
                std::to_wstring(failed) + L" başarısız");
            if (imported == 0) {
                MessageBoxW(g_mainHwnd,
                            L"Cookie dosyasındaki cookie'ler WebView2'ye eklenemedi.",
                            kAppTitle, MB_OK | MB_ICONWARNING);
            }
        }
    }

    if (executeNow && !g_localStorageScript.empty()) {
        const std::wstring script = g_localStorageScript + L"location.reload();";
        webview->ExecuteScript(
            script.c_str(),
            Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
                [](HRESULT hr, PCWSTR) -> HRESULT {
                    if (FAILED(hr)) Log(L"LOCAL_STORAGE: uygulama geçersiz hr=0x" +
                                        Hex(static_cast<unsigned long>(hr)));
                    return S_OK;
                }).Get());
    }
}

void ImportCookiesFromExeDir(ICoreWebView2* webview) {
    const std::filesystem::path cookiePath = FindCookieImportFile();
    if (!cookiePath.empty()) ImportCookiesFromPath(webview, cookiePath);
}

const std::wstring& GetInjectedScript() {
    static bool built = false;
    static std::wstring script;
    if (built) return script;
    built = true;
    if (g_opt.safe) {
        Log(L"LITE: enjeksiyon KAPALI (--safe)");
        return script;
    }
    const std::wstring path = GetExeDir() + L"\\lite-main.js";
    script = ReadTextFileUtf8(path);
    Log((script.empty() ? L"LITE: dosya yok/bos: " : L"LITE: ") + path);
    return script;
}

void ApplyLockedSettings(ICoreWebView2* wv, bool allowDevTools) {
    ComPtr<ICoreWebView2Settings> s;
    if (FAILED(wv->get_Settings(&s)) || !s) return;

    s->put_IsScriptEnabled(TRUE);
    s->put_AreDefaultScriptDialogsEnabled(TRUE);
    s->put_IsWebMessageEnabled(FALSE);   // guvenlik: profiler ExecuteScript ile pull edilir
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
    if (SUCCEEDED(s.As(&s8)) && !g_opt.safe && !g_opt.keepSmartScreen) {
        // Her navigasyonda Microsoft'a URL itibar sorgusu gitmesini ve gecikmeyi kapatir.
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
        0, kPopupClass, L"Sign in - Padre Terminal",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 520, 680,
        g_mainHwnd, nullptr, GetModuleHandleW(nullptr), popup.get());

    if (!hwnd) {
        Log(L"POPUP penceresi oluşturulamadı");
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
                    Log(L"POPUP denetleyicisi kurulamadı hr=0x" + Hex(static_cast<unsigned long>(hr)));
                    if (PopupAlive(rawPopup)) PostMessageW(rawPopup->hwnd, WM_CLOSE, 0, 0);
                }
                args->put_Handled(TRUE);
                deferral->Complete();
                return S_OK;
            }).Get());

    if (FAILED(callHr)) {
        Log(L"POPUP CreateCoreWebView2Controller çağrısı başarısız hr=0x" + Hex(static_cast<unsigned long>(callHr)));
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
                case 'M':
                    g_telemetry.OpenTaskManager();
                    args->put_Handled(TRUE);
                    break;
                case 'E':
                    g_telemetry.ExportDump();
                    args->put_Handled(TRUE);
                    break;
                case 'T':
                    g_telemetry.ToggleTrace();
                    args->put_Handled(TRUE);
                    break;
                case 'G':
                    g_telemetry.TriggerGarbageCollection();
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
            [isPopup](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                CoTaskStr uri;
                if (SUCCEEDED(args->get_Uri(&uri.ptr)) && uri.ptr) {
                    const std::wstring url(uri.ptr);
                    const bool allowed = padre::IsTelegramUri(url) ||
                        (isPopup ? padre::IsPopupUrlAllowed(url, g_opt.allowHosts)
                                 : padre::IsMainNavAllowed(url, g_opt.allowHosts));
                    if (!allowed) {
                        args->put_Cancel(TRUE);
                    } else if (!isPopup && padre::ToLower(url) != L"about:blank") {
                        g_currentMainUrl = url;
                    }
                    Log(std::wstring(isPopup ? L"NAV(popup) " : L"NAV ") +
                        (allowed ? L"izinli   " : L"ENGELLI  ") + padre::RedactUrl(url));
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
                Log(std::wstring(L"POPUP istek: ") + padre::RedactUrl(url) +
                    (allowed ? L"  [izinli]" : L"  [engelli]") + (userInitiated ? L"  user" : L""));

                if (allowed) {
                    SpawnPopupWindow(args);
                    return S_OK;
                }

                args->put_Handled(TRUE);
                std::wstring host;
                if (userInitiated && (padre::ExtractHttpsHost(url, host) || padre::IsTelegramUri(url))) {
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

    // SPA route degisikliklerinde (pushState) g_currentMainUrl guncel kalsin (/trenches tespiti icin).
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
                g_telemetry.OnProcessFailed(detail);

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
                            (g_baseTitle + L"  - sayfa yeniden başlatıldı " + hm).c_str());
                        Log(L"sayfa otomatik yeniden yüklendi");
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

    // Genisletilmis telemetri / RUM susturma + opsiyonel /trenches kurallari (WebResourceRequested).
    const bool enableWrr = !g_opt.safe &&
        (!g_opt.noBlockTelemetry || g_opt.blockTwitter || g_opt.hideThumbs || g_opt.staticThumbs);
    if (enableWrr) {
        std::vector<const wchar_t*> blockPatterns;
        if (!g_opt.noBlockTelemetry) {
            blockPatterns = {
                L"https://trade.padre.gg/frontend-logs*",
                L"https://trade.padre.gg/token-interactions/hover*",
                L"https://trade.padre.gg/cdn-cgi/rum*",
                L"https://terminal.pump.fun/frontend-logs*",
                L"https://terminal.pump.fun/token-interactions/hover*",
                L"https://terminal.pump.fun/cdn-cgi/rum*",
                L"https://static.cloudflareinsights.com/*",
                L"https://dd.padre.gg/*",
                L"https://*.datadoghq.com/*",
                L"https://*.datadoghq.eu/*",
                L"https://*.datadoghq-browser-agent.com/*",
                L"https://mixpanel.com/*",
                L"https://*.mixpanel.com/*",
                L"https://*.google-analytics.com/*",
                L"https://*.analytics.google.com/*",
                L"https://*.googletagmanager.com/*",
                L"https://*.amplitude.com/*",
                L"https://*.posthog.com/*",
                L"https://*.sentry.io/*",
                L"https://*.hotjar.com/*",
                L"https://*.segment.io/*",
                L"https://*.segment.com/*"
            };
        }
        if (g_opt.blockTwitter) blockPatterns.push_back(L"https://twitter-public.padre.gg/*");
        if (g_opt.hideThumbs) blockPatterns.push_back(L"https://thumbnails.padre.gg/*");
        if (g_opt.staticThumbs) blockPatterns.push_back(L"https://trade.padre.gg/cdn-cgi/image/*");

        ComPtr<ICoreWebView2_22> wv22;
        if (SUCCEEDED(wv->QueryInterface(IID_PPV_ARGS(&wv22))) && wv22) {
            for (const wchar_t* pat : blockPatterns) {
                wv22->AddWebResourceRequestedFilterWithRequestSourceKinds(
                    pat,
                    COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL,
                    COREWEBVIEW2_WEB_RESOURCE_REQUEST_SOURCE_KINDS_ALL);
            }
        } else {
            for (const wchar_t* pat : blockPatterns) {
                wv->AddWebResourceRequestedFilter(pat, COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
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
                            g_telemetry.RecordThumbRewritten();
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

                    // 2) Telemetri & opsiyonel /trenches engelleme
                    const padre::BlockCategory cat =
                        padre::ClassifyBlockedRequest(uri.ptr, g_currentMainUrl, g_opt);
                    if (cat == padre::BlockCategory::None) return S_OK;

                    g_telemetry.RecordBlocked(cat);

                    CoTaskStr method;
                    bool isOptions = false;
                    if (SUCCEEDED(req->get_Method(&method.ptr)) && method.ptr) {
                        isOptions = (padre::ToLower(method.ptr) == L"options");
                    }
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
        Log(L"C++ telemetri susturma / rewrite (WRR) AKTIF (" +
            std::to_wstring(blockPatterns.size()) + L" filtre)");
    } else {
        Log(L"C++ istek engelleme (WRR) KAPALI");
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
    Log(minimized ? L"pencere küçültüldü (IsVisible=false, bellek LOW)"
                  : L"pencere geri yüklendi (IsVisible=true, bellek NORMAL)");
}

// --- Pencere durumu: konum / boyut / büyütülmüş / zoom ----------------------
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
        if (wParam == kTimerTelemetry) {
            g_telemetry.Tick();
        }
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
    case WM_COPYDATA: {
        const auto* copyData = reinterpret_cast<COPYDATASTRUCT*>(lParam);
        if (!copyData || copyData->dwData != kCookieDropData ||
            copyData->cbData < sizeof(wchar_t) || !copyData->lpData) {
            return FALSE;
        }
        const auto* rawPath = static_cast<const wchar_t*>(copyData->lpData);
        const size_t chars = copyData->cbData / sizeof(wchar_t);
        const size_t length = (chars > 0 && rawPath[chars - 1] == L'\0') ? chars - 1 : chars;
        g_cookieImportPath = std::wstring(rawPath, length);
        if (g_mainWebView) {
            ImportCookiesFromPath(g_mainWebView.Get(), g_cookieImportPath, true);
        }
        return TRUE;
    }
    case kMsgBrowserGone:
        MessageBoxW(hwnd, L"WebView2 süreci kapandı. Uygulama kapanacak; yeniden aç.",
                    kAppTitle, MB_OK | MB_ICONERROR);
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        return 0;
    case kMsgCrashLoop:
        MessageBoxW(hwnd,
            L"Sayfa sürekli çöküyor. Uygulamayı şu anahtarla başlatmayı dene:\n\n"
            L"--max-heap=512",
            kAppTitle, MB_OK | MB_ICONWARNING);
        return 0;
    case WM_CLOSE:
        SaveWindowState(hwnd);
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, kTimerTelemetry);
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

enum PanelControlId {
    kPanelSafe = 1001,
    kPanelTelemetry,
    kPanelDebugAll,
    kPanelDebugNetwork,
    kPanelProfile,
    kPanelTrace,
    kPanelDevtools,
    kPanelNoEco,
    kPanelKeepSmartScreen,
    kPanelStaticThumbs,
    kPanelPerfCss,
    kPanelBlockTwitter,
    kPanelBlockChart,
    kPanelHideBars,
    kPanelHideThumbs,
    kPanelBatchWs,
    kPanelMaxHeapEdit,
    kPanelCdpPortEdit,
    kPanelBatchMsEdit,
    kPanelStatRoute,
    kPanelStatFps,
    kPanelStatWsMsg,
    kPanelStatWsBytes,
    kPanelStatHttpCount,
    kPanelStatHttpRate,
    kPanelStatCpuLoaf,
    kPanelStatCpuLt,
    kPanelStatDom,
    kPanelApply = 1101,
    kPanelClose,
};

HWND AddPanelControl(HWND parent, const wchar_t* className, const wchar_t* text,
                     DWORD style, int id, int x, int y, int w, int h) {
    return CreateWindowExW(
        0, className, text, style | WS_CHILD | WS_VISIBLE,
        x, y, w, h, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
}

void AddPanelTooltip(HWND control, const wchar_t* text) {
    if (!g_panelTooltipHwnd || !control) return;
    TOOLINFOW tool{ sizeof(tool) };
    tool.uFlags = TTF_SUBCLASS | TTF_IDISHWND;
    tool.hwnd = GetParent(control);
    tool.uId = reinterpret_cast<UINT_PTR>(control);
    tool.lpszText = const_cast<wchar_t*>(text);
    SendMessageW(g_panelTooltipHwnd, TTM_ADDTOOL, 0, reinterpret_cast<LPARAM>(&tool));
}

void SetPanelStatText(int id, const std::wstring& text) {
    if (!g_panelHwnd) return;
    SetWindowTextW(GetDlgItem(g_panelHwnd, id), text.c_str());
}

void SetPanelStatsUnavailable() {
    SetPanelStatText(kPanelStatRoute, L"—");
    SetPanelStatText(kPanelStatFps, L"—");
    SetPanelStatText(kPanelStatWsMsg, L"—");
    SetPanelStatText(kPanelStatWsBytes, L"—");
    SetPanelStatText(kPanelStatHttpCount, L"—");
    SetPanelStatText(kPanelStatHttpRate, L"—");
    SetPanelStatText(kPanelStatCpuLoaf, L"—");
    SetPanelStatText(kPanelStatCpuLt, L"—");
    SetPanelStatText(kPanelStatDom, L"—");
}

void RefreshPanelStats() {
    if (!g_mainWebView || !g_panelHwnd) return;
    const wchar_t* expr =
        L"(function(){"
        L"const s=window.__PADRE_PROF__?window.__PADRE_PROF__.summary():null;"
        L"if(!s)return null;"
        L"const elapsed=Number(s.meta&&s.meta.elapsedSec)||0;"
        L"const routes=(s.meta&&s.meta.routes)||[];"
        L"const route=routes.length?routes[routes.length-1].path:\"/\";"
        L"const h=s.health||{}, ws=(s.websockets&&s.websockets.totals)||{};"
        L"const cpu=s.cpuBlocking||{}, loaf=cpu.longAnimationFrames||{}, lt=cpu.longTasks||{};"
        L"const dom=s.domChurn||{}, http=(s.http&&s.http.topByCount)||[];"
        L"let httpCount=0; for(const item of http)httpCount+=Number(item.count)||0;"
        L"const f=n=>Number(n||0).toFixed(1).replace(/\\.0$/,\"\");"
        L"return [f(elapsed),route,f(h.avgFps),f(h.jankOver50ms),"
        L"f(ws.recvMsgPerSec),String(ws.activeSockets||0)+\"/\"+String(ws.totalSockets||0),"
        L"f(ws.recvKBPerSec),String(httpCount),f(elapsed?httpCount/elapsed:0),"
        L"String(loaf.count||0),f(loaf.blockingMs),String(lt.count||0),"
        L"f(lt.totalMs),f(dom.perSec)].join(\"|\");"
        L"})()";

    g_mainWebView->ExecuteScript(
        expr,
        Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
            [](HRESULT hr, PCWSTR resultJson) -> HRESULT {
                if (FAILED(hr) || !resultJson || !g_panelHwnd) return S_OK;
                const std::string raw = padre::telem_util::ToUtf8(resultJson);
                if (raw == "null" || raw.empty()) {
                    SetPanelStatsUnavailable();
                    return S_OK;
                }
                std::string value;
                if (!padre::telem_util::ExtractJsonStringField(
                        std::string("{\"v\":") + raw + "}", "v", value)) {
                    SetPanelStatsUnavailable();
                    return S_OK;
                }
                const std::vector<std::wstring> parts =
                    padre::Split(padre::telem_util::FromUtf8(value), L'|');
                if (parts.size() < 14) {
                    SetPanelStatsUnavailable();
                    return S_OK;
                }
                SetPanelStatText(kPanelStatRoute, parts[0] + L" sn / " + parts[1]);
                SetPanelStatText(kPanelStatFps,
                                 parts[2] + L" / >50ms: " + parts[3]);
                SetPanelStatText(kPanelStatWsMsg, parts[4] + L" msg/sn");
                SetPanelStatText(kPanelStatWsBytes,
                                 parts[5] + L" açık · " + parts[6] + L" KB/sn");
                SetPanelStatText(kPanelStatHttpCount, parts[7] + L" istek");
                SetPanelStatText(kPanelStatHttpRate, parts[8] + L" /sn");
                SetPanelStatText(kPanelStatCpuLoaf, L"LoAF " + parts[9]);
                SetPanelStatText(kPanelStatCpuLt,
                                 parts[10] + L"ms · LT " + parts[11] +
                                 L" (" + parts[12] + L"ms)");
                SetPanelStatText(kPanelStatDom, parts[13]);
                return S_OK;
            }).Get());
}

void SetPanelCheck(HWND parent, int id, bool checked) {
    SendMessageW(GetDlgItem(parent, id), BM_SETCHECK,
                 checked ? BST_CHECKED : BST_UNCHECKED, 0);
}

bool PanelCheck(int id) {
    return IsDlgButtonChecked(g_panelHwnd, id) == BST_CHECKED;
}

std::wstring PanelEditText(int id) {
    wchar_t text[32]{};
    GetDlgItemTextW(g_panelHwnd, id, text,
                    static_cast<int>(sizeof(text) / sizeof(text[0])));
    return text;
}

int PanelEditInt(int id, int fallback) {
    const std::wstring text = PanelEditText(id);
    int value = 0;
    if (!padre::ParseStrictInt(text, value)) return fallback;
    return value;
}

std::wstring BuildPanelStatusText() {
    std::wstring status = L"Durum: ";
    if (g_opt.safe) status += L"SAFE";
    else if (g_opt.debugAll) status += L"DEBUG-ALL";
    else if (g_opt.debug) status += L"DEBUG";
    else status += L"NORMAL";
    if (!g_opt.noBlockTelemetry) status += L" | Telemetri";
    if (g_opt.staticThumbs || g_opt.perfCss || g_opt.blockTwitter ||
        g_opt.blockChartPreload || g_opt.hideBars || g_opt.hideThumbs ||
        g_opt.batchMs > 0) {
        status += L" | /trenches optimizasyon";
    }
    return status;
}

void RestartWithPanelArgs(const std::wstring& args) {
    wchar_t exePath[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, exePath, MAX_PATH)) {
        MessageBoxW(g_panelHwnd, L"Exe yolu alınamadı.", kAppTitle, MB_OK | MB_ICONERROR);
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
        MessageBoxW(g_panelHwnd, L"Uygulama yeniden başlatılamadı.",
                    kAppTitle, MB_OK | MB_ICONERROR);
        return;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (g_panelHwnd) DestroyWindow(g_panelHwnd);
    if (g_mainHwnd) PostMessageW(g_mainHwnd, WM_CLOSE, 0, 0);
}

void ApplyPanelAndRestart() {
    padre::Options panel = g_opt;
    panel.safe = PanelCheck(kPanelSafe);
    panel.noBlockTelemetry = !PanelCheck(kPanelTelemetry);
    panel.debugAll = PanelCheck(kPanelDebugAll);
    panel.debugNetwork = PanelCheck(kPanelDebugNetwork);
    panel.profile = PanelCheck(kPanelProfile);
    panel.trace = PanelCheck(kPanelTrace);
    panel.devtools = PanelCheck(kPanelDevtools);
    panel.noEco = PanelCheck(kPanelNoEco);
    panel.keepSmartScreen = PanelCheck(kPanelKeepSmartScreen);
    panel.staticThumbs = PanelCheck(kPanelStaticThumbs);
    panel.perfCss = PanelCheck(kPanelPerfCss);
    panel.blockTwitter = PanelCheck(kPanelBlockTwitter);
    panel.blockChartPreload = PanelCheck(kPanelBlockChart);
    panel.hideBars = PanelCheck(kPanelHideBars);
    panel.hideThumbs = PanelCheck(kPanelHideThumbs);

    panel.debug = panel.debugAll || panel.debugNetwork || panel.profile || panel.trace;
    panel.maxHeapMb = PanelEditInt(kPanelMaxHeapEdit, panel.maxHeapMb);
    panel.cdpPort = PanelEditInt(kPanelCdpPortEdit, 0);
    panel.batchMs = PanelCheck(kPanelBatchWs)
        ? PanelEditInt(kPanelBatchMsEdit, 250)
        : 0;
    if (panel.maxHeapMb < 128 || panel.maxHeapMb > 4096) panel.maxHeapMb = 384;
    if (panel.cdpPort < 0 || panel.cdpPort > 65535) panel.cdpPort = 0;
    if (panel.batchMs < 0 || panel.batchMs > 2000) panel.batchMs = 250;

    const std::wstring args = padre::BuildControlPanelArgs(panel);
    RestartWithPanelArgs(args);
}

LRESULT CALLBACK PanelWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        ApplyDarkTitleBar(hwnd);
        g_panelTooltipHwnd = CreateWindowExW(
            WS_EX_TOPMOST, TOOLTIPS_CLASS, nullptr, TTS_ALWAYSTIP,
            0, 0, 0, 0, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (g_panelTooltipHwnd) {
            SendMessageW(g_panelTooltipHwnd, TTM_SETMAXTIPWIDTH, 0, 420);
            SendMessageW(g_panelTooltipHwnd, TTM_ACTIVATE, TRUE, 0);
        }
        AddPanelControl(hwnd, L"STATIC", L"Padre Terminal - Kontrol Paneli",
                        SS_LEFT, 0, 20, 15, 500, 24);
        AddPanelControl(hwnd, L"STATIC", BuildPanelStatusText().c_str(),
                        SS_LEFT, 0, 20, 42, 500, 20);

        const int left = 20;
        const int right = 285;
        int y = 78;
        const wchar_t* labels[] = {
            L"Safe mode", L"Telemetri engelle", L"Debug all", L"Network debug",
            L"Profile", L"Trace", L"DevTools", L"No Eco",
            L"Keep SmartScreen", L"Static thumbs", L"Perf CSS", L"Block Twitter",
            L"Block chart preload", L"Hide bars", L"Hide thumbnails", L"Batch WebSocket",
        };
        const wchar_t* descriptions[] = {
            L"Enjeksiyon, telemetri engelleme ve istek yeniden yazma davranışını kapatır.",
            L"Frontend logs, RUM, Datadog, Mixpanel, Analytics ve Sentry isteklerini bastırır.",
            L"Süreç, CDP, ağ, profiler ve DevTools durumunu aynı anda açar.",
            L"CDP Network ve WebSocket sayaçlarını açar.",
            L"FPS, takılma, LoAF/LT, DOM, HTTP ve WebSocket profilini açar.",
            L"Chrome trace'i otomatik başlatır.",
            L"F12/DevTools erişimini açar.",
            L"Windows EcoQoS kısıtlamasını kapatır.",
            L"Microsoft SmartScreen URL kontrolünü açık bırakır.",
            L"/trenches thumbnail'larını 64x64 ve anim=false yapar.",
            L"Animasyon, transition ve backdrop-filter etkilerini azaltır.",
            L"/trenches'te twitter-public.padre.gg isteğini engeller.",
            L"/trenches'te charting_library preload'unu bekletir.",
            L"/trenches'te barları gizler ve 3 kolon düzenini tam ekran yapar.",
            L"/trenches'te thumbnail hostunu engeller ve gizler.",
            L"WebSocket mesajlarını belirlenen ms aralığında paketler.",
        };
        const int ids[] = {
            kPanelSafe, kPanelTelemetry, kPanelDebugAll, kPanelDebugNetwork,
            kPanelProfile, kPanelTrace, kPanelDevtools, kPanelNoEco,
            kPanelKeepSmartScreen, kPanelStaticThumbs, kPanelPerfCss, kPanelBlockTwitter,
            kPanelBlockChart, kPanelHideBars, kPanelHideThumbs, kPanelBatchWs,
        };
        for (int i = 0; i < 16; ++i) {
            const int x = (i < 8) ? left : right;
            const int row = (i < 8) ? i : i - 8;
            HWND control = AddPanelControl(hwnd, L"BUTTON", labels[i],
                                           BS_AUTOCHECKBOX, ids[i],
                                           x, y + row * 32, 245, 24);
            AddPanelTooltip(control, descriptions[i]);
        }

        AddPanelControl(hwnd, L"STATIC", L"Max heap (MB)",
                        SS_LEFT, 0, 20, 350, 120, 20);
        HWND maxHeapEdit = AddPanelControl(
            hwnd, L"EDIT", std::to_wstring(g_opt.maxHeapMb).c_str(),
            ES_AUTOHSCROLL | WS_BORDER, kPanelMaxHeapEdit, 145, 346, 80, 24);
        AddPanelTooltip(maxHeapEdit, L"V8 maksimum eski alan boyutu (128-4096 MB).");
        AddPanelControl(hwnd, L"STATIC", L"CDP port (0 = kapalı)",
                        SS_LEFT, 0, 245, 350, 150, 20);
        HWND cdpPortEdit = AddPanelControl(
            hwnd, L"EDIT", std::to_wstring(g_opt.cdpPort).c_str(),
            ES_AUTOHSCROLL | WS_BORDER, kPanelCdpPortEdit, 395, 346, 80, 24);
        AddPanelTooltip(cdpPortEdit, L"127.0.0.1 üzerinde CDP portu; 0 kapalıdır.");
        AddPanelControl(hwnd, L"STATIC", L"Batch ms",
                        SS_LEFT, 0, 20, 392, 120, 20);
        HWND batchEdit = AddPanelControl(
            hwnd, L"EDIT", std::to_wstring(g_opt.batchMs > 0 ? g_opt.batchMs : 250).c_str(),
            ES_AUTOHSCROLL | WS_BORDER, kPanelBatchMsEdit, 145, 388, 80, 24);
        AddPanelTooltip(batchEdit, L"WebSocket paketleme süresi (0-2000 ms).");

        AddPanelControl(hwnd, L"BUTTON", L"Uygula ve yeniden baslat",
                        BS_PUSHBUTTON, kPanelApply, 20, 445, 220, 34);
        AddPanelControl(hwnd, L"BUTTON", L"Kapat",
                        BS_PUSHBUTTON, kPanelClose, 260, 445, 110, 34);

        AddPanelControl(hwnd, L"STATIC", L"CANLI İSTATİSTİKLER",
                        SS_LEFT, 0, 20, 505, 500, 22);
        AddPanelControl(hwnd, L"STATIC", L"Süre / Route",
                        SS_LEFT, 0, 20, 538, 130, 22);
        AddPanelControl(hwnd, L"STATIC", L"—",
                        SS_LEFT, kPanelStatRoute, 155, 538, 345, 22);
        AddPanelControl(hwnd, L"STATIC", L"FPS / Takılma",
                        SS_LEFT, 0, 20, 568, 130, 22);
        AddPanelControl(hwnd, L"STATIC", L"—",
                        SS_LEFT, kPanelStatFps, 155, 568, 345, 22);
        AddPanelControl(hwnd, L"STATIC", L"WebSocket",
                        SS_LEFT, 0, 20, 598, 130, 22);
        AddPanelControl(hwnd, L"STATIC", L"—",
                        SS_LEFT, kPanelStatWsMsg, 155, 598, 345, 22);
        AddPanelControl(hwnd, L"STATIC", L"—",
                        SS_LEFT, kPanelStatWsBytes, 155, 620, 345, 22);
        AddPanelControl(hwnd, L"STATIC", L"HTTP (fetch/xhr)",
                        SS_LEFT, 0, 20, 650, 130, 22);
        AddPanelControl(hwnd, L"STATIC", L"—",
                        SS_LEFT, kPanelStatHttpCount, 155, 650, 345, 22);
        AddPanelControl(hwnd, L"STATIC", L"—",
                        SS_LEFT, kPanelStatHttpRate, 155, 672, 345, 22);
        AddPanelControl(hwnd, L"STATIC", L"JS Blok (LoAF / LT)",
                        SS_LEFT, 0, 20, 702, 130, 22);
        AddPanelControl(hwnd, L"STATIC", L"—",
                        SS_LEFT, kPanelStatCpuLoaf, 155, 702, 345, 22);
        AddPanelControl(hwnd, L"STATIC", L"—",
                        SS_LEFT, kPanelStatCpuLt, 155, 724, 345, 22);
        AddPanelControl(hwnd, L"STATIC", L"DOM Değişim/sn",
                        SS_LEFT, 0, 20, 754, 130, 22);
        AddPanelControl(hwnd, L"STATIC", L"—",
                        SS_LEFT, kPanelStatDom, 155, 754, 345, 22);

        SetPanelCheck(hwnd, kPanelSafe, g_opt.safe);
        SetPanelCheck(hwnd, kPanelTelemetry, !g_opt.noBlockTelemetry);
        SetPanelCheck(hwnd, kPanelDebugAll, g_opt.debugAll);
        SetPanelCheck(hwnd, kPanelDebugNetwork, g_opt.debugNetwork);
        SetPanelCheck(hwnd, kPanelProfile, g_opt.profile);
        SetPanelCheck(hwnd, kPanelTrace, g_opt.trace);
        SetPanelCheck(hwnd, kPanelDevtools, g_opt.devtools);
        SetPanelCheck(hwnd, kPanelNoEco, g_opt.noEco);
        SetPanelCheck(hwnd, kPanelKeepSmartScreen, g_opt.keepSmartScreen);
        SetPanelCheck(hwnd, kPanelStaticThumbs, g_opt.staticThumbs);
        SetPanelCheck(hwnd, kPanelPerfCss, g_opt.perfCss);
        SetPanelCheck(hwnd, kPanelBlockTwitter, g_opt.blockTwitter);
        SetPanelCheck(hwnd, kPanelBlockChart, g_opt.blockChartPreload);
        SetPanelCheck(hwnd, kPanelHideBars, g_opt.hideBars);
        SetPanelCheck(hwnd, kPanelHideThumbs, g_opt.hideThumbs);
        SetPanelCheck(hwnd, kPanelBatchWs, g_opt.batchMs > 0);
        SetTimer(hwnd, kPanelStatsTimer, 1000, nullptr);
        RefreshPanelStats();
        return 0;
    }
    case WM_COMMAND:
        if (HIWORD(wParam) == BN_CLICKED) {
            if (LOWORD(wParam) == kPanelApply) ApplyPanelAndRestart();
            else if (LOWORD(wParam) == kPanelClose) DestroyWindow(hwnd);
        }
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) DestroyWindow(hwnd);
        return 0;
    case WM_TIMER:
        if (wParam == kPanelStatsTimer) RefreshPanelStats();
        return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        SetTextColor(reinterpret_cast<HDC>(wParam), RGB(230, 233, 239));
        SetBkMode(reinterpret_cast<HDC>(wParam), TRANSPARENT);
        return reinterpret_cast<LRESULT>(GetStockObject(BLACK_BRUSH));
    case WM_CTLCOLOREDIT:
        SetTextColor(reinterpret_cast<HDC>(wParam), RGB(230, 233, 239));
        SetBkColor(reinterpret_cast<HDC>(wParam), RGB(11, 14, 20));
        return reinterpret_cast<LRESULT>(GetStockObject(BLACK_BRUSH));
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, kPanelStatsTimer);
        if (g_panelHwnd == hwnd) g_panelHwnd = nullptr;
        g_panelTooltipHwnd = nullptr;
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

void OpenControlPanel() {
    if (g_panelHwnd) {
        ShowWindow(g_panelHwnd, SW_RESTORE);
        SetForegroundWindow(g_panelHwnd);
        return;
    }
    g_panelHwnd = CreateWindowExW(
        WS_EX_TOPMOST, kPanelClass, L"Padre Terminal - Kontrol Paneli",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, 560, 835,
        g_mainHwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_panelHwnd) return;
    ShowWindow(g_panelHwnd, SW_SHOW);
    UpdateWindow(g_panelHwnd);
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

// --- Baslangic akisi ---------------------------------------------------------
void StartNavigation() {
    if (!g_mainWebView) return;
    Log(std::wstring(L"Navigate -> ") + kStartUrl);
    g_mainWebView->Navigate(kStartUrl);
}

void InjectThenNavigate() {
    const std::wstring& script = GetInjectedScript();
    const std::wstring optScript = BuildOptimizerConfigScript(g_opt);
    const std::wstring startupScript = g_localStorageScript + optScript + script;
    const HRESULT addHr = startupScript.empty() ? S_FALSE :
        g_mainWebView->AddScriptToExecuteOnDocumentCreated(
            startupScript.c_str(),
            Callback<ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
                [](HRESULT hr, PCWSTR) -> HRESULT {
                    if (FAILED(hr)) Log(L"STARTUP_SCRIPT: kayıt başarısız hr=0x" +
                                        Hex(static_cast<unsigned long>(hr)));
                    StartNavigation();
                    return S_OK;
                }).Get());
    if (!startupScript.empty() && SUCCEEDED(addHr)) {
        return;
    }
    if (FAILED(addHr)) Log(L"STARTUP_SCRIPT: kayıt çağrısı başarısız hr=0x" +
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
                Log(std::wstring(L"NAV tamam  ok=") + (ok ? L"1" : L"0") + L"  hata=" +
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
        Log(L"WebView2 denetleyicisi kurulamadı hr=0x" + Hex(static_cast<unsigned long>(ctrlHr)));
        MessageBoxW(g_mainHwnd, L"WebView2 denetleyicisi oluşturulamadı.", kAppTitle, MB_OK | MB_ICONERROR);
        PostQuitMessage(1);
        return ctrlHr;
    }
    g_mainController = ctrl;
    ctrl->get_CoreWebView2(&g_mainWebView);
    Log(L"denetleyici hazır");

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

    if (g_cookieImportPath.empty()) {
        ImportCookiesFromExeDir(g_mainWebView.Get());
    } else {
        ImportCookiesFromPath(g_mainWebView.Get(), g_cookieImportPath);
    }
    ApplyLockedSettings(g_mainWebView.Get(), g_opt.devtools);

    AttachSecurityAndPerfHandlers(g_mainWebView.Get(), false, g_mainHwnd);
    AttachMainEventLogging();
    g_telemetry.AttachWebView(g_mainWebView.Get());
    if (g_opt.debug) {
        SetTimer(g_mainHwnd, kTimerTelemetry, 5000, nullptr);
    }
    InjectThenNavigate();
    return S_OK;
}

HRESULT OnEnvCreated(HRESULT envHr, ICoreWebView2Environment* env) {
    if (FAILED(envHr) || !env) {
        Log(L"WebView2 ortamı kurulamadı hr=0x" + Hex(static_cast<unsigned long>(envHr)));
        MessageBoxW(g_mainHwnd,
            L"Microsoft Edge WebView2 Runtime was not found or could not be started.",
            kAppTitle, MB_OK | MB_ICONERROR);
        PostQuitMessage(1);
        return envHr;
    }
    g_env = env;
    g_telemetry.AttachEnvironment(env);

    CoTaskStr ver;
    env->get_BrowserVersionString(&ver.ptr);
    Log(std::wstring(L"WebView2 runtime ") + (ver.ptr ? ver.ptr : L"?") + L"  - ortam hazır");

    const HRESULT hr = env->CreateCoreWebView2Controller(
        g_mainHwnd,
        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [](HRESULT ctrlHr, ICoreWebView2Controller* ctrl) -> HRESULT {
                return OnControllerCreated(ctrlHr, ctrl);
            }).Get());
    if (FAILED(hr)) {
        Log(L"CreateCoreWebView2Controller çağrısı başarısız hr=0x" + Hex(static_cast<unsigned long>(hr)));
        MessageBoxW(g_mainHwnd, L"WebView2 denetleyicisi oluşturulamadı.", kAppTitle, MB_OK | MB_ICONERROR);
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
    g_cookieImportPath = FindCookieImportArg(g_opt);

    if (g_opt.help) {
        MessageBoxW(nullptr, padre::UsageText().c_str(), L"Padre Terminal - anahtarlar",
                    MB_OK | MB_ICONINFORMATION);
        return 0;
    }

    HANDLE hMutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (g_opt.explicitArgs) {
            MessageBoxW(nullptr,
                L"Padre Terminal zaten çalışıyor; yeni anahtarlar UYGULANMADI.\n"
                L"Önce açık pencereyi kapatıp tekrar başlat.",
                kAppTitle, MB_OK | MB_ICONINFORMATION);
        }
        HWND existing = FindWindowW(kMainClass, nullptr);
        if (existing) {
            if (!g_cookieImportPath.empty()) {
                const std::wstring path = g_cookieImportPath.wstring();
                COPYDATASTRUCT copyData{};
                copyData.dwData = kCookieDropData;
                copyData.cbData = static_cast<DWORD>((path.size() + 1) * sizeof(wchar_t));
                copyData.lpData = const_cast<wchar_t*>(path.c_str());
                DWORD_PTR result = 0;
                SendMessageTimeoutW(existing, WM_COPYDATA, 0,
                                    reinterpret_cast<LPARAM>(&copyData),
                                    SMTO_ABORTIFHUNG, 5000, &result);
            }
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
    Log(L"==== Padre Terminal başladı ====");
    {
        std::wstring cl;
        for (size_t i = 1; i < argv.size(); ++i) {
            cl += L" ";
            cl += argv[i];
        }
        Log(L"komut satırı:" + (cl.empty() ? std::wstring(L" (yok)") : cl));
    }
    for (const auto& u : g_opt.unknown) Log(L"UYARI: tanınmayan anahtar: " + u);

    if (g_opt.safe) g_baseTitle += L"  [SAFE]";
    else if (g_opt.debugAll) g_baseTitle += L"  [DEBUG-ALL]";
    else if (g_opt.debug) g_baseTitle += L"  [DEBUG]";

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

    g_telemetry.Init(appDir, g_opt, g_mainHwnd, Log);

    ShowWindow(g_mainHwnd, (saved.valid && saved.maximized) ? SW_SHOWMAXIMIZED : nCmdShow);
    UpdateWindow(g_mainHwnd);
    Log(L"pencere gösterildi");

    auto options = Make<CoreWebView2EnvironmentOptions>();
    const std::wstring browserArgs = padre::BuildBrowserArgs(g_opt);
    options->put_AdditionalBrowserArguments(browserArgs.c_str());
    options->put_IsCustomCrashReportingEnabled(TRUE);
    options->put_ExclusiveUserDataFolderAccess(TRUE);

    // Ek takip-engelleme katmaninin CPU yukunu kapat (hedefli C++ WRR engellemesi devrede).
    ComPtr<ICoreWebView2EnvironmentOptions5> opts5;
    if (!g_opt.safe && SUCCEEDED(options.As(&opts5)) && opts5) {
        opts5->put_EnableTrackingPrevention(FALSE);
    }

    const std::wstring udfPath = GetIsolatedUdfPath();
    Log(L"udf=" + udfPath);
    Log(L"tarayıcı bayrakları: " + (browserArgs.empty() ? std::wstring(L"(yok)") : browserArgs));

    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, udfPath.c_str(), options.Get(),
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [](HRESULT envHr, ICoreWebView2Environment* env) -> HRESULT {
                return OnEnvCreated(envHr, env);
            }).Get());

    if (FAILED(hr)) {
        Log(L"CreateCoreWebView2EnvironmentWithOptions başarısız hr=0x" + Hex(static_cast<unsigned long>(hr)));
        MessageBoxW(g_mainHwnd, L"The WebView2 environment could not be started.", kAppTitle, MB_OK | MB_ICONERROR);
        return 1;
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    Log(L"==== kapanıyor ====");
    g_telemetry.Shutdown();
    if (g_mainController) g_mainController->Close();
    g_mainWebView.Reset();
    g_mainController.Reset();
    g_env.Reset();
    CoUninitialize();
    if (hMutex) CloseHandle(hMutex);
    return static_cast<int>(msg.wParam);
}
