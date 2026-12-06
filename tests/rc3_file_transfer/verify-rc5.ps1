[CmdletBinding()]
param(
    [string]$Work = (Join-Path ([IO.Path]::GetTempPath()) 'moonlight-rc3-file-transfer'),
    [string]$Config = 'release',
    [string]$QtBin = $env:QT_BIN_DIR,
    [string]$Vcvars = $env:VCVARS64,
    [string]$OpenSslDir = $env:OPENSSL_BIN_DIR
)

$ErrorActionPreference = 'Stop'

function Resolve-Vcvars64([string]$Hint) {
    if ($Hint -and (Test-Path -LiteralPath $Hint -PathType Leaf)) { return $Hint }
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere -PathType Leaf) {
        $installs = & $vswhere -all -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        foreach ($inst in $installs) {
            if (-not $inst) { continue }
            $cand = Join-Path $inst 'VC\Auxiliary\Build\vcvars64.bat'
            if (Test-Path -LiteralPath $cand -PathType Leaf) { return $cand }
        }
    }
    throw "Unable to locate MSVC vcvars64.bat. Pass -Vcvars <path> or set VCVARS64."
}

function Resolve-QtBinDir([string]$Hint) {
    if ($Hint -and (Test-Path -LiteralPath (Join-Path $Hint 'qmake.exe') -PathType Leaf)) { return $Hint }
    if ($env:QTDIR -and (Test-Path -LiteralPath (Join-Path $env:QTDIR 'bin\qmake.exe') -PathType Leaf)) {
        return (Join-Path $env:QTDIR 'bin')
    }
    $cmd = Get-Command qmake.exe -CommandType Application -ErrorAction SilentlyContinue
    if ($cmd) { return (Split-Path -Parent $cmd.Source) }
    throw "Unable to locate Qt 6 bin directory containing qmake.exe. Pass -QtBin <path> or set QT_BIN_DIR / QTDIR."
}

function Resolve-OpenSslDir([string]$Hint, [string]$RepoRoot) {
    $candidates = @()
    if ($Hint) { $candidates += $Hint }
    $candidates += (Join-Path $RepoRoot 'libs\windows\lib\x64')
    $dllCmd = Get-Command 'libcrypto-3-x64.dll' -ErrorAction SilentlyContinue
    if ($dllCmd) { $candidates += (Split-Path -Parent $dllCmd.Source) }
    foreach ($dir in $candidates) {
        if ($dir -and (Test-Path -LiteralPath (Join-Path $dir 'libcrypto-3-x64.dll') -PathType Leaf)) {
            return $dir
        }
    }
    throw "Missing OpenSSL 3 x64 DLLs (libcrypto-3-x64.dll). Run setup-deps.ps1 or pass -OpenSslDir <path>."
}

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repoRoot = (Resolve-Path (Join-Path $scriptDir '..\..')).Path
$proFile = Join-Path $scriptDir 'rc3_file_transfer.pro'
$appProFile = Join-Path $repoRoot 'app\app.pro'
$qmlFile = Join-Path $repoRoot 'app\gui\uu\UuFileTransferWindow.qml'
$qmlImportDir = Join-Path $repoRoot 'app\gui'
$vcvars = Resolve-Vcvars64 $Vcvars
$qtBin = Resolve-QtBinDir $QtBin
$qmake = Join-Path $qtBin 'qmake.exe'
$qmllint = Join-Path $qtBin 'qmllint.exe'
$opensslDir = Resolve-OpenSslDir $OpenSslDir $repoRoot

if (-not (Test-Path $proFile)) { throw "Missing .pro file: $proFile" }
if (-not (Test-Path $appProFile)) { throw "Missing app.pro: $appProFile" }
if (-not (Test-Path $qmlFile)) { throw "Missing QML file: $qmlFile" }
if (-not (Test-Path $qmllint)) { throw "Missing qmllint.exe under: $qtBin" }

# Static guard: production app.pro must register uploadcompanion modules and NEVER fakeuploadcompanionclient.
$appProText = Get-Content -Path $appProFile -Raw -Encoding UTF8
foreach ($req in @(
    'streaming/uploadcompanion/companionhostsettings.cpp',
    'streaming/uploadcompanion/uploadcompanionclient.cpp',
    'streaming/uploadcompanion/uploadqueueengine.cpp',
    'streaming/uploadcompanion/companionhostsettings.h',
    'streaming/uploadcompanion/uploadcompanionclient.h',
    'streaming/uploadcompanion/uploadqueueengine.h'
)) {
    if (-not $appProText.Contains($req)) {
        throw "app.pro is missing required production entry: $req"
    }
}
if ($appProText -match 'fakeuploadcompanionclient') {
    throw "FORBIDDEN: fakeuploadcompanionclient must NEVER be registered in production app.pro!"
}

$buildDir = Join-Path $Work 'build'
$tmpDir = Join-Path $Work 'tmp'
$logDir = Join-Path $Work 'logs'
$screenshotDir = Join-Path $Work 'screenshots'
New-Item -ItemType Directory -Force -Path $buildDir, $tmpDir, $logDir, $screenshotDir | Out-Null

Write-Host "[RC5-C] Repo root      : $repoRoot"
Write-Host "[RC5-C] Work dir       : $Work"
Write-Host "[RC5-C] Build dir      : $buildDir"
Write-Host "[RC5-C] Screenshot dir : $screenshotDir"

