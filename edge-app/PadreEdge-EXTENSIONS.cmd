@echo off
rem Istege bagli, BIR KERE: Padre Lite eklentisini PadreEdge profiline kur.
rem   1) Acilan sayfada "Gelistirici modu"nu ac
rem   2) "Paketlenmemis oge yukle" -> bu paketteki  extension\  klasoru
rem   3) Pencereyi kapat, PadreEdge.cmd ile ac.
rem extension\ klasorunu sonradan tasima ya da silme.
start "" msedge.exe --user-data-dir="%LOCALAPPDATA%\PadreEdge" --no-first-run edge://extensions/
