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

$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $vcvars)) {
    throw "vcvars64.bat not found at $vcvars"
}

$scriptDir = $PSScriptRoot
$outExe = Join-Path $scriptDir "NextValleyFluidDock.exe"
$optFlags = if ($Configuration -eq "Debug") { "/Od /Zi" } else { "/O2" }
$batFile = Join-Path $scriptDir "_build_tmp.cmd"

$batContent = @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b 1
cd /d "$scriptDir"
cl.exe /nologo /std:c++20 /EHsc /utf-8 /W1 $optFlags /DUNICODE /D_UNICODE main.cpp /Fe:"$outExe" /link /SUBSYSTEM:WINDOWS d3d11.lib dxgi.lib dxguid.lib dcomp.lib d3dcompiler.lib d2d1.lib dwrite.lib dwmapi.lib user32.lib gdi32.lib shell32.lib ole32.lib oleaut32.lib version.lib propsys.lib uuid.lib iphlpapi.lib windowscodecs.lib runtimeobject.lib powrprof.lib shlwapi.lib shcore.lib setupapi.lib winmm.lib dxva2.lib winhttp.lib comdlg32.lib bcrypt.lib advapi32.lib wlanapi.lib
exit /b %errorlevel%
"@

Set-Content -Path $batFile -Value $batContent -Encoding Ascii
try {
    & cmd.exe /c "`"$batFile`""
    $exitCode = $LASTEXITCODE
} finally {
    Remove-Item -Path $batFile -ErrorAction SilentlyContinue
}

if ($exitCode -ne 0) {
    exit $exitCode
}

if (-not (Test-Path $outExe)) {
    throw "Compilation did not produce $outExe"
}

Remove-Item -Path (Join-Path $scriptDir "main.obj") -ErrorAction SilentlyContinue
Write-Output "Built $outExe ($((Get-Item $outExe).Length) bytes) successfully."
