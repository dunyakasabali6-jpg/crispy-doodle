# PadreTerminal

Windows x64 native wrapper for `https://trade.padre.gg/`, implemented with C++20, Win32 and Microsoft Edge WebView2.

## Contents

- **Default mode:** preserves the Padre page's appearance and trading/API/WebSocket/auth flows; suppresses only the telemetry endpoints classified in `src/logic.h` and the final WebView2 request handler.
- **Optional `/trenches` optimizer:** static Cloudflare thumbnails, visual-effect reduction, optional Twitter/chart preload/thumbnail handling, bar layout changes and WebSocket batching. All are opt-in via command-line flags.
- **Diagnostics:** native WebView2 process sampling, CDP metrics/events, optional Network/WS counters, in-page profiler, JSON dumps and Chrome trace output.
- **Cookie/localStorage import:** accepts Netscape `cookies.txt` or JSON `cookies.json`. Keep real credential files private; they are excluded from Git by `.gitignore`.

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

# Full diagnostics (DevTools + profiler + Network/WS counters)
.\PadreTerminal.exe --debug-all

# Start a Chrome trace automatically
.\PadreTerminal.exe --debug-all --trace

# Turn on the optional /trenches optimizer bundle
.\PadreTerminal.exe --trenches-opt

# Optimizer + diagnostics
.\PadreTerminal.exe --trenches-opt --debug-all --trace

# Disable telemetry suppression temporarily for A/B comparison
.\PadreTerminal.exe --no-block-telemetry

# Import a specific cookie JSON/TXT file (pass the path as an extra argument)
.\PadreTerminal.exe .\cookies.json
```

### Supported flags

`--safe`, `--devtools`, `--no-eco`, `--keep-smartscreen`, `--no-block-telemetry`, `--debug`, `--debug-network`, `--profile`, `--debug-all`, `--trace`, `--cdp-port=PORT`, `--max-heap=MB`, `--static-thumbs`, `--perf-css`, `--block-twitter`, `--block-chart-preload`, `--hide-bars`, `--hide-thumbs`, `--batch-ms=N`, `--trenches-opt`, `--allow-host=host1,host2` and `--extra-args="..."`.

Press `Ctrl+Shift+Up` in the main application window to open the control panel. It
shows the current mode and lets you change all supported startup flags. Choosing
**Uygula ve yeniden baslat** closes the current process and starts a new one with the
selected options. Hover over a feature for a short description. With `--profile`
enabled, the panel also refreshes duration/route, FPS/jank, WebSocket, HTTP,
LoAF/LT and DOM churn statistics.

## Output and privacy

Logs and profiler output are written under `%LOCALAPPDATA%\PadreTerminal\`. The diagnostic code records endpoint summaries and message types, not cookies, auth tokens or raw WebSocket payloads. Treat `cookies.txt` / `cookies.json` as passwords: do not share them or commit them.

The optimizer flags are opt-in and route-scoped where stated. Verify trading, wallet, login and order flows in a test account before relying on any custom performance profile. `--safe` disables injected script and request rewriting/blocking.

## Notes

- The WebView2 SDK is downloaded during the build; it is not vendored in this repository.
- The target is Windows x64. A native `.exe` is produced by the Windows workflow, not by the Linux source-validation environment.
- WebView2 Evergreen Runtime must be installed on the target PC.

## Existing Edge and MSI paths

- `edge-app\PadreEdge.cmd` opens the real Edge browser with a separate profile.
- `edge-app\PadreEdge-EXTENSIONS.cmd` opens the extension settings page for the optional
  `extension\` folder.
- The existing `build.yml` workflow also stages the portable folder and builds the WiX MSI.
- `PadreTerminal.exe` and the MSI are unsigned; Smart App Control enforcement may block them.
