// Padre Terminal - Win32 C++20 + WebView2 kabugu (2 cekirdek / 4 GB makine icin).
// Telegram ve Google girisi icindir; Google popup icinde tamamlanir.
// Saf mantik logic.h'de; sayfa script'i exe'nin yanindaki lite-main.js'tir.
// Log: %LOCALAPPDATA%\\PadreTerminal\\log.txt

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <dwmapi.h>
#include <wrl.h>
#include <WebView2.h>
#include <WebView2EnvironmentOptions.h>

#include "logic.h"
#include "cookie_import.h"
#include "resource.h"

#include <algorithm>
#include <cstdio>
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

constexpr UINT kMsgBrowserGone = WM_APP + 2;
constexpr UINT kMsgCrashLoop = WM_APP + 3;
constexpr ULONG kCookieDropData = 0x50414443; // "PADC"

// --- Calisma zamani secenekleri, log, yardimcilar -------------------------------
// URL yardimcilari (ExtractHttpsHost, izin listeleri ...) logic.h'ye tasindi.
using padre::ToLower;

padre::Options g_opt;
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

// UTF-8 (BOM'lu olabilir) metin dosyasini okur; bulunamazsa bos string.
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
    std::string out = "\"";
    for (const unsigned char ch : text) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    char hex[7]{};
                    snprintf(hex, sizeof(hex), "\\u%04X", static_cast<unsigned int>(ch));
                    out += hex;
                } else {
                    out.push_back(static_cast<char>(ch));
                }
        }
    }
    out.push_back('"');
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
        script += JsonEscapeString(entry.key) + ":" + JsonEscapeString(entry.value) + ",";
    }
    script += "};for(const key in entries)localStorage.setItem(key,entries[key]);})();";
    return Utf8ToWide(script);
}

std::wstring GetAppDataDir() {
    PWSTR localAppData = nullptr;
    std::wstring base = L".";
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) && localAppData) {
        base = localAppData;
    }
    CoTaskMemFree(localAppData); // safe with null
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

// Sayfa script'i: exe'nin yanindaki lite-main.js (bir kez okunur). --safe: bos.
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
    s->put_IsWebMessageEnabled(FALSE);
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
}

// Avoid an endless reload loop if the renderer keeps crashing: at most 3
// reloads within 60 seconds.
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

    // g_env yoksa hiç pencere açılmaz (USERDATA'da asılı işaretçi kalmasın).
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
                // Pencere denetleyici hazır olmadan kapatılmış olabilir: rawPopup'ı
                // kullanmadan önce hâlâ listede olduğunu doğrula.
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
                    // Boş pencere ekranda kalmasın.
                    if (PopupAlive(rawPopup)) PostMessageW(rawPopup->hwnd, WM_CLOSE, 0, 0);
                }
                args->put_Handled(TRUE);
                deferral->Complete();
                return S_OK;
            }).Get());

    if (FAILED(callHr)) {
        Log(L"POPUP CreateCoreWebView2Controller çağrısı başarısız hr=0x" + Hex(static_cast<unsigned long>(callHr)));
        args->put_Handled(TRUE);
        DestroyWindow(hwnd);  // WM_DESTROY popup'ı listeden siler
        deferral->Complete();
    }
}

void AttachSecurityAndPerfHandlers(ICoreWebView2* wv, bool isPopup, HWND ownerHwnd) {
    wv->add_NavigationStarting(
        Callback<ICoreWebView2NavigationStartingEventHandler>(
            [isPopup, ownerHwnd](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                CoTaskStr uri;
                if (SUCCEEDED(args->get_Uri(&uri.ptr)) && uri.ptr) {
                    const std::wstring url(uri.ptr);
                    const bool allowed = padre::IsTelegramUri(url) ||
                        (isPopup ? padre::IsPopupUrlAllowed(url, g_opt.allowHosts)
                                 : padre::IsMainNavAllowed(url, g_opt.allowHosts));
                    if (!allowed) {
                        args->put_Cancel(TRUE);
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

    // Renderer çökerse boş ekranda kalma: otomatik Reload (döngü korumalı).
    // Her olay log'a yazılır; yeniden başlatma başlıkta görünür (işlem ortasında
    // olduysa çift emir göndermeden önce durumu kontrol et).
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
                    break;  // GPU / yanıt vermeyen renderer vb.: yalnızca log
                }
                return S_OK;
            }).Get(),
        nullptr);

    // Telemetri isteklerine sahte 204 (WebResourceRequested). --safe ile kapanir.
    if (!g_opt.safe) {
        const wchar_t* blockPatterns[] = {
            L"https://trade.padre.gg/frontend-logs/*",
            L"https://trade.padre.gg/token-interactions/hover*",
            L"https://terminal.pump.fun/frontend-logs/*",
            L"https://terminal.pump.fun/token-interactions/hover*"
        };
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
                    std::wstring headers = L"Access-Control-Allow-Origin: https://trade.padre.gg\r\nAccess-Control-Allow-Credentials: true";
                    if (SUCCEEDED(args->get_Request(&req)) && req && SUCCEEDED(req->get_Uri(&uri.ptr)) && uri.ptr) {
                        if (ToLower(uri.ptr).find(L"terminal.pump.fun") != std::wstring::npos) {
                            headers = L"Access-Control-Allow-Origin: https://terminal.pump.fun\r\nAccess-Control-Allow-Credentials: true";
                        }
                    }
                    ComPtr<IStream> emptyStream;
                    emptyStream.Attach(SHCreateMemStream(nullptr, 0));
                    ComPtr<ICoreWebView2WebResourceResponse> resp;
                    if (SUCCEEDED(g_env->CreateWebResourceResponse(
                            emptyStream.Get(), 204, L"No Content", headers.c_str(), &resp))) {
                        args->put_Response(resp.Get());
                    }
                    return S_OK;
                }).Get(),
            nullptr);
    } else {
        Log(L"C++ istek engelleme (WRR) KAPALI");
    }
}

