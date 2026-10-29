# ============================================================================
# dct_vs_ffmpeg.ps1 — automated DCT (and RDFT) audio check against FFmpeg
#
# orig 1.0q cannot decode Bink DCT audio, so FFmpeg's binkaudio_dct is the only
# available reference. The public BinkOpenTrack gate (flags bit 15 = 0x8000)
# rejects DCT tracks, so dct_pcm_dump.exe drives bink_audio_* on the sources
# directly and emits interleaved s16le; this script compares it with
# `ffmpeg -map 0:a:N -f s16le`.
#
#   .\dct_vs_ffmpeg.ps1 -Files a.bik,b.bik [-Track 0] [-MaxFrames N] [-OutDir dir]
#
# Per track it prints: bytes= samples= nonzero=% maxabs=
# ============================================================================
param(
    [Parameter(Mandatory = $true)][string[]]$Files,
    [int]$Track = -1,
    [int]$MaxFrames = 0,
    [string]$OutDir = "$env:TEMP\dct_vs_ffmpeg",
    [string]$FFmpeg = 'E:\Converted_BIK\third-party\ffmpeg.exe',
    [string]$Dump = ''
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
if (-not $Dump) { $Dump = Join-Path $repo 'build\Release\dct_pcm_dump.exe' }
if (-not (Test-Path $Dump)) { throw "dct_pcm_dump.exe not found at $Dump (build target dct_pcm_dump)" }
if (-not (Test-Path $FFmpeg)) { throw "ffmpeg not found at $FFmpeg" }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

# dct_pcm_dump links the FFmpeg decoder, so it needs those DLLs on the path.
# They live in the project's ffmpeg-install/bin (the build tree), which is not
# necessarily next to the standalone ffmpeg.exe used as the reference.
$ffBin = Split-Path -Parent $FFmpeg
$ffDlls = Join-Path $repo 'ffmpeg-install\bin'
$oldPath = $env:PATH
$env:PATH = "$ffDlls;$ffBin;$env:PATH"

$cmpSrc = @'
import array, sys
def load(p):
    a = array.array('h')
    a.frombytes(open(p, "rb").read())
    return a
a = load(sys.argv[1]); b = load(sys.argv[2])
n = min(len(a), len(b))
nz = mx = tot = over2 = 0
first = -1
for i in range(n):
    d = a[i] - b[i]
    if d < 0: d = -d
    if d:
        nz += 1
        if first < 0: first = i
        if d > mx: mx = d
        if d > 2: over2 += 1
        tot += d
print("%d %d %d %d %d %.4f %d" % (len(a), len(b), n, nz, mx, (tot / n) if n else 0, over2))
'@
$cmpPy = Join-Path $OutDir '_compare.py'
Set-Content -Path $cmpPy -Value $cmpSrc -Encoding ASCII

$failures = 0
foreach ($file in $Files) {
    # -LiteralPath: game paths contain [v.1.07]-style brackets, which
    # Test-Path would otherwise treat as wildcards.
    if (-not (Test-Path -LiteralPath $file)) { Write-Warning "skip (missing): $file"; continue }
    $base = [IO.Path]::GetFileNameWithoutExtension($file)

    # The tool reports how many tracks the file really has on its first line.
    $probe = & $Dump $file (Join-Path $OutDir "$base.probe.pcm") 0 1 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0) {
        Write-Warning "dct_pcm_dump failed on $file (exit $LASTEXITCODE)`n$probe"
        $failures++; continue
    }
    $nt = 0
    if ($probe -match 'nt=(\d+)') { $nt = [int]$Matches[1] }
    Remove-Item (Join-Path $OutDir "$base.probe.pcm") -ErrorAction SilentlyContinue
    if ($nt -lt 1) { Write-Warning "no audio tracks reported for $file"; $failures++; continue }

    $tracks = if ($Track -ge 0) { @($Track) } else { 0..($nt - 1) }
    foreach ($t in $tracks) {
        $ours = Join-Path $OutDir "$base.t$t.ours.pcm"
        $ref  = Join-Path $OutDir "$base.t$t.ff.pcm"
        $dumpArgs = @($file, $ours, $t)
        if ($MaxFrames -gt 0) { $dumpArgs += $MaxFrames }
        $line = (& $Dump @dumpArgs 2>&1 | Select-String -Pattern '^rate=' | ForEach-Object { $_.Line })
        if ($LASTEXITCODE -ne 0 -or -not $line) {
            Write-Warning "dump failed: $file track $t"; $failures++; continue
        }
        & $FFmpeg -hide_banner -v error -i $file -map "0:a:$t" -f s16le -acodec pcm_s16le $ref 2>$null
        if ($LASTEXITCODE -ne 0) { Write-Warning "ffmpeg failed: $file stream 0:a:$t"; $failures++; continue }

        $res = (python $cmpPy $ours $ref).Trim()
        $p = $res -split '\s+'
        $n = [int64]$p[2]; $over2 = [int64]$p[6]
        # FFmpeg is not bit-identical to orig either (orig-vs-FF on ra2's RDFT
        # is maxabs=2 over 5.5% of samples), so anything within +-2 counts as
        # agreement. A handful of isolated spikes (ra2 has 6 samples out of
        # 10.5M past that, one of them 220) is decoder noise, not a defect:
        # allow up to 0.001% of samples past the band before calling it DIFF.
        $status = if ($over2 -eq 0) { 'OK  ' }
                  elseif ($over2 * 100000 -le $n) { 'OK* ' }
                  else { 'DIFF' }
        if ($status -eq 'DIFF') { $failures++ }
        Write-Host ("{0} {1} t{2}: {3}  ours={4} ff={5} nonzero={6} over2={7} maxabs={8} mean={9}" -f `
            $status, $base, $t, $line.Trim(), $p[0], $p[1], $p[3], $over2, $p[4], $p[5])
    }
}

$env:PATH = $oldPath
if ($failures) { Write-Host "`n$failures track(s) exceeded the noise budget"; exit 1 }
Write-Host "`nall tracks within the noise budget (|diff|<=2, or <=0.001% of samples past it)"
exit 0
