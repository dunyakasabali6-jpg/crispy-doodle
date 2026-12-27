// logic.h birim testi - bagimlilik yok.
//   g++ -std=c++20 -o logic_test tests/logic_test.cpp && ./logic_test
#include <cstdio>
#include <string>
#include <vector>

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
    CHECK(ExtractHttpsHost(L"https://trade.padre.gg/", h) && h == L"trade.padre.gg");
    CHECK(ExtractHttpsHost(L"HTTPS://Trade.Padre.GG:443/x?y#z", h) && h == L"trade.padre.gg");
    CHECK(!ExtractHttpsHost(L"http://trade.padre.gg/", h));
    CHECK(!ExtractHttpsHost(L"https://user@trade.padre.gg/", h));
    CHECK(!ExtractHttpsHost(L"https://trade.padre.gg:abc/", h));
    CHECK(!ExtractHttpsHost(L"https://.padre.gg/", h));
    CHECK(ExtractHttpsHost(L"https://trade.padre.gg\\@evil.com/", h) && h == L"trade.padre.gg");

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
    CHECK(!IsPopupUrlAllowed(L"https://accounts.google.com/"));
    CHECK(!IsPopupUrlAllowed(L"https://x.firebaseapp.com/__/auth/handler"));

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

    Options o = Args({});
    CHECK(!o.safe && !o.devtools && !o.noEco && !o.explicitArgs);
    const std::wstring base = BuildBrowserArgs(o);
    CHECK(base ==
          L"--disable-features=msWebOOUI,msPdfOOUI --js-flags=--max-old-space-size=384 "
          L"--disable-background-networking");

    o = Args({L"--no-eco"});
    CHECK(BuildBrowserArgs(o).find(L"msPdfOOUI,UseEcoQoSForBackgroundProcess ") != std::wstring::npos);
    o = Args({L"--safe"});
    CHECK(BuildBrowserArgs(o).empty());
    o = Args({L"--safe", L"--extra-args=--foo"});
    CHECK(BuildBrowserArgs(o) == L"--foo");
    o = Args({L"--extra-args=--js-flags=--max-old-space-size=512"});
    CHECK(BuildBrowserArgs(o) == base + L" --js-flags=--max-old-space-size=512");
    o = Args({L"--allow-host=A.com, b.org,,", L"--devtools"});
    CHECK(o.allowHosts.size() == 2 && o.allowHosts[0] == L"a.com" && o.devtools);
    o = Args({L"--profile=a", L"duz"});
    CHECK(o.unknown.size() == 2);
    CHECK(Args({L"/?"}).help && Args({L"--help"}).help);
    CHECK(!UsageText().empty());

    std::printf("logic_test: %d gecti, %d kaldi\n", g_ok, g_fail);
    return g_fail == 0 ? 0 : 1;
}
