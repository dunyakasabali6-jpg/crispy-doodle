// Recorder, masking and report tests with fake CDP events.
//   g++ -std=c++20 -pthread -o recorder_test tests/recorder_test.cpp && ./recorder_test
#include "../src/recorder.h"
#include <cstdio>
#include <iterator>
#include <sstream>

using namespace padre;
using json::Value;

static int g_fail = 0;
static int g_ok = 0;
#define CHECK(cond)                                                      \
    do {                                                                 \
        if (cond) ++g_ok;                                                \
        else { ++g_fail; std::printf("FAIL  %s:%d  %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)

static Value J(const std::string& text) {
    Value v;
    if (!json::Parse(text, v)) { ++g_fail; std::printf("BAD JSON: %s\n", text.c_str()); }
    return v;
}
static std::string Slurp(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}
static bool Has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

static void Request(Recorder& r, const std::string& id, const std::string& url, const std::string& type,
                    const std::string& mime, int bytes, BodyRequest* body = nullptr, const std::string& session = "") {
    r.OnEvent("Network.requestWillBeSent", J("{\"requestId\":\"" + id + "\",\"timestamp\":1,\"type\":\"" + type +
              "\",\"request\":{\"url\":\"" + url + "\",\"headers\":{\"Authorization\":\"Bearer HDRSECRET\"},"
              "\"postData\":\"POSTSECRET\"},\"initiator\":{\"type\":\"script\",\"stack\":{\"callFrames\":"
              "[{\"url\":\"https://trade.padre.gg/assets/app.js\"}]}}}"), session);
    r.OnEvent("Network.responseReceived", J("{\"requestId\":\"" + id + "\",\"response\":{\"status\":200,\"mimeType\":\"" + mime + "\"}}"), session);
    const BodyRequest b = r.OnEvent("Network.loadingFinished", J("{\"requestId\":\"" + id +
              "\",\"timestamp\":1.5,\"encodedDataLength\":" + std::to_string(bytes) + "}"), session);
    if (body) *body = b;
}

int main() {
    // JSON round trip, including escapes and surrogate pairs
    CHECK(json::Dump(J(R"({"a":[1,2.5,true,null,"x\n\"y\""],"b":{}})")) == R"({"a":[1,2.5,true,null,"x\n\"y\""],"b":{}})");
    CHECK(J(R"("\ud83d\ude00")").Str() == "\xF0\x9F\x98\x80");
    Value bad;
    CHECK(!json::Parse("{\"a\":", bad) && !json::Parse("[1,]", bad) && !json::Parse("{} x", bad));

    // Field-name scrubbing keeps the JSON valid and the addresses readable
    Value v = J(R"({"accessToken":"AAAA1","token":{"mint":"So11111111111111111111111111111111111111112","session":"BBBB2"},
        "baseToken":"So11111111111111111111111111111111111111112","headers":[{"name":"Set-Cookie","value":"CCCC3"}],
        "privateKey":"5Kd3NBUAdUnhyzenEwVLy0pBKxSwXvE9FMPyR4UKZvpe","note":"go to https://a.com/cb?code=DDDD4 now",
        "jwt2":"eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxIn0.c2lnbmF0dXJl","wallet":"7xKXtg2CW87d97TXJSDpbD5jBkheTqA83TZRuJosgAsU"})");
    ScrubJson(v);
    const std::string scrubbed = json::Dump(v);
    for (const char* s : { "AAAA1", "BBBB2", "CCCC3", "DDDD4", "5Kd3NBUA", "eyJhbGci" }) CHECK(!Has(scrubbed, s));
    CHECK(Has(scrubbed, "So11111111111111111111111111111111111111112"));
    CHECK(Has(scrubbed, "7xKXtg2CW87d97TXJSDpbD5jBkheTqA83TZRuJosgAsU"));
    Value again;
    CHECK(json::Parse(scrubbed, again));

    CHECK(IsSensitiveUrl("https://api.turnkey.com/public/v1/submit"));
    CHECK(IsSensitiveUrl("https://trade.padre.gg/api/auth/refresh"));
    CHECK(IsSensitiveUrl("https://trade.padre.gg/api/wallet/export"));
    CHECK(IsSensitiveUrl("wss://trade.padre.gg/session/ws"));
    CHECK(IsSensitiveUrl("https://securetoken.googleapis.com/v1/token"));
    CHECK(!IsSensitiveUrl("https://trade.padre.gg/api/token/So111"));
    CHECK(!IsSensitiveUrl("https://trade.padre.gg/api/orders?session=1"));

    // Junk rules never block data, sockets, sign-in or trading
    UrlStat xhr; xhr.type = "XHR"; xhr.count = 100; xhr.bytes = 1000;
    for (const char* url : { "https://trade.padre.gg/api/orders", "https://x.io/chart/history",
                             "https://rpc.helius.xyz/", "https://trade.padre.gg/api/auth/logs",
                             "https://trade.padre.gg/api/tokens" }) {
        CHECK(std::string(Classify(url, xhr, 100, 0).action) != "block");
    }
    CHECK(std::string(Classify("https://stats.example.com/collect", xhr, 100, 0).action) == "block");
    UrlStat socket; socket.type = "WebSocket";
    CHECK(std::string(Classify("wss://x.io/metrics", socket, 100, 0).action) == "keep");
    CHECK(std::string(Classify("https://trade.padre.gg/catalog/logo", xhr, 1000, 0).action) != "block");

    // Coverage: merged over takes; nested ranges are not counted twice
    CssCoverage css; css.length = 100; css.used = { { 0, 10 }, { 5, 20 }, { 50, 60 } };
    CHECK(CssSize(css).unused == 70);

    const auto dir = std::filesystem::temp_directory_path() / "padre_recorder_test";
    std::filesystem::remove_all(dir);
    {
        Recorder r;
        r.Start(dir);
        r.d.measureSec = 100;
        Request(r, "1", "https://trade.padre.gg/assets/app.js", "Script", "application/javascript", 90000);
        Request(r, "2", "https://trade.padre.gg/api/orders?key=QUERYSECRET", "XHR", "application/json", 500);
        Request(r, "3", "https://stats.example.com/collect", "XHR", "text/plain", 100);
        for (int i = 0; i < 25; ++i) Request(r, "p" + std::to_string(i), "https://trade.padre.gg/api/feed", "Fetch", "application/json", 10);
        CHECK(r.d.requests == 28 && r.d.bytes == 90850);

        r.OnEvent("Network.webSocketCreated", J(R"({"requestId":"w","url":"wss://trade.padre.gg/ws?token=WSSECRET"})"), "");
        r.OnEvent("Network.webSocketFrameReceived", J(R"({"requestId":"w","response":{"opcode":1,"payloadData":"{\"type\":\"tick\",\"token\":\"FRAMESECRET\"}"}})"), "");
        CHECK(r.d.ws["wss://trade.padre.gg/ws?..."].types.count("tick") == 1);

        r.OnEvent("Runtime.exceptionThrown", J(R"({"exceptionDetails":{"exception":{"description":"Error: Bearer ERRSECRET failed"}}})"), "");
        r.OnEvent("CSS.styleSheetAdded", J(R"({"header":{"styleSheetId":"s","sourceURL":"https://trade.padre.gg/a.css","length":200}})"), "");
        r.OnSample(50, 700);
        r.OnSample(30, 900);
        r.OnPage(J(R"({"seconds":2,"fps":40,"jank":3,"longTasks":1,"longMs":80,"mutationsPerSec":12,"nodes":500,
            "path":"/trenches","scripts":{"https://trade.padre.gg/assets/app.js":120},
            "blocked":[{"category":"datadog","method":"POST","url":"https://dd.padre.gg/api"}]})"));
        CHECK(r.d.blockedTotal == 1 && r.d.trenchesSec == 2 && r.d.ramPeak == 900);

        // Audit tour: bodies, sensitive endpoints, hidden iframe session, coverage
        r.BeginTour(2);
        BodyRequest js, api, auth, frame, big;
        Request(r, "1", "https://trade.padre.gg/assets/app.js", "Script", "application/javascript", 90000, &js);
        Request(r, "2", "https://trade.padre.gg/api/me", "XHR", "application/json", 500, &api);
        Request(r, "3", "https://trade.padre.gg/api/auth/session", "XHR", "application/json", 500, &auth);
        r.OnEvent("Target.attachedToTarget", J(R"({"sessionId":"T","targetInfo":{"type":"iframe","url":"https://auth.turnkey.com/frame"}})"), "");
        Request(r, "4", "https://cdn.example.com/inside.json", "XHR", "application/json", 500, &frame, "T");
        Request(r, "5", "https://trade.padre.gg/big.json", "XHR", "application/json", 3 * 1024 * 1024, &big);
        CHECK(js.wanted && api.wanted && !auth.wanted && !frame.wanted && !big.wanted);
        // A cross-origin iframe attaches without a URL: still hidden, and so are its children
        r.OnEvent("Target.attachedToTarget", J(R"({"sessionId":"F","targetInfo":{"type":"iframe","url":""}})"), "");
        r.OnEvent("Target.attachedToTarget", J(R"({"sessionId":"G","targetInfo":{"type":"worker","url":"https://x.io/w.js"}})"), "F");
        BodyRequest unnamed, child;
        Request(r, "6", "https://x.io/a.json", "XHR", "application/json", 10, &unnamed, "F");
        Request(r, "7", "https://x.io/b.json", "XHR", "application/json", 10, &child, "G");
        CHECK(!unnamed.wanted && !child.wanted);
        for (const char* s : { "F", "G" }) {
            r.OnEvent("Runtime.consoleAPICalled", J(R"({"type":"error","args":[{"value":"FRAMECONSOLE"}]})"), s);
        }
        r.OnEvent("Runtime.consoleAPICalled", J(R"({"type":"error","args":[{"value":"AUTHSCRIPT"}],
            "stackTrace":{"callFrames":[{"url":"https://trade.padre.gg/auth/sdk.js"}]}})"), "");
        CHECK(r.d.requests == 28);  // audit traffic does not change the measured numbers
        r.OnBody(js, J(R"({"body":"const s={session:{a:1}};function keep(){}","base64Encoded":false})"));
        r.OnBody(api, J(R"({"body":"{\"email\":\"e\",\"refreshToken\":\"BODYSECRET\"}","base64Encoded":false})"));
        r.OnEvent("Network.webSocketCreated", J(R"({"requestId":"a","url":"wss://trade.padre.gg/auth/ws"})"), "");
        r.OnEvent("Network.webSocketFrameSent", J(R"({"requestId":"a","response":{"opcode":1,"payloadData":"{\"type\":\"HIDDENTYPE\",\"v\":\"AUTHFRAME\"}"}})"), "");
        r.OnEvent("Network.webSocketFrameSent", J(R"({"requestId":"unknown","response":{"opcode":1,"payloadData":"EARLYFRAME"}})"), "");
        r.OnEvent("Network.webSocketCreated", J(R"({"requestId":"w","url":"wss://trade.padre.gg/ws"})"), "");
        for (int i = 0; i < 30; ++i) {
            r.OnEvent("Network.webSocketFrameReceived", J(R"({"requestId":"w","response":{"opcode":1,"payloadData":"{\"type\":\"tick\",\"apiKey\":\"SAMPLESECRET\",\"p\":\"SAMPLEVALUE\"}"}})"), "");
        }
        r.OnJsCoverage(J(R"({"result":[{"url":"https://trade.padre.gg/assets/app.js","functions":[
            {"ranges":[{"startOffset":0,"endOffset":1000,"count":1}]},
            {"ranges":[{"startOffset":100,"endOffset":900,"count":0}]},
            {"ranges":[{"startOffset":200,"endOffset":300,"count":0}]}]}]})"));
        CHECK(JsSize(r.d.js["https://trade.padre.gg/assets/app.js"]).unused == 800);
        r.OnJsCoverage(J(R"({"result":[{"url":"https://trade.padre.gg/assets/app.js","functions":[
            {"ranges":[{"startOffset":100,"endOffset":900,"count":2}]}]}]})"));
        CHECK(JsSize(r.d.js["https://trade.padre.gg/assets/app.js"]).unused == 100);
        r.OnCssCoverage(J(R"({"coverage":[{"styleSheetId":"s","startOffset":0,"endOffset":50,"used":true}]})"));
        r.Note("panel opened during recording");
        r.WriteReport();
        r.Stop();
    }

    // Nothing secret reaches any file
    std::string all;
    size_t files = 0;
    for (const auto& e : std::filesystem::recursive_directory_iterator(dir)) {
        if (e.is_regular_file()) { all += Slurp(e.path()); ++files; }
    }
    CHECK(files >= 8);
    for (const char* s : { "HDRSECRET", "POSTSECRET", "QUERYSECRET", "WSSECRET", "FRAMESECRET", "ERRSECRET",
                           "BODYSECRET", "AUTHFRAME", "HIDDENTYPE", "EARLYFRAME", "SAMPLESECRET", "FRAMECONSOLE", "AUTHSCRIPT" }) {
        if (Has(all, s)) std::printf("LEAK %s\n", s);
        CHECK(!Has(all, s));
    }
    CHECK(Has(Slurp(dir / "raw" / "bodies" / "1.js"), "function keep"));  // source stays intact

    // Every raw line is valid JSON; samples are limited per type
    const std::string wsFile = Slurp(dir / "raw" / "ws.jsonl");
    std::istringstream lines(wsFile);
    std::string line;
    size_t samples = 0, broken = 0;
    while (std::getline(lines, line)) {
        Value parsed;
        if (!json::Parse(line, parsed)) ++broken;
        else if (parsed["sample"].kind != Value::Null) ++samples;
    }
    CHECK(broken == 0 && samples == 20);

    const std::string report = Slurp(dir / "report.md");
    for (const char* part : { "## 1. Summary", "## 2. Junk candidates", "## 3. Blocked (1)", "## 4. /trenches",
                              "## 5. Most expensive", "## 6. Unused", "## 7. Repeated", "## 8. Errors (1)",
                              "## Notes", "Average CPU %: 40.0", "Peak RAM MB: 900",
                              "https://stats.example.com/collect", "block: looks like telemetry",
                              "inspect: frequent polling" }) {
        if (!Has(report, part)) std::printf("MISSING %s\n", part);
        CHECK(Has(report, part));
    }

    // An empty recording shows dashes with a reason, not zeros
    CHECK(Has(BuildReport(Data{}), "Average FPS: \xE2\x80\x94 (no samples)"));

    std::filesystem::remove_all(dir);
    std::printf("recorder_test: %d passed, %d failed\n", g_ok, g_fail);
    return g_fail == 0 ? 0 : 1;
}
