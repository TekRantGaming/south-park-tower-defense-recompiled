<#
.SYNOPSIS
  One-time setup: downloads the ReXGlue SDK, extracts your South Park: Let's Go
  Tower Defense Play! Xbox Live Arcade package and generates the recompiled C++.

.EXAMPLE
  .\setup.ps1 -Package "D:\Xbox 360\Content\0000000000000000\58410931\000D0000\<package file>"
  then: sptd\build.bat sptd-release and launcher\build.bat Release
#>
param(
    # Path to your own South Park: Let's Go Tower Defense Play! XBLA package (STFS "LIVE" file).
    [Parameter(Mandatory = $true)][string]$Package
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'  # Invoke-WebRequest is many times slower with its progress bar
$root = $PSScriptRoot
# Keep in step with find_package(rexglue ...) in sptd/CMakeLists.txt and SDK_VERSION in tools/linux/build_linux.sh.
$sdkVersion = '0.12.0'
$sdkZipSha256 = '5883139e3309ae0591e180cd3c1a1b54496ead24322994669afda795da02a87d'  # rexglue-sdk-0.12.0-win-amd64.zip
$sdkDir = Join-Path $root 'tools\rexglue'
$sdkPlatform = Join-Path $sdkDir 'win-amd64'
$rexglue = Join-Path $sdkPlatform 'bin\rexglue.exe'
$game = Join-Path $root 'game'
$assets = Join-Path $root 'sptd\assets'

# The version of the SDK in tools\rexglue\win-amd64, from its CMake package version file ('' when none).
function Get-SdkVersion {
    $file = Get-ChildItem $sdkPlatform -Recurse -Filter 'rexglueConfigVersion.cmake' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $file) { return '' }
    if ((Get-Content $file.FullName -Raw) -match 'set\(PACKAGE_VERSION "([^"]+)"\)') { return $Matches[1] }
    return ''
}

# 1. ReXGlue SDK (prebuilt release). A checkout set up for v0.1.0 has SDK v0.10.0 here: it is moved aside, not used.
if (Test-Path $sdkPlatform) {
    $have = Get-SdkVersion
    if ($have -ne $sdkVersion) {
        $label = if ($have) { $have } else { 'unknown' }
        $aside = "$sdkPlatform.v$label-" + (Get-Date -Format 'yyyyMMddHHmmss')
        Write-Host "tools\rexglue\win-amd64 holds ReXGlue SDK $label, not $sdkVersion; moving it to $(Split-Path -Leaf $aside) (delete it when you no longer need it)."
        Move-Item $sdkPlatform $aside
    }
}
if (-not (Test-Path $rexglue)) {
    New-Item -ItemType Directory -Force $sdkDir | Out-Null
    $zipName = "rexglue-sdk-$sdkVersion-win-amd64.zip"
    $zip = Join-Path $sdkDir $zipName
    $url = "https://github.com/rexglue/rexglue-sdk/releases/download/v$sdkVersion/$zipName"
    Write-Host "Downloading ReXGlue SDK $sdkVersion (about 103 MB)..."
    Invoke-WebRequest -Uri $url -OutFile $zip
    $hash = (Get-FileHash $zip -Algorithm SHA256).Hash
    if ($hash -ne $sdkZipSha256) {
        Remove-Item $zip -Force
        throw "$zipName has SHA-256 $hash, expected $sdkZipSha256"
    }
    Write-Host "Extracting the SDK..."
    # Windows' own tar (bsdtar) reads zips and is much faster than Expand-Archive.
    $tar = Join-Path $env:SystemRoot 'System32\tar.exe'
    if (Test-Path $tar) {
        & $tar -xf $zip -C $sdkDir
        if ($LASTEXITCODE -ne 0) { throw "extracting $zipName failed ($LASTEXITCODE)" }
    } else {
        Expand-Archive -Path $zip -DestinationPath $sdkDir -Force
    }
    Remove-Item $zip -Force
    if (-not (Test-Path $rexglue)) { throw "$rexglue not found after extracting $zipName" }
    $have = Get-SdkVersion
    if ($have -ne $sdkVersion) { throw "the extracted SDK reports version '$have', expected $sdkVersion" }
}

# 1b. A Clang for sptd\build.bat: tools\llvm when it is there, otherwise the one that comes with Visual Studio.
#     Visual Studio 2022's Clang 19.1 builds and runs the game; the SDK itself is built with Clang 22.
$clang = Join-Path $root 'tools\llvm\bin\clang.exe'
if (-not (Test-Path $clang)) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $vs = if (Test-Path $vswhere) { & $vswhere -latest -products * -property installationPath } else { $null }
    $clang = if ($vs) { Join-Path $vs 'VC\Tools\Llvm\x64\bin\clang.exe' } else { '' }
}
$clangMajor = 0
if ($clang -and (Test-Path $clang) -and ((& $clang --version | Select-Object -First 1) -match 'clang version (\d+)')) {
    $clangMajor = [int]$Matches[1]
}
if ($clangMajor -lt 19) {
    $found = if ($clangMajor) { "Clang $clangMajor ($clang)" } else { 'no Clang' }
    Write-Warning ("The game needs Clang 19 or newer and found $found. Add 'C++ Clang Compiler for Windows' to " +
        "Visual Studio 2022 Build Tools, or install LLVM (llvm/llvm-project releases) to tools\llvm.")
}

# 2. Extract the package into game/ and link it as sptd/assets (skipped if already there)
if (-not (Test-Path (Join-Path $game 'default.xex'))) {
    Write-Host "Extracting $Package -> $game"
    & (Join-Path $root 'tools\extract_stfs.ps1') -Package $Package -OutDir $game
}
$xex = Join-Path $game 'default.xex'
if (-not (Test-Path $xex)) { throw "default.xex not found after extraction" }
if ((Get-Item $xex).Length -ne 8499200) {
    throw "default.xex is not the supported version (0.0.1.2, 8,499,200 bytes). Title updates are not supported."
}
if (-not (Test-Path $assets)) { cmd /c mklink /J "$assets" "$game" | Out-Null }

# 3. Generate recompiled sources (rexglue logs to stderr; judge by exit code)
$ErrorActionPreference = 'Continue'
Push-Location (Join-Path $root 'sptd')
try {
    Write-Host "Running rexglue codegen..."
    & $rexglue codegen south_park_td_manifest.toml 2>&1 | ForEach-Object { "$_" }
    if ($LASTEXITCODE -ne 0) { throw "codegen failed ($LASTEXITCODE)" }
} finally { Pop-Location; $ErrorActionPreference = 'Stop' }

Write-Host "`nDone. Build the game with: sptd\build.bat sptd-release   and the launcher with: launcher\build.bat Release"