// Pencere küçültülünce render'ı durdur (put_IsVisible) ve bellek hedefini düşür;
// geri gelince ikisini de yükselt. Yalnızca durum DEĞİŞİNCE çalışır.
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
// %LOCALAPPDATA%\PadreTerminal\window.ini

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
    bool valid = false;  // konum/boyut kullanılabilir mi
    RECT rc{};
    bool maximized = false;
    double zoom = 0.0;   // 0 = kayıt yok
};

SavedWindow LoadWindowState() {
    SavedWindow s;
    long z = 0;
    if (ReadIniInt(L"zoom", z) && z >= 25 && z <= 500) s.zoom = static_cast<double>(z) / 100.0;

    long x = 0, y = 0, w = 0, h = 0, mx = 0;
    if (!ReadIniInt(L"x", x) || !ReadIniInt(L"y", y) || !ReadIniInt(L"w", w) || !ReadIniInt(L"h", h)) return s;
    if (w < 400 || h < 300 || w > 10000 || h > 10000) return s;
    s.rc = RECT{ x, y, x + w, y + h };
    if (!MonitorFromRect(&s.rc, MONITOR_DEFAULTTONULL)) return s;  // kayıtlı monitör artık yok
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

// Koyu baslik cubugu. Windows 11'de cubugun rengi uygulama arka planiyla ayni olur;
// desteklemeyen surumlerde cagri sessizce basarisiz olur.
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
            L"--extra-args=--js-flags=--max-old-space-size=512",
            kAppTitle, MB_OK | MB_ICONWARNING);
        return 0;
    case WM_CLOSE:
        SaveWindowState(hwnd);
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

LRESULT CALLBACK PopupWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wParam, lParam);  // pencere basligi burada ayarlanir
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
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0); // erase() popup'ı serbest bırakır; asılı işaretçi kalmasın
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

// Script kaydi BITINCE Navigate edilir; boylece ilk yuklemede de devrededir.
void InjectThenNavigate() {
    const std::wstring& script = GetInjectedScript();
    const std::wstring startupScript = g_localStorageScript + script;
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

// Gezinti ve acilis zamani gunlugu.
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

    if (!g_mainWebView) return S_OK;

    if (g_cookieImportPath.empty()) {
        ImportCookiesFromExeDir(g_mainWebView.Get());
    } else {
        ImportCookiesFromPath(g_mainWebView.Get(), g_cookieImportPath);
    }
    ApplyLockedSettings(g_mainWebView.Get(), g_opt.devtools);

    AttachSecurityAndPerfHandlers(g_mainWebView.Get(), false, g_mainHwnd);
    AttachMainEventLogging();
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

    // --- log ---------------------------------------------------------------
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

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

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

    // Kayıtlı konum/boyut varsa onu kullan; yoksa 1024x700 (1366x768 @ %100 için uygun).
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
    Log(L"pencere gösterildi");

    auto options = Make<CoreWebView2EnvironmentOptions>();
    const std::wstring browserArgs = padre::BuildBrowserArgs(g_opt);
    options->put_AdditionalBrowserArguments(browserArgs.c_str());
    options->put_IsCustomCrashReportingEnabled(TRUE);
    options->put_ExclusiveUserDataFolderAccess(TRUE);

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
    if (g_mainController) g_mainController->Close();
    g_mainWebView.Reset();
    g_mainController.Reset();
    g_env.Reset();
    CoUninitialize();
    if (hMutex) CloseHandle(hMutex);
    return static_cast<int>(msg.wParam);
}
