# Build and run desktop-vision/test/test_sync_cache.cpp (board-change cache self-test).
# Requires the object files produced by ..\_build_vision.ps1.
param(
  [string]$Root = '',
  [string]$OpenCvInstall = $env:OPENCV_STATIC_ROOT,
  [string]$MsvcRoot = $env:MSVC_ROOT,
  [string]$WinSdkRoot = $env:WIN_SDK_ROOT,
  [string]$WinSdkVer = $(if ($env:WIN_SDK_VER) { $env:WIN_SDK_VER } else { '10.0.26100.0' })
)
$ErrorActionPreference = 'Stop'
if (!$Root) { $Root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path }
if (!$OpenCvInstall) { throw 'OPENCV_STATIC_ROOT is not set (OpenCV static install prefix)' }
if (!$MsvcRoot) {
  $cands = @()
  $cands += Get-ChildItem 'C:/Program Files*/Microsoft Visual Studio/*/*/VC/Tools/MSVC/*' -Directory -ErrorAction SilentlyContinue
  $cands = $cands | Where-Object { Test-Path (Join-Path $_.FullName 'bin/Hostx64/x64/cl.exe') } | Sort-Object FullName
  if (!$cands) { throw 'MSVC cl.exe not found; set MSVC_ROOT' }
  $MsvcRoot = $cands[-1].FullName
}
if (!$WinSdkRoot) {
  foreach ($d in @('C:/Program Files (x86)/Windows Kits/10', 'C:/Program Files/Windows Kits/10')) {
    if (Test-Path (Join-Path $d 'Include')) { $WinSdkRoot = $d; break }
  }
}
if (!$WinSdkRoot) { throw 'Windows SDK not found; set WIN_SDK_ROOT' }
$MsvcRoot = ($MsvcRoot -replace '/', '\') -replace '\\$', ''
$WinSdkRoot = ($WinSdkRoot -replace '/', '\') -replace '\\$', ''
$OpenCvInstall = $OpenCvInstall -replace '\\$', ''

$env:INCLUDE = "$MsvcRoot\include;$WinSdkRoot\Include\$WinSdkVer\ucrt;$WinSdkRoot\Include\$WinSdkVer\um;$WinSdkRoot\Include\$WinSdkVer\shared;$WinSdkRoot\Include\$WinSdkVer\winrt;$WinSdkRoot\Include\$WinSdkVer\cppwinrt;$OpenCvInstall\include"
$env:LIB = "$MsvcRoot\lib\x64;$WinSdkRoot\Lib\$WinSdkVer\ucrt\x64;$WinSdkRoot\Lib\$WinSdkVer\um\x64;$OpenCvInstall\x64\vc18\staticlib"
$env:PATH = "$MsvcRoot\bin\Hostx64\x64;$env:PATH"

$visionRoot = Join-Path $Root 'desktop-vision'
$obj = Join-Path $visionRoot 'build\obj'
New-Item -ItemType Directory -Force -Path $obj | Out-Null
$cl = "$MsvcRoot\bin\Hostx64\x64\cl.exe"
$lk = "$MsvcRoot\bin\Hostx64\x64\link.exe"

& $cl /nologo /c /O2 /MT /EHsc /std:c++17 /utf-8 "/I$visionRoot\src" /DNDEBUG /wd4244 /wd4267 /wd4996 "/Fo$obj\test_sync_cache.obj" "$visionRoot\test\test_sync_cache.cpp"
if ($LASTEXITCODE -ne 0) { Write-Output 'COMPILE FAIL'; exit 1 }

$cvLibs = @('opencv_imgcodecs500.lib','opencv_imgproc500.lib','opencv_geometry500.lib','opencv_flann500.lib','opencv_core500.lib','opencv_dnn500.lib','libprotobuf.lib','libjpeg-turbo.lib','libpng.lib','libclapack.lib','zlib.lib','ittnotify.lib','libtiff.lib','libwebp.lib','libopenjp2.lib')
& $lk /nologo "/OUT:$obj\test_sync_cache.exe" /SUBSYSTEM:CONSOLE /LTCG /OPT:REF /OPT:ICF /MACHINE:X64 `
  "$obj\test_sync_cache.obj" "$obj\gbscreen.obj" "$obj\gbadaptive.obj" "$obj\gbdetector.obj" "$obj\gbsync.obj" "$obj\gb.obj" $cvLibs gdi32.lib user32.lib ole32.lib oleaut32.lib advapi32.lib shell32.lib shlwapi.lib d3d11.lib dxgi.lib
if ($LASTEXITCODE -ne 0) { Write-Output 'LINK FAIL'; exit 1 }

& "$obj\test_sync_cache.exe"
exit $LASTEXITCODE
