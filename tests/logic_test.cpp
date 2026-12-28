// logic.h birim testi - bagimlilik yok.
//   g++ -std=c++20 -o logic_test tests/logic_test.cpp && ./logic_test
#include <cstdio>
#include <string>
#include <vector>

#include "../src/cookie_import.h"
#include "../src/logic.h"

using namespace padre;

static int g_fail = 0;
static int g_ok = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (cond) {                                                       \
            ++g_ok;                                                       \
        } else {                                                          \
            ++g_fail;                                                     \
            std::printf("FAIL  %s:%d  %s\n", __FILE__, __LINE__, #cond);  \
        }                                                                 \
    } while (0)

static Options Args(std::initializer_list<const wchar_t*> l) {
    std::vector<std::wstring> v{L"PadreTerminal.exe"};
    for (auto* s : l) v.push_back(s);
    return ParseArgs(v);
}

int main() {
    std::wstring h;
    std::wstring p;
    CHECK(ExtractHttpsHost(L"https://trade.padre.gg/", h) && h == L"trade.padre.gg");
    CHECK(ExtractHttpsHost(L"HTTPS://Trade.Padre.GG:443/x?y#z", h) && h == L"trade.padre.gg");
    CHECK(!ExtractHttpsHost(L"http://trade.padre.gg/", h));
    CHECK(!ExtractHttpsHost(L"https://user@trade.padre.gg/", h));
    CHECK(!ExtractHttpsHost(L"https://trade.padre.gg:abc/", h));
    CHECK(!ExtractHttpsHost(L"https://.padre.gg/", h));
    CHECK(ExtractHttpsHost(L"https://trade.padre.gg\\@evil.com/", h) && h == L"trade.padre.gg");

    CHECK(ExtractHttpsPath(L"https://trade.padre.gg/Trenches?a=1#b", p) && p == L"/trenches");
    CHECK(ExtractHttpsPath(L"https://trade.padre.gg", p) && p == L"/");
    CHECK(IsTrenchesPath(L"https://trade.padre.gg/trenches"));
    CHECK(IsTrenchesPath(L"https://trade.padre.gg/trenches/sol"));
    CHECK(!IsTrenchesPath(L"https://trade.padre.gg/trade/123"));
    CHECK(!IsTrenchesPath(L"https://evil.com/trenches"));

    CHECK(IsMainNavAllowed(L"https://trade.padre.gg/"));
    CHECK(IsMainNavAllowed(L"https://terminal.pump.fun/x"));
    CHECK(IsMainNavAllowed(L"https://oauth.telegram.org/auth"));
    CHECK(IsMainNavAllowed(L"about:blank"));
    CHECK(!IsMainNavAllowed(L"https://evil.com/"));
    CHECK(!IsMainNavAllowed(L"https://evilpadre.gg/"));
    CHECK(!IsMainNavAllowed(L"https://trade.padre.gg.evil.com/"));
    CHECK(!IsMainNavAllowed(L"https://accounts.google.com/o/oauth2/auth"));
    CHECK(IsMainNavAllowed(L"https://a.example.com/", {L"example.com"}));
    CHECK(IsPopupUrlAllowed(L"https://auth.turnkey.com/"));
    CHECK(IsPopupUrlAllowed(L"about:blank#blocked"));
    CHECK(IsPopupUrlAllowed(L"https://accounts.google.com/"));
    CHECK(IsPopupUrlAllowed(L"https://x.firebaseapp.com/__/auth/handler"));

    CHECK(IsGoogleLoginUrl(L"https://accounts.google.com/o/oauth2/v2/auth?client_id=1"));
    CHECK(IsGoogleLoginUrl(L"https://x.firebaseapp.com/__/auth/handler"));
    CHECK(!IsGoogleLoginUrl(L"https://x.firebaseapp.com/"));
    CHECK(!IsGoogleLoginUrl(L"https://accounts.google.com.evil.com/"));
    CHECK(IsTelegramUri(L"tg://resolve?domain=x"));
    CHECK(!IsTelegramUri(L"https://tg.example.com/"));

    CHECK(RedactUrl(L"https://accounts.google.com/o/auth?code=SECRET") ==
          L"https://accounts.google.com/o/auth?...");
    CHECK(RedactUrl(L"https://u:p@host.com/a#frag") == L"https://host.com/a?...");
    CHECK(RedactUrl(L"https://a.com/" + std::wstring(300, L'x')).size() <= 163);
    CHECK(RedactSecrets(L"Authorization: Bearer abc123SECRET end").find(L"abc123SECRET") == std::wstring::npos);

    // Telemetri siniflandirma testleri
    Options def = Args({});
    CHECK(ClassifyBlockedRequest(L"https://trade.padre.gg/frontend-logs/v1", L"https://trade.padre.gg/", def)
          == BlockCategory::FrontendLogs);
    CHECK(ClassifyBlockedRequest(L"https://trade.padre.gg/token-interactions/hover?x=1", L"https://trade.padre.gg/", def)
          == BlockCategory::HoverTelemetry);
    CHECK(ClassifyBlockedRequest(L"https://dd.padre.gg/api/v2/rum", L"https://trade.padre.gg/", def)
          == BlockCategory::Datadog);
    CHECK(ClassifyBlockedRequest(L"https://rum.datadoghq-browser-agent.com/api/v2/logs", L"https://trade.padre.gg/", def)
          == BlockCategory::Datadog);
    CHECK(ClassifyBlockedRequest(L"https://api-js.mixpanel.com/track/", L"https://trade.padre.gg/", def)
          == BlockCategory::Mixpanel);
    CHECK(ClassifyBlockedRequest(L"https://o123.ingest.sentry.io/api/1/envelope/", L"https://trade.padre.gg/", def)
          == BlockCategory::Sentry);
    // Trading / Auth asla engellenmemeli
    CHECK(ClassifyBlockedRequest(L"https://trade.padre.gg/api/orders", L"https://trade.padre.gg/", def)
          == BlockCategory::None);
    CHECK(ClassifyBlockedRequest(L"https://accounts.google.com/o/oauth2/v2/auth", L"https://trade.padre.gg/", def)
          == BlockCategory::None);
    CHECK(ClassifyBlockedRequest(L"https://twitter-public.padre.gg/feed", L"https://trade.padre.gg/trenches", def)
          == BlockCategory::None);

    Options tw = Args({L"--block-twitter"});
    CHECK(ClassifyBlockedRequest(L"https://twitter-public.padre.gg/feed", L"https://trade.padre.gg/trenches", tw)
          == BlockCategory::TwitterTrenches);
    CHECK(ClassifyBlockedRequest(L"https://twitter-public.padre.gg/feed", L"https://trade.padre.gg/trade/abc", tw)
          == BlockCategory::None);

    Options nb = Args({L"--no-block-telemetry"});
    CHECK(ClassifyBlockedRequest(L"https://dd.padre.gg/rum", L"https://trade.padre.gg/", nb)
          == BlockCategory::None);

    // Cookie parser testleri
    std::vector<CookieRecord> importedCookies;
    std::vector<LocalStorageRecord> importedLocalStorage;
    const std::string json =
        R"({"cookies":[{"domain":"trade.padre.gg","name":"signed","value":"1",)"
        R"("path":"/","secure":true,"httpOnly":false,"session":false,)"
        R"("expirationDate":1829928438.64795,"sameSite":"lax"},)"
        R"({"domain":".padre.gg","name":"cf","value":"abc","session":true,)"
        R"("httpOnly":true,"secure":true,"sameSite":"no_restriction"}],)"
        R"("localStorage":{"firebase:authUser:test":"{\"refreshToken\":\"r\"}"}})";
    CHECK(ParseCookieImportJson(json, importedCookies, &importedLocalStorage));
    CHECK(importedCookies.size() == 2);
    CHECK(importedLocalStorage.size() == 1);

    importedCookies.clear();
    const std::string netscape =
        "# Netscape HTTP Cookie File\n"
        ".padre.gg\tTRUE\t/\tTRUE\t1829928438\tcf\tabc\n"
        "#HttpOnly_trade.padre.gg\tFALSE\t/\tFALSE\t0\tsigned\t1\n";
    CHECK(ParseNetscapeCookieText(netscape, importedCookies));
    CHECK(importedCookies.size() == 2);

    // Komut satiri ve bayrak testleri
    Options o = Args({});
    CHECK(!o.safe && !o.devtools && !o.noEco && !o.explicitArgs && o.maxHeapMb == 384 && o.batchMs == 0);
    const std::wstring base = BuildBrowserArgs(o);
    CHECK(base.find(L"msSmartScreenProtection") != std::wstring::npos);
    CHECK(base.find(L"--disable-component-update") != std::wstring::npos);
    CHECK(base.find(L"--js-flags=--max-old-space-size=384") != std::wstring::npos);

    o = Args({L"--no-eco", L"--keep-smartscreen", L"--max-heap=512"});
    const std::wstring tuned = BuildBrowserArgs(o);
    CHECK(tuned.find(L"UseEcoQoSForBackgroundProcess") != std::wstring::npos);
    CHECK(tuned.find(L"msSmartScreenProtection") == std::wstring::npos);
    CHECK(tuned.find(L"--max-old-space-size=512") != std::wstring::npos);

    o = Args({L"--debug-all", L"--cdp-port=9222"});
    CHECK(o.debug && o.debugNetwork && o.profile && o.devtools && o.cdpPort == 9222);
    CHECK(BuildBrowserArgs(o).find(L"--remote-debugging-address=127.0.0.1 --remote-debugging-port=9222")
          != std::wstring::npos);
    o.staticThumbs = true;
    o.perfCss = true;
    o.batchMs = 250;
    o.noBlockTelemetry = true;
    o.allowHosts = {L"example.com"};
    const std::wstring panelArgs = BuildControlPanelArgs(o);
    CHECK(panelArgs.find(L"--debug-all") != std::wstring::npos);
    CHECK(panelArgs.find(L"--no-block-telemetry") != std::wstring::npos);
    CHECK(panelArgs.find(L"--static-thumbs") != std::wstring::npos);
    CHECK(panelArgs.find(L"--batch-ms=250") != std::wstring::npos);
    CHECK(panelArgs.find(L"--cdp-port=9222") != std::wstring::npos);
    CHECK(panelArgs.find(L"--allow-host=example.com") != std::wstring::npos);

    o = Args({L"--cdp-port=99999", L"--max-heap=10"});
    CHECK(o.unknown.size() == 2 && o.cdpPort == 0 && o.maxHeapMb == 384);

    o = Args({L"--safe"});
    CHECK(BuildBrowserArgs(o).empty());
    o = Args({L"--safe", L"--extra-args=--foo"});
    CHECK(BuildBrowserArgs(o) == L"--foo");
    o = Args({L"--allow-host=A.com, b.org,,", L"--devtools"});
    CHECK(o.allowHosts.size() == 2 && o.allowHosts[0] == L"a.com" && o.devtools);
    CHECK(Args({L"/?"}).help && Args({L"--help"}).help);
    CHECK(!UsageText().empty());

    // Cloudflare Image Resizing rewrite testleri (background.js ile birebir)
    std::wstring rw;
    CHECK(RewriteStaticThumbUrl(
              L"https://trade.padre.gg/cdn-cgi/image/width=160,height=160,quality=80,anim=true,fit=cover/https://thumbnails.padre.gg/ABC.gif",
              rw) &&
          rw == L"https://trade.padre.gg/cdn-cgi/image/width=64,height=64,quality=80,anim=false,fit=cover/https://thumbnails.padre.gg/ABC.gif");
    CHECK(RewriteStaticThumbUrl(
              L"https://trade.padre.gg/cdn-cgi/image/width=128,height=128,anim=true/foo/Bar.webp",
              rw) &&
          rw == L"https://trade.padre.gg/cdn-cgi/image/width=64,height=64,anim=false/foo/Bar.webp");
    CHECK(!RewriteStaticThumbUrl(
              L"https://trade.padre.gg/cdn-cgi/image/width=64,height=64,anim=false/foo/Bar.webp", rw));
    CHECK(!RewriteStaticThumbUrl(
              L"https://trade.padre.gg/cdn-cgi/image/width=160,height=160,anim=truefoo/x.webp", rw));
    CHECK(!RewriteStaticThumbUrl(
              L"https://evil.com/cdn-cgi/image/width=160,height=160,anim=true/x.webp", rw));

    // Yeni Cloudflare RUM / Insights + hideThumbs + --trenches-opt + mock yanitlar
    CHECK(ClassifyBlockedRequest(L"https://static.cloudflareinsights.com/beacon.min.js",
                                 L"https://trade.padre.gg/", def) == BlockCategory::CloudflareInsights);
    CHECK(ClassifyBlockedRequest(L"https://trade.padre.gg/cdn-cgi/rum",
                                 L"https://trade.padre.gg/", def) == BlockCategory::CloudflareInsights);
    CHECK(ClassifyBlockedRequest(L"https://mixpanel.com/track",
                                 L"https://trade.padre.gg/", def) == BlockCategory::Mixpanel);

    Options ht = Args({L"--hide-thumbs"});
    CHECK(ClassifyBlockedRequest(L"https://thumbnails.padre.gg/abc.png",
                                 L"https://trade.padre.gg/trenches", ht) == BlockCategory::ThumbnailsTrenches);
    CHECK(ClassifyBlockedRequest(L"https://thumbnails.padre.gg/abc.png",
                                 L"https://trade.padre.gg/trade/123", ht) == BlockCategory::None);
    Options htNoTelemetry = Args({L"--hide-thumbs", L"--no-block-telemetry"});
    CHECK(ClassifyBlockedRequest(L"https://thumbnails.padre.gg/abc.png",
                                 L"https://trade.padre.gg/trenches", htNoTelemetry) == BlockCategory::ThumbnailsTrenches);
    CHECK(ClassifyBlockedRequest(L"https://dd.padre.gg/rum",
                                 L"https://trade.padre.gg/trenches", htNoTelemetry) == BlockCategory::None);

    CHECK(GetMockResponseForCategory(BlockCategory::Datadog, false, false, false).statusCode == 202);
    CHECK(GetMockResponseForCategory(BlockCategory::Mixpanel, false, false, false).statusCode == 200);
    CHECK(GetMockResponseForCategory(BlockCategory::CloudflareInsights, false, false, false).statusCode == 204);
    CHECK(GetMockResponseForCategory(BlockCategory::TwitterTrenches, false, false, false).statusCode == 403);
    CHECK(GetMockResponseForCategory(BlockCategory::Mixpanel, true, false, false).statusCode == 204);

    Options preset = Args({L"--trenches-opt", L"--batch-ms=0"});
    CHECK(preset.staticThumbs && preset.perfCss && preset.blockTwitter &&
          preset.blockChartPreload && preset.hideBars && preset.batchMs == 0);

    std::printf("logic_test: %d gecti, %d kaldi\n", g_ok, g_fail);
    return g_fail == 0 ? 0 : 1;
}
