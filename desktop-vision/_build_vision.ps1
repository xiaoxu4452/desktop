# Build desktop-vision GomokuVision.exe and GomokuVision.dll against static OpenCV 5.0.0 libraries.
#
# Required environment (or pass the matching parameters):
#   OPENCV_STATIC_ROOT  OpenCV static install prefix containing include\ and x64\vc18\staticlib\
#   MSVC_ROOT           MSVC toolchain directory containing bin\Hostx64\x64\cl.exe
#   WIN_SDK_ROOT        Windows SDK root (for example C:\Program Files (x86)\Windows Kits\10)
#   WIN_SDK_VER         Windows SDK version (default: 10.0.26100.0)
#
# Output: desktop-vision/build/GomokuVision.exe and desktop-vision/build/GomokuVision.dll
param(
  [string]$Root = '',
  [string]$OpenCvInstall = $env:OPENCV_STATIC_ROOT,
  [string]$MsvcRoot = $env:MSVC_ROOT,
  [string]$WinSdkRoot = $env:WIN_SDK_ROOT,
  [string]$WinSdkVer = $(if ($env:WIN_SDK_VER) { $env:WIN_SDK_VER } else { '10.0.26100.0' })
)
$ErrorActionPreference = 'Stop'
if (!$Root) { $Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path }
if (!$OpenCvInstall) { throw 'OPENCV_STATIC_ROOT is not set (OpenCV static install prefix)' }
if (!$MsvcRoot) {
  $cands = @()
  $cands += Get-ChildItem 'C:/Program Files*/Microsoft Visual Studio/*/*/VC/Tools/MSVC/*' -Directory -ErrorAction SilentlyContinue
  $cands = $cands | Where-Object { Test-Path (Join-Path $_.FullName 'bin/Hostx64/x64/cl.exe') } | Sort-Object FullName
  if (!$cands) { throw 'MSVC cl.exe not found; set MSVC_ROOT' }
  $MsvcRoot = $cands[-1].FullName
}
$MsvcRoot = $MsvcRoot -replace '/', '\'
if (!$WinSdkRoot) {
  foreach ($d in @('C:/Program Files (x86)/Windows Kits/10', 'C:/Program Files/Windows Kits/10')) {
    if (Test-Path (Join-Path $d 'Include')) { $WinSdkRoot = $d; break }
  }
}
if (!$WinSdkRoot) { throw 'Windows SDK not found; set WIN_SDK_ROOT' }
$WinSdkRoot = $WinSdkRoot -replace '/', '\'
$MsvcRoot = $MsvcRoot -replace '\\$', ''
$WinSdkRoot = $WinSdkRoot -replace '\\$', ''
$OpenCvInstall = $OpenCvInstall -replace '\\$', ''

$env:INCLUDE = "$MsvcRoot\include;$WinSdkRoot\Include\$WinSdkVer\ucrt;$WinSdkRoot\Include\$WinSdkVer\um;$WinSdkRoot\Include\$WinSdkVer\shared;$WinSdkRoot\Include\$WinSdkVer\winrt;$WinSdkRoot\Include\$WinSdkVer\cppwinrt;$OpenCvInstall\include"
$env:LIB = "$MsvcRoot\lib\x64;$WinSdkRoot\Lib\$WinSdkVer\ucrt\x64;$WinSdkRoot\Lib\$WinSdkVer\um\x64;$OpenCvInstall\x64\vc18\staticlib"
$env:PATH = "$MsvcRoot\bin\Hostx64\x64;$WinSdkRoot\bin\$WinSdkVer\x64;$env:PATH"

$visionRoot = Join-Path $Root 'desktop-vision'
$obj = Join-Path $visionRoot 'build\obj'
New-Item -ItemType Directory -Force -Path $obj | Out-Null
$cl = "$MsvcRoot\bin\Hostx64\x64\cl.exe"
$lk = "$MsvcRoot\bin\Hostx64\x64\link.exe"
$db = "$MsvcRoot\bin\Hostx64\x64\dumpbin.exe"
$rc = "$WinSdkRoot\bin\$WinSdkVer\x64\rc.exe"

