#Requires -Version 5.1
<#
.SYNOPSIS
    Builds a portable (green) Glance folder with all Qt runtime files.

.DESCRIPTION
    PowerShell may block scripts when the execution policy is "Restricted".
    Use the sibling wrapper instead of editing the machine policy:

        packaging\deploy.cmd

    or run this file with a per-process bypass:

        powershell -NoProfile -ExecutionPolicy Bypass -File .\packaging\deploy.ps1

.EXAMPLE
    ./deploy.ps1
    ./deploy.ps1 -BuildDir ..\build-release -OutDir ..\dist\Glance -QtBin "D:\Qt\6.8.3\msvc2022_64\bin"
#>
param(
    [string]$BuildDir,
    [string]$OutDir = (Join-Path $PSScriptRoot '..\dist\Glance'),
    [string]$QtBin = $env:QT_BIN
)

$ErrorActionPreference = 'Stop'

function Resolve-BuildDirectory {
    param([string]$Requested)

    if ($Requested) {
        $resolved = (Resolve-Path -LiteralPath $Requested).Path
        if (-not (Test-Path -LiteralPath (Join-Path $resolved 'Glance.exe'))) {
            throw "Glance.exe not found in '$resolved'. Build the project first."
        }
        return $resolved
    }

    # Prefer an explicit release build, then any build that produced an exe.
    $candidates = @(
        (Join-Path $PSScriptRoot '..\build-release'),
        (Join-Path $PSScriptRoot '..\build')
    )
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath (Join-Path $candidate 'Glance.exe')) {
            return (Resolve-Path -LiteralPath $candidate).Path
        }
    }
    throw "No Glance.exe found. Build the project first (cmake --build build-release)."
}

function Resolve-QtBin {
    param([string]$BuildPath)

    if ($QtBin) {
        return $QtBin
    }

    # Derive the Qt bin directory from the build's CMake cache so the script
    # works without extra parameters.
    $cache = Join-Path $BuildPath 'CMakeCache.txt'
    if (Test-Path -LiteralPath $cache) {
        $entry = Select-String -LiteralPath $cache -Pattern '^Qt6_DIR:[^=]*=(.+)$' |
            Select-Object -First 1
        if ($entry) {
            $qt6Dir = $entry.Matches[0].Groups[1].Value.Trim()
            $prefix = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $qt6Dir))
            $candidate = Join-Path $prefix 'bin'
            if (Test-Path -LiteralPath (Join-Path $candidate 'windeployqt.exe')) {
                return $candidate
            }
        }
    }

    $windeployqt = Get-Command windeployqt -ErrorAction SilentlyContinue
    if ($windeployqt) {
        return (Split-Path -Parent $windeployqt.Source)
    }

    throw "windeployqt not found. Pass -QtBin or set QT_BIN to the Qt bin directory."
}

$build = Resolve-BuildDirectory $BuildDir
$exe = Join-Path $build 'Glance.exe'
$QtBin = Resolve-QtBin $build

$windeployqtExe = Join-Path $QtBin 'windeployqt.exe'
if (-not (Test-Path -LiteralPath $windeployqtExe)) {
    throw "windeployqt.exe not found in '$QtBin'."
}

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$out = (Resolve-Path -LiteralPath $OutDir).Path

Copy-Item -LiteralPath $exe -Destination $out -Force

$qmlDir = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\qml')).Path
& $windeployqtExe `
    --qmldir $qmlDir `
    --no-translations `
    --no-system-d3d-compiler `
    --no-system-dxc-compiler `
    --compiler-runtime `
    (Join-Path $out 'Glance.exe')

if ($LASTEXITCODE -ne 0) {
    throw "windeployqt failed with exit code $LASTEXITCODE."
}

# Portable mode: settings, favorites database and thumbnail cache stay next to
# the executable instead of %APPDATA%.
New-Item -ItemType File -Force -Path (Join-Path $out 'portable.txt') | Out-Null

if (Test-Path -LiteralPath (Join-Path $PSScriptRoot '..\LICENSE')) {
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot '..\LICENSE') -Destination $out -Force
}
if (Test-Path -LiteralPath (Join-Path $PSScriptRoot '..\README.md')) {
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot '..\README.md') -Destination $out -Force
}

$size = (Get-ChildItem -LiteralPath $out -Recurse -File | Measure-Object -Property Length -Sum).Sum
Write-Host ("Portable build ready: {0} ({1:N1} MB)" -f $out, ($size / 1MB))

exit 0