# Step 1: qmllint gate (must exit 0)
Write-Host "[RC5-C] Running qmllint on UuFileTransferWindow.qml..."
$lintLog = Join-Path $logDir 'qmllint.log'
$lintOut = & $qmllint -I $qmlImportDir $qmlFile 2>&1
$lintExit = $LASTEXITCODE
$lintOut | Out-File -FilePath $lintLog -Encoding UTF8
if ($lintOut) {
    $lintOut | ForEach-Object { Write-Host $_ }
}
if ($lintExit -ne 0) {
    throw "qmllint failed with exit code $lintExit"
}
Write-Host "[RC5-C] qmllint PASS (exit code 0)"

# Step 2: Build rc3_file_transfer with VS2022 x64 + Qt 6.12.0 qmake + nmake (never jom)
$buildBat = Join-Path $Work 'build_rc5_c.cmd'
$cfgArg = if ($Config.ToLowerInvariant() -eq 'debug') { 'CONFIG+=debug CONFIG-=release' } else { 'CONFIG+=release CONFIG-=debug' }
$batLines = @(
    '@echo off',
    "call `"$vcvars`" || exit /b 1",
    "set `"PATH=$qtBin;%PATH%`"",
    "cd /d `"$buildDir`" || exit /b 1",
    "`"$qmake`" `"$proFile`" $cfgArg || exit /b 1",
    'nmake /NOLOGO || exit /b 1'
)
# cmd.exe scripts must be ASCII-safe (no UTF-8 BOM).
[System.IO.File]::WriteAllLines($buildBat, $batLines, (New-Object System.Text.ASCIIEncoding))

Write-Host "[RC5-C] Running qmake + nmake..."
& cmd.exe /d /c "`"$buildBat`""
if ($LASTEXITCODE -ne 0) {
    throw "Build failed with exit code $LASTEXITCODE"
}

$exeSubDir = if ($Config.ToLowerInvariant() -eq 'debug') { 'debug' } else { 'release' }
$testExe = Join-Path (Join-Path $buildDir $exeSubDir) 'rc3_file_transfer.exe'
if (-not (Test-Path $testExe)) {
    $fallbackExe = Join-Path $buildDir 'rc3_file_transfer.exe'
    if (Test-Path $fallbackExe) {
        $testExe = $fallbackExe
    } else {
        throw "Built test executable not found: $testExe"
    }
}

Write-Host "[RC5-C] Running offscreen QtTest binary: $testExe"

$prevPath = $env:PATH
$prevQpa = $env:QT_QPA_PLATFORM
$prevFont = $env:QT_QPA_FONTDIR
$prevQml = $env:QML_DISABLE_DISK_CACHE
$prevShot = $env:RC5_SCREENSHOT_DIR
$prevTmp = $env:TMP
$prevTemp = $env:TEMP

$testExit = 1
$testOutput = @()
try {
    $env:PATH = "$opensslDir;$qtBin;$prevPath"
    $env:QT_QPA_PLATFORM = 'offscreen'
    $env:QT_QPA_FONTDIR = 'C:\Windows\Fonts'
    $env:QML_DISABLE_DISK_CACHE = '1'
    $env:RC5_SCREENSHOT_DIR = $screenshotDir
    $env:TMP = $tmpDir
    $env:TEMP = $tmpDir

    $logFile = Join-Path $logDir 'rc3_file_transfer_rc5.log'
    if (Test-Path $logFile) {
        Remove-Item -Force $logFile
    }
    & $testExe -v2 -o "$logFile,txt"
    $testExit = $LASTEXITCODE
    if (Test-Path $logFile) {
        $testOutput = Get-Content -Path $logFile -Encoding UTF8
        $testOutput | ForEach-Object { Write-Host $_ }
    } else {
        throw "QtTest did not produce output log: $logFile (exit code $testExit)"
    }
}
finally {
    $env:PATH = $prevPath
    $env:QT_QPA_PLATFORM = $prevQpa
    $env:QT_QPA_FONTDIR = $prevFont
    $env:QML_DISABLE_DISK_CACHE = $prevQml
    $env:RC5_SCREENSHOT_DIR = $prevShot
    $env:TMP = $prevTmp
    $env:TEMP = $prevTemp
}

$totalsLine = ($testOutput | ForEach-Object { "$_" } | Where-Object { $_ -match '^Totals:\s+\d+\s+passed,' } | Select-Object -Last 1)
if (-not $totalsLine) {
    throw "Could not parse QtTest Totals line from log"
}
Write-Host "[RC5-C] $totalsLine"
if ($totalsLine -match 'Totals:\s+(\d+)\s+passed,\s+(\d+)\s+failed,\s+(\d+)\s+skipped') {
    $passed = [int]$Matches[1]
    $failed = [int]$Matches[2]
    $skipped = [int]$Matches[3]
    if ($failed -gt 0 -or $skipped -gt 0 -or $passed -lt 23) {
        throw "Unexpected QtTest totals: passed=$passed failed=$failed skipped=$skipped (expected passed>=23, failed=0, skipped=0)"
    }
} else {
    throw "Unrecognized QtTest totals format: $totalsLine"
}

if ($testExit -ne 0) {
    exit $testExit
}

Write-Host "[RC5-C] PASS (exit code 0)"
exit 0
