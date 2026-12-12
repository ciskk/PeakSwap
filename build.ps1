$ErrorActionPreference = "Stop"

$ProjectRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $ProjectRoot

$VsPath = "C:\Program Files\Microsoft Visual Studio\18\Community"
$VsWhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path "$VsPath\VC\Auxiliary\Build\vcvars64.bat")) {
    if (Test-Path $VsWhere) {
        $Detected = & $VsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($Detected) {
            $VsPath = $Detected.Trim()
        }
    }
}

$Vcvars = Join-Path $VsPath "VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $Vcvars)) {
    throw "vcvars64.bat not found at $Vcvars"
}

$Ninja = Join-Path $VsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
if (-not (Test-Path $Ninja)) {
    $NinjaCmd = Get-Command ninja -ErrorAction SilentlyContinue
    if ($NinjaCmd) {
        $Ninja = $NinjaCmd.Source
    } else {
        throw "ninja.exe not found"
    }
}

$Cmake = "cmake"
$CmakeCmd = Get-Command cmake -ErrorAction SilentlyContinue
if ($CmakeCmd) {
    $Cmake = $CmakeCmd.Source
} elseif (Test-Path "C:\src\cmake\bin\cmake.exe") {
    $Cmake = "C:\src\cmake\bin\cmake.exe"
}

$BuildDir = Join-Path $ProjectRoot "build"
$CmdLine = "`"$Vcvars`" >nul && `"$Cmake`" -S `"$ProjectRoot`" -B `"$BuildDir`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$Ninja`" -DCMAKE_BUILD_TYPE=Release && `"$Cmake`" --build `"$BuildDir`" --clean-first"

Write-Host "Configuring and building PeakSwap (Release x64)..."
cmd /c $CmdLine
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}

$DspTestExe = Join-Path $BuildDir "peakswap_dsp_tests.exe"
Write-Host "Running DSP unit tests..."
& $DspTestExe
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}

$ApoTestExe = Join-Path $BuildDir "peakswap_apo_tests.exe"
Write-Host "Running APO COM + IPC integration tests..."
& $ApoTestExe
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}

$InstallerExe = Join-Path $BuildDir "PeakSwap.Installer.exe"
Write-Host "Running Installer non-destructive self-test..."
& $InstallerExe --self-test
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}

Write-Host "Build and all tests succeeded."
