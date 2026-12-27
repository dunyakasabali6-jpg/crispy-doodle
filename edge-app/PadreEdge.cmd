@echo off
rem Padre Terminal - Edge uygulama penceresi (Google ile giris burada calisir).
rem   PadreEdge.cmd       normal
rem   PadreEdge.cmd eco   takilma/yavaslik olursa (Windows EcoQoS kisitlamasi kapali).
rem                       Once acik Padre (Edge) pencerelerini kapat.
setlocal
set "FLAGS=--js-flags=--max-old-space-size=384 --disable-background-networking --no-first-run"
if /I "%~1"=="eco" set "FLAGS=%FLAGS% --disable-features=UseEcoQoSForBackgroundProcess"
start "" msedge.exe --user-data-dir="%LOCALAPPDATA%\PadreEdge" --app=https://trade.padre.gg/ %FLAGS%
