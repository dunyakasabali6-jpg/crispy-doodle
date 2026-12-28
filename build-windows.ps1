$ErrorActionPreference = 'Stop'
$version = '1.0.4443.33'
New-Item -ItemType Directory -Force deps | Out-Null
Invoke-WebRequest 'https://dist.nuget.org/win-x86-commandline/latest/nuget.exe' -OutFile nuget.exe
.\nuget.exe install Microsoft.Web.WebView2 -Version $version -OutputDirectory deps -ExcludeVersion
if (Test-Path 'deps/webview2') { Remove-Item 'deps/webview2' -Recurse -Force }
Move-Item 'deps/Microsoft.Web.WebView2' 'deps/webview2'
cmake -S . -B build -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