$srcs = @('gb','gbadaptive','gbdetector','gbrecognize','gbscreen','gbsync','gbcnn','gbscanapi','gbhttp','gbpipe','main','gbloader','gbdll')
foreach ($s in $srcs) {
  $log = Join-Path $obj "$s.log"
  & $cl /nologo /c /O2 /Os /GL /MT /EHsc /std:c++17 /utf-8 /DUNICODE /D_UNICODE /DNDEBUG /wd4244 /wd4267 /wd4996 "/Fo$obj\$s.obj" "$visionRoot\src\$s.cpp" 2>&1 | Out-File -Encoding utf8 $log
  if ($LASTEXITCODE -ne 0) { Write-Output "COMPILE FAIL $s"; Get-Content $log -Tail 20; exit 1 }
  Write-Output "ok $s"
}

# Resource script: embed an asInvoker manifest and version information so the
# standalone executable has standard Windows version metadata.
& $rc /nologo "/fo$obj\res.res" "$visionRoot\src\res.rc" 2>&1 | Out-File -Encoding utf8 "$obj\rc.log"
if ($LASTEXITCODE -ne 0) { Write-Output 'RC FAIL'; Get-Content "$obj\rc.log" -Tail 20; exit 1 }
Write-Output 'ok res.rc'

& $lk /nologo "/OUT:$visionRoot\build\GomokuVision.exe" /SUBSYSTEM:CONSOLE /MANIFEST:NO /LTCG /OPT:REF /OPT:ICF /MACHINE:X64 "$obj\gb.obj" "$obj\gbhttp.obj" "$obj\gbpipe.obj" "$obj\main.obj" "$obj\gbloader.obj" "$obj\res.res" ws2_32.lib user32.lib gdi32.lib advapi32.lib 2>&1 | Out-File -Encoding utf8 "$obj\link-exe.log"
if ($LASTEXITCODE -ne 0) { Write-Output 'LINK EXE FAIL'; Get-Content "$obj\link-exe.log" -Tail 20; exit 1 }

$cvLibs = @('opencv_imgcodecs500.lib','opencv_imgproc500.lib','opencv_geometry500.lib','opencv_flann500.lib','opencv_core500.lib','opencv_dnn500.lib','libprotobuf.lib','libjpeg-turbo.lib','libpng.lib','libclapack.lib','zlib.lib','ittnotify.lib','libtiff.lib','libwebp.lib','libopenjp2.lib')
& $lk /nologo /DLL "/OUT:$visionRoot\build\GomokuVision.dll" /LTCG /OPT:REF /OPT:ICF /MACHINE:X64 "$obj\gb.obj" "$obj\gbadaptive.obj" "$obj\gbdetector.obj" "$obj\gbrecognize.obj" "$obj\gbscreen.obj" "$obj\gbsync.obj" "$obj\gbscanapi.obj" "$obj\gbcnn.obj" "$obj\gbdll.obj" $cvLibs gdi32.lib user32.lib ole32.lib oleaut32.lib advapi32.lib shell32.lib shlwapi.lib d3d11.lib dxgi.lib 2>&1 | Out-File -Encoding utf8 "$obj\link-dll.log"
if ($LASTEXITCODE -ne 0) { Write-Output 'LINK DLL FAIL'; Get-Content "$obj\link-dll.log" -Tail 25; exit 1 }

& $db /nologo /EXPORTS "$visionRoot\build\GomokuVision.dll" 2>&1 | Out-File -Encoding utf8 "$obj\exports.log"
foreach ($fn in @('GbvScan','GbvScanImage','GbvRecognizeJson','GbvVersion')) {
  if (-not (Select-String -Path "$obj\exports.log" -Pattern $fn -Quiet)) { Write-Output "MISSING EXPORT $fn"; exit 1 }
}
Write-Output 'EXPORTS OK'
Get-Item "$visionRoot\build\GomokuVision.exe", "$visionRoot\build\GomokuVision.dll" | Select-Object Name, Length, LastWriteTime
