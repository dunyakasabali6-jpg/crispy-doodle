# PadreTerminal

Windows x64 native wrapper for `https://trade.padre.gg/`, implemented with C++20, Win32 and Microsoft Edge WebView2.

## Contents

- **Default mode:** preserves the Padre page's appearance and trading/API/WebSocket/auth flows; suppresses only the telemetry endpoints classified in `src/logic.h` and the final WebView2 request handler.
- **Optional `/trenches` optimizer:** static Cloudflare thumbnails, visual-effect reduction and bar layout changes. All are opt-in via command-line flags.
- **Recording:** started from the control panel without a restart. Two tours produce `report.md` and raw data on the Desktop.
- **Sign-in:** by cookie/localStorage import only. Google, Telegram and Turnkey login windows are blocked. Other external links still open in your default browser.

## Build

Requirements: Windows 10/11 x64, Visual Studio 2022 C++ workload, CMake 3.20+, and the Microsoft Edge WebView2 Evergreen Runtime.

Run from a Visual Studio Developer PowerShell:

```powershell
.\build-windows.ps1
```

The script downloads the pinned WebView2 SDK NuGet package, configures CMake, builds the application and runs CTest. The same steps run in `.github/workflows/windows.yml`; pushing a `v*` tag builds a ZIP and attaches it to a GitHub Release.

## Run

```powershell
# Normal mode: telemetry suppression enabled, original page experience retained
.\PadreTerminal.exe

# Turn on all three /trenches options
.\PadreTerminal.exe --trenches-opt

# Disable telemetry suppression temporarily for A/B comparison
.\PadreTerminal.exe --no-block-telemetry
```

### Sign-in

No cookie file is picked up automatically and none can be passed on the command line. Open the panel (`Ctrl+Shift+Up`) and drop the file on it; the session is then kept in the app profile. Accepted formats are a Netscape `cookies.txt` or a JSON file shaped like this:

```json
{
  "cookies": [
    { "domain": "trade.padre.gg", "name": "NAME", "value": "VALUE", "path": "/",
      "secure": true, "httpOnly": true, "session": true, "sameSite": "lax" }
  ],
  "localStorage": {}
}
```

Treat cookie files as passwords: do not share or commit them.

### Supported flags

`--devtools`, `--no-eco`, `--no-block-telemetry`, `--cdp-port=PORT`, `--max-heap=MB`, `--static-thumbs`, `--perf-css`, `--hide-bars`, `--trenches-opt`, `--allow-host=host1,host2` and `--extra-args="..."`.

No JS memory limit is set unless you pass `--max-heap` (or set it in the control panel).

## Control panel

`Ctrl+Shift+Up` opens it: capture controls and live numbers, the three `/trenches` options, cookie import and the advanced settings. Changing options restarts the app; recording does not.

## Recording

**Full capture** reloads the page and records two tours, 3 minutes each by default (1-30, set in the panel). The panel closes so it does not disturb the numbers; the window title shows `REC mm:ss`. **Stop** ends early. `Ctrl+Shift+E` writes the report so far and opens its folder.

| Tour | Collects | Used for |
|---|---|---|
| 1. Measure | requests, WebSocket/SSE sizes and types, errors, long tasks, FPS, CPU/RAM | performance numbers |
| 2. Audit | the same, plus JS/CSS coverage, text response bodies and message samples | junk detection |

**Trace 10s** saves a Chrome trace, during a capture or on its own.

```
Desktop\PadreTerminal-<time>\
  report.md    summary, junk candidates, blocked, /trenches, scripts, unused code, polling, errors
  raw\         requests, blocked, ws, errors, metrics, bodies.jsonl, coverage.json, trace-N.json, bodies\
```

Data is written while it arrives. `report.md` is refreshed every 30 s and when the app closes.

Limits: bodies up to 2 MB each and 200 MB per recording, once per URL; 20 message samples per type; coverage is taken for the main page only, not for workers or iframes.

## Output and privacy

Recordings are masked before they reach the disk:

- Cookie, authorization, token, API key, session, private key, seed and password fields are hidden. Request headers and POST data are never recorded.
- Query strings are cut from URLs. Wallet and mint addresses stay.
- For sign-in and wallet-export endpoints (by host and path), no body or message content is recorded.
- JS and CSS files are saved as served, except that JWT-shaped strings are hidden.

Masking goes by field name and endpoint, so it cannot catch a secret the site puts in an unexpected place. Look through a recording before you share it. The app log is in `%LOCALAPPDATA%\PadreTerminal\log.txt`.

The optimizer flags are opt-in and route-scoped where stated. Verify trading, wallet and order flows in a test account before relying on any custom performance profile.

## Notes

- The WebView2 SDK is downloaded during the build; it is not vendored in this repository.
- The target is Windows x64. A native `.exe` is produced by the Windows workflow.
- WebView2 Evergreen Runtime must be installed on the target PC.
- `PadreTerminal.exe` is unsigned; Smart App Control enforcement may block it.
- The block list is `kBlockRules` in `src/logic.h`.
