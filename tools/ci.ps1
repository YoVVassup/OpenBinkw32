# =============================================================================
# CI: configure + build + test + optional byte-exact comparison vs orig 1.0q.
#
# Usage:
#   .\tools\ci.ps1                       # build + ctest (cmp8 skipped if no orig)
#   .\tools\ci.ps1 -Cmp8                 # also run cmp8 (needs BINK_ORIG_DLL)
#   .\tools\ci.ps1 -Cmp8 -OrigDll E:\path\binkw32_1.0q.dll
#
# Env:
#   BINK_ORIG_DLL   path to the proprietary orig binkw32 1.0q DLL for cmp8.
#
# Exit code 0 = all green; non-zero = any step failed.
# =============================================================================
param(
    [switch]$Cmp8,
    [string]$OrigDll = $env:BINK_ORIG_DLL,
    [string]$Config = "Release",
    [string]$Generator = "Visual Studio 18 2026"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root "build"

function Fail($msg) { Write-Host "CI FAIL: $msg" -ForegroundColor Red; exit 1 }

# --- Locate CMake (VS-bundled) ---
$cmake = "cmake"
$vsCmake = "C:\Program Files\Microsoft Visual Studio\18\Enterprise\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if (Test-Path $vsCmake) { $cmake = $vsCmake }

Write-Host "== Configure ==" -ForegroundColor Cyan
& $cmake -B $build -G $Generator -A Win32
if ($LASTEXITCODE -ne 0) { Fail "cmake configure" }

Write-Host "== Build ($Config) ==" -ForegroundColor Cyan
& $cmake --build $build --config $Config
if ($LASTEXITCODE -ne 0) { Fail "cmake build" }

Write-Host "== ctest ==" -ForegroundColor Cyan
Push-Location $build
& $cmake --build . --config $Config --target ALL_BUILD | Out-Null
$ctest = Join-Path (Split-Path -Parent $cmake) "ctest.exe"
if (-not (Test-Path $ctest)) { $ctest = "ctest" }
& $ctest -C $Config --output-on-failure
$ctestCode = $LASTEXITCODE
Pop-Location
if ($ctestCode -ne 0) { Fail "ctest ($ctestCode failed)" }

# --- Optional byte-exact comparison vs orig ---
if ($Cmp8) {
    Write-Host "== cmp8 (byte-exact vs orig) ==" -ForegroundColor Cyan
    if (-not $OrigDll) { $OrigDll = "E:\Git\Proxy_Bink32w\Real\binkw32_1.0q.dll" }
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

Write-Host "== CI OK ==" -ForegroundColor Green
exit 0
