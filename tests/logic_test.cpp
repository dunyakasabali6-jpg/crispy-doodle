// logic.h unit tests - no dependencies.
//   g++ -std=c++20 -o logic_test tests/logic_test.cpp && ./logic_test
#include "../src/mask.h"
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
    CHECK(ListHasCookie(CookieNameList({{"a", "x"}, {"sid", "y"}}), "sid"));
    CHECK(!ListHasCookie(";sid;", "id"));
    CHECK(!ListHasCookie(";sid;", ""));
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
    CHECK(!IsMainNavAllowed(L"https://oauth.telegram.org/auth"));
    CHECK(IsMainNavAllowed(L"about:blank"));
    CHECK(!IsMainNavAllowed(L"https://evil.com/"));
    CHECK(!IsMainNavAllowed(L"https://evilpadre.gg/"));
    CHECK(!IsMainNavAllowed(L"https://trade.padre.gg.evil.com/"));
    CHECK(!IsMainNavAllowed(L"https://accounts.google.com/o/oauth2/auth"));
    CHECK(IsMainNavAllowed(L"https://a.example.com/", {L"example.com"}));
    // Popups: the site's own pages and about:blank only
    CHECK(IsPopupUrlAllowed(L"https://trade.padre.gg/trade/abc"));
    CHECK(IsPopupUrlAllowed(L"about:blank#blocked"));
    CHECK(!IsPopupUrlAllowed(L"https://auth.turnkey.com/"));
    CHECK(!IsPopupUrlAllowed(L"https://accounts.google.com/"));
    CHECK(!IsPopupUrlAllowed(L"https://x.firebaseapp.com/__/auth/handler"));

    // Login targets are blocked (cookie import is the only way to sign in)
    CHECK(IsBlockedLoginUrl(L"https://accounts.google.com/o/oauth2/v2/auth?client_id=1"));
    CHECK(IsBlockedLoginUrl(L"https://x.firebaseapp.com/__/auth/handler"));
    CHECK(IsBlockedLoginUrl(L"https://oauth.telegram.org/auth"));
    CHECK(IsBlockedLoginUrl(L"https://auth.turnkey.com/"));
    CHECK(IsBlockedLoginUrl(L"tg://resolve?domain=x"));
    CHECK(!IsBlockedLoginUrl(L"https://x.firebaseapp.com/"));
    CHECK(!IsBlockedLoginUrl(L"https://accounts.google.com.evil.com/"));
    CHECK(!IsBlockedLoginUrl(L"https://t.me/somecoin"));
    CHECK(!IsBlockedLoginUrl(L"https://trade.padre.gg/"));
    CHECK(!IsMainNavAllowed(L"https://accounts.google.com/", {L"google.com"}));

    CHECK(RedactUrl(L"https://accounts.google.com/o/auth?code=SECRET") ==
          L"https://accounts.google.com/o/auth?...");
    CHECK(RedactUrl(L"https://u:p@host.com/a#frag") == L"https://host.com/a?...");
    CHECK(RedactUrl(L"https://a.com/" + std::wstring(300, L'x')).size() <= 163);
    CHECK(RedactSecrets(L"Authorization: Bearer abc123SECRET end").find(L"abc123SECRET") == std::wstring::npos);

    // Every secret is masked, not only the first one
    const std::wstring masked = RedactSecrets(L"Bearer aaa1 bearer bbb2 api_key=ccc3&apikey=ddd4&api_key=eee5");
    for (const wchar_t* secret : { L"aaa1", L"bbb2", L"ccc3", L"ddd4", L"eee5" }) {
        CHECK(masked.find(secret) == std::wstring::npos);
    }
    CHECK(BlockFilterPatterns().size() > std::size(kBlockRules));
    CHECK(BlockRulesJs().find(L"dd.padre.gg") != std::wstring::npos);

    // Masking before disk writes, including JSON-escaped text
    const std::string dirty = R"(Authorization: Bearer aa11 Cookie: s=bb22; t=cc33
{\"accessToken\":\"dd44\",\"password\":\"ee55\"} /cb?code=ff66&state=gg77 "seed":"hh88 ii99" "session":{"id":"jj00"})";
    const std::string clean = MaskSecrets(dirty);
    for (const char* secret : { "aa11", "bb22", "cc33", "dd44", "ee55", "ff66", "gg77", "ii99", "jj00" }) {
        CHECK(clean.find(secret) == std::string::npos);
    }
    const std::string addresses = R"({"tokenAddress":"So11111111111111111111111111111111111111112","wallet":"7xKXtg2C"})";
    CHECK(MaskSecrets(addresses) == addresses);

    // Telemetry classification
    Options def = Args({});
    CHECK(ClassifyBlockedRequest(L"https://trade.padre.gg/frontend-logs/v1", def) == BlockCategory::FrontendLogs);
    CHECK(ClassifyBlockedRequest(L"https://trade.padre.gg/token-interactions/hover?x=1", def)
          == BlockCategory::HoverTelemetry);
    CHECK(ClassifyBlockedRequest(L"https://dd.padre.gg/api/v2/rum", def) == BlockCategory::Datadog);
    CHECK(ClassifyBlockedRequest(L"https://rum.datadoghq-browser-agent.com/api/v2/logs", def)
          == BlockCategory::Datadog);
    CHECK(ClassifyBlockedRequest(L"https://api-js.mixpanel.com/track/", def) == BlockCategory::Mixpanel);
    CHECK(ClassifyBlockedRequest(L"https://o123.ingest.sentry.io/api/1/envelope/", def) == BlockCategory::Sentry);
    // Trading / auth must never be blocked
    CHECK(ClassifyBlockedRequest(L"https://trade.padre.gg/api/orders", def) == BlockCategory::None);
    CHECK(ClassifyBlockedRequest(L"https://accounts.google.com/o/oauth2/v2/auth", def) == BlockCategory::None);
    CHECK(ClassifyBlockedRequest(L"https://twitter-public.padre.gg/feed", def) == BlockCategory::None);
    CHECK(ClassifyBlockedRequest(L"https://thumbnails.padre.gg/abc.png", def) == BlockCategory::None);

    Options nb = Args({L"--no-block-telemetry"});
    CHECK(ClassifyBlockedRequest(L"https://dd.padre.gg/rum", nb) == BlockCategory::None);

    // Cookie parser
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

    // Command line and flags
    Options o = Args({});
    CHECK(!o.devtools && !o.noEco && !o.explicitArgs && o.maxHeapMb == 0);
    const std::wstring base = BuildBrowserArgs(o);
    CHECK(base.find(L"msSmartScreenProtection") != std::wstring::npos);
    CHECK(base.find(L"--disable-component-update") != std::wstring::npos);
    CHECK(base.find(L"max-old-space-size") == std::wstring::npos);  // no JS memory limit by default
    CHECK(BuildControlPanelArgs(o).empty());

    o = Args({L"--no-eco", L"--max-heap=512"});
    const std::wstring tuned = BuildBrowserArgs(o);
    CHECK(tuned.find(L"UseEcoQoSForBackgroundProcess") != std::wstring::npos);
    CHECK(tuned.find(L"--js-flags=--max-old-space-size=512") != std::wstring::npos);
    CHECK(BuildControlPanelArgs(o).find(L"--max-heap=512") != std::wstring::npos);
    CHECK(BuildControlPanelArgs(Args({L"--max-heap=384"})).find(L"--max-heap=384") != std::wstring::npos);

    o = Args({L"--devtools", L"--cdp-port=9222"});
    CHECK(o.devtools && o.cdpPort == 9222);
    CHECK(BuildBrowserArgs(o).find(L"--remote-debugging-address=127.0.0.1 --remote-debugging-port=9222")
          != std::wstring::npos);
    o.staticThumbs = true;
    o.perfCss = true;
    o.noBlockTelemetry = true;
    o.allowHosts = {L"example.com"};
    const std::wstring panelArgs = BuildControlPanelArgs(o);
    CHECK(panelArgs.find(L"--devtools") != std::wstring::npos);
    CHECK(panelArgs.find(L"--no-block-telemetry") != std::wstring::npos);
    CHECK(panelArgs.find(L"--static-thumbs") != std::wstring::npos);
    CHECK(panelArgs.find(L"--cdp-port=9222") != std::wstring::npos);
    CHECK(panelArgs.find(L"--allow-host=example.com") != std::wstring::npos);

    o = Args({L"--cdp-port=99999", L"--max-heap=10"});
    CHECK(o.unknown.size() == 2 && o.cdpPort == 0 && o.maxHeapMb == 0);

    // Removed switches are reported as unknown and change nothing
    o = Args({L"--safe", L"--keep-smartscreen", L"--block-twitter", L"--block-chart-preload",
              L"--hide-thumbs", L"--batch-ms=250", L"--debug", L"--debug-all", L"--debug-network", L"--profile",
              L"--trace"});
    CHECK(o.unknown.size() == 11);
    CHECK(BuildBrowserArgs(o) == base);

    o = Args({L"--extra-args=--foo"});
    CHECK(BuildBrowserArgs(o).size() > 6 &&
          BuildBrowserArgs(o).substr(BuildBrowserArgs(o).size() - 6) == L" --foo");
    o = Args({L"--allow-host=A.com, b.org,,", L"--devtools"});
    CHECK(o.allowHosts.size() == 2 && o.allowHosts[0] == L"a.com" && o.devtools);
    CHECK(Args({L"/?"}).help && Args({L"--help"}).help);
    CHECK(!UsageText().empty());

    // Cloudflare Image Resizing rewrite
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

    // Cloudflare RUM / Insights + --trenches-opt + mock responses
    CHECK(ClassifyBlockedRequest(L"https://static.cloudflareinsights.com/beacon.min.js", def)
          == BlockCategory::CloudflareInsights);
    CHECK(ClassifyBlockedRequest(L"https://trade.padre.gg/cdn-cgi/rum", def) == BlockCategory::CloudflareInsights);
    CHECK(ClassifyBlockedRequest(L"https://mixpanel.com/track", def) == BlockCategory::Mixpanel);

    CHECK(GetMockResponseForCategory(BlockCategory::Datadog, false, false, false).statusCode == 202);
    CHECK(GetMockResponseForCategory(BlockCategory::Mixpanel, false, false, false).statusCode == 200);
    CHECK(GetMockResponseForCategory(BlockCategory::CloudflareInsights, false, false, false).statusCode == 204);
    CHECK(GetMockResponseForCategory(BlockCategory::Mixpanel, true, false, false).statusCode == 204);

    Options preset = Args({L"--trenches-opt"});
    CHECK(preset.staticThumbs && preset.perfCss && preset.hideBars && preset.unknown.empty());

    std::printf("logic_test: %d passed, %d failed\n", g_ok, g_fail);
    return g_fail == 0 ? 0 : 1;
}
