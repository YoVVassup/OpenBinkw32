# =============================================================================
# CI: configure + build + test + optional byte-exact comparison vs orig 1.0q.
#
# A plain run now performs BOTH phases:
#   1. normal Release build + full ctest
#   2. AddressSanitizer build + every sanitizer-relevant test binary
#
# Usage:
#   .\tools\ci.ps1                       # normal + ASan phases
#   .\tools\ci.ps1 -SkipAsan             # normal only (fast local run)
#   .\tools\ci.ps1 -Asan                 # ASan only (debugging the gate)
#   .\tools\ci.ps1 -Cmp8                 # also run cmp8 (needs BINK_ORIG_DLL)
#   .\tools\ci.ps1 -Cmp8 -OrigDll E:\path\binkw32_1.0q.dll
#
# Env:
#   BINK_ORIG_DLL   path to the proprietary orig binkw32 1.0q DLL for cmp8.
#                   Default: E:\ or I:\Git\Proxy_Bink32w\Real\binkw32_1.0q.dll,
#                   whichever exists (the checkout has moved between drives).
#
# Exit code 0 = all green; non-zero = any step failed.
# =============================================================================
param(
    [switch]$Cmp8,
    [switch]$Asan,
    [switch]$SkipAsan,
    [string]$OrigDll = $env:BINK_ORIG_DLL,
    [string]$Config = "Release",
    [string]$Generator = "Visual Studio 18 2026"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root "build"
$buildAsan = Join-Path $root "build-asan"

# The ASan phase builds and runs exactly these binaries, so the build target
# list and the ctest filter cannot drift apart. test_bink_player (long CLI
# run) and test_dll_api (loader probe) stay out: no sanitizer signal beyond
# these. README's ASan section uses the same filter as a literal command.
$asanTests = @(
    "openbinkw32_tests",
    "openbinkw32_apitests",
    "openbinkw32_realtests",
    "openbinkw32_nolat",
    "openbinkw32_csrace"
)
$asanTestFilter = "^(" + ($asanTests -join "|") + ")$"

function Fail($msg) { Write-Host "CI FAIL: $msg" -ForegroundColor Red; exit 1 }

if ($Asan -and $SkipAsan) { Fail "-Asan and -SkipAsan are mutually exclusive" }

# --- Locate CMake (VS-bundled) ---
$cmake = "cmake"
$vsCmake = "C:\Program Files\Microsoft Visual Studio\18\Enterprise\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if (Test-Path $vsCmake) { $cmake = $vsCmake }
$ctest = Join-Path (Split-Path -Parent $cmake) "ctest.exe"
if (-not (Test-Path $ctest)) { $ctest = "ctest" }

function Invoke-Phase {
    param(
        [string]$Label,
        [string]$Dir,
        [bool]$IsAsan,
        [string[]]$Targets = @()
    )

    Write-Host "== Configure ($Label) ==" -ForegroundColor Cyan
    $configureArgs = @("-B", $Dir, "-G", $Generator, "-A", "Win32")
    if ($IsAsan) { $configureArgs += "-DENABLE_ASAN=ON" }
    & $cmake @configureArgs
    if ($LASTEXITCODE -ne 0) { Fail "cmake configure ($Label)" }

    Write-Host "== Build ($Label, $Config) ==" -ForegroundColor Cyan
    $buildArgs = @("--build", $Dir, "--config", $Config)
    if ($Targets.Count -gt 0) {
        $buildArgs += "--target"
        $buildArgs += $Targets
    }
    & $cmake @buildArgs
    if ($LASTEXITCODE -ne 0) { Fail "cmake build ($Label)" }

    Write-Host "== ctest ($Label) ==" -ForegroundColor Cyan
    Push-Location $Dir
    try {
        if ($IsAsan) {
            # ASan aborts on huge allocations by default; the two HugeHeight
            # unit tests skip themselves under BINK_ASAN, and this option turns
            # any other oversized request into a NULL instead of an abort.
            $hadAsanOptions = Test-Path Env:\ASAN_OPTIONS
            $oldAsanOptions = $env:ASAN_OPTIONS
            $env:ASAN_OPTIONS = "allocator_may_return_null=1:quarantine_size_mb=64"
            & $ctest -C $Config --output-on-failure -R $asanTestFilter
            $code = $LASTEXITCODE
            if ($hadAsanOptions) { $env:ASAN_OPTIONS = $oldAsanOptions }
            else { Remove-Item Env:\ASAN_OPTIONS -ErrorAction SilentlyContinue }
        } else {
            & $ctest -C $Config --output-on-failure
            $code = $LASTEXITCODE
        }
    } finally {
        Pop-Location
    }
    if ($code -ne 0) { Fail "ctest ($Label, $code failed)" }
}

$ranNormal = $false
if (-not $Asan) {
    Invoke-Phase -Label "normal" -Dir $build -IsAsan $false
    $ranNormal = $true
}
if (-not $SkipAsan) {
    Invoke-Phase -Label "ASan" -Dir $buildAsan -IsAsan $true -Targets $asanTests
}

# --- Optional byte-exact comparison vs orig ---
if ($Cmp8) {
    if (-not $ranNormal) {
        Write-Host "cmp8 skipped: -Asan mode has no normal build" -ForegroundColor Yellow
    } else {
        Write-Host "== cmp8 (byte-exact vs orig) ==" -ForegroundColor Cyan
        if (-not $OrigDll) {
            # The orig DLL sits in the sibling Proxy_Bink32w checkout, which has
            # lived on E: and now on I:; take the first one that exists.
            foreach ($candidate in @(
                "E:\Git\Proxy_Bink32w\Real\binkw32_1.0q.dll",
                "I:\Git\Proxy_Bink32w\Real\binkw32_1.0q.dll"
            )) {
                if (Test-Path $candidate) { $OrigDll = $candidate; break }
            }
            if (-not $OrigDll) {
                Fail "orig DLL not found on E:\ or I:\Git\Proxy_Bink32w\Real (set BINK_ORIG_DLL or pass -OrigDll)"
            }
            Write-Host "orig DLL: $OrigDll"
        }
        if (-not (Test-Path $OrigDll)) { Fail "orig DLL not found: $OrigDll (set BINK_ORIG_DLL or pass -OrigDll)" }
        $ourDll = Join-Path $build "bin\$Config\binkw32.dll"
        if (-not (Test-Path $ourDll)) { Fail "our DLL not built: $ourDll" }
        $bik = Join-Path $root "third-party\ra2mdre00.bik"
        if (-not (Test-Path $bik)) { Fail "test .bik missing: $bik" }
        $cmp8exe = Join-Path $build "$Config\cmp8.exe"
        if (-not (Test-Path $cmp8exe)) { Fail "cmp8 not built: $cmp8exe" }
        & $cmp8exe $ourDll $bik $OrigDll
        if ($LASTEXITCODE -ne 0) { Fail "cmp8 reported $LASTEXITCODE failing combo(s)" }
    }
}

Write-Host "== CI OK ==" -ForegroundColor Green
exit 0
