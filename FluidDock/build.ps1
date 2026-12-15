param(
    [string]$Platform = "x64",
    [string]$Configuration = "Release"
)

$ErrorActionPreference = "Stop"

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
    throw "vswhere.exe not found. Visual Studio Build Tools with C++ are required."
}

$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) {
    throw "Visual Studio with C++ x64 build tools not found."
}

$msvcRoot = Get-ChildItem "$vsPath\VC\Tools\MSVC" | Sort-Object Name -Descending | Select-Object -First 1 -ExpandProperty FullName
$kitRoot = "${env:ProgramFiles(x86)}\Windows Kits\10"
$kitVer = Get-ChildItem "$kitRoot\Include" | Sort-Object Name -Descending | Select-Object -First 1 -ExpandProperty Name

$env:INCLUDE = "$msvcRoot\include;$kitRoot\Include\$kitVer\ucrt;$kitRoot\Include\$kitVer\um;$kitRoot\Include\$kitVer\shared;$kitRoot\Include\$kitVer\winrt;$kitRoot\Include\$kitVer\cppwinrt"
$env:LIB = "$msvcRoot\lib\x64;$kitRoot\Lib\$kitVer\ucrt\x64;$kitRoot\Lib\$kitVer\um\x64"

$cl = "$msvcRoot\bin\Hostx64\x64\cl.exe"
$rc = "$kitRoot\bin\$kitVer\x64\rc.exe"

$scriptDir = $PSScriptRoot
$outExe = Join-Path $scriptDir "ProjectValley.exe"
$rcFile = Join-Path $scriptDir "app.rc"
$resFile = Join-Path $scriptDir "app.res"
[string[]]$optFlags = if ($Configuration -eq "Debug") { @("/Od", "/Zi") } else { @("/O2") }

Push-Location $scriptDir
try {
    & $rc /nologo /fo "$resFile" "$rcFile"
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    & $cl /nologo /std:c++20 /EHsc /utf-8 /W1 @optFlags /DUNICODE /D_UNICODE main.cpp "$resFile" "/Fe:$outExe" /link /SUBSYSTEM:WINDOWS d3d11.lib dxgi.lib dxguid.lib dcomp.lib d3dcompiler.lib d2d1.lib dwrite.lib dwmapi.lib user32.lib gdi32.lib shell32.lib ole32.lib oleaut32.lib version.lib propsys.lib uuid.lib iphlpapi.lib windowscodecs.lib runtimeobject.lib powrprof.lib shlwapi.lib shcore.lib setupapi.lib winmm.lib dxva2.lib winhttp.lib comdlg32.lib bcrypt.lib advapi32.lib wlanapi.lib wtsapi32.lib userenv.lib
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
} finally {
    Pop-Location
    Remove-Item -Path (Join-Path $scriptDir "main.obj") -ErrorAction SilentlyContinue
    Remove-Item -Path $resFile -ErrorAction SilentlyContinue
}

if (-not (Test-Path $outExe)) {
    throw "Compilation did not produce $outExe"
}

Write-Output "Built $outExe ($((Get-Item $outExe).Length) bytes) successfully."
