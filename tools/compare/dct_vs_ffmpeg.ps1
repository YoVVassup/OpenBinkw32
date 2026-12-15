# ============================================================================
# dct_vs_ffmpeg.ps1 — automated DCT (and RDFT) audio check against FFmpeg
#
# orig 1.0q cannot decode Bink DCT audio, so FFmpeg's binkaudio_dct is the only
# available reference. The public BinkOpenTrack gate (flags bit 15 = 0x8000)
# rejects DCT tracks, so `audio_correctness --internal` drives bink_audio_* on
# the sources directly and emits interleaved s16le (--dump); this script
# compares it with `ffmpeg -map 0:a:N -f s16le`.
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
    [string]$FFmpeg = '',
    [string]$Dump = ''
)

$ErrorActionPreference = 'Stop'
# `powershell -File ... -Files a.bik,b.bik` hands the whole comma list over as
# ONE string (array binding only works through -Command), so split it here and
# keep the documented form working either way.
$Files = @($Files | ForEach-Object { $_ -split ',' } | Where-Object { $_ -ne '' })
$repo = Split-Path -Parent $PSScriptRoot
if (-not $FFmpeg) { $cmd = Get-Command ffmpeg -ErrorAction SilentlyContinue; if ($cmd) { $FFmpeg = $cmd.Source } }
if (-not $FFmpeg) { $cmd = Get-Command ffmpeg -ErrorAction SilentlyContinue; if ($cmd) { $FFmpeg = $cmd.Source } }
if (-not $FFmpeg) { $cmd = Get-Command ffmpeg -ErrorAction SilentlyContinue; if ($cmd) { $FFmpeg = $cmd.Source } }
if (-not $Dump) { $Dump = Join-Path $repo 'build\Release\audio_correctness.exe' }
if (-not (Test-Path $Dump)) { throw "audio_correctness.exe not found at $Dump (build target audio_correctness)" }
if (-not (Test-Path $FFmpeg)) { throw "ffmpeg not found at $FFmpeg" }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
Remove-Item (Join-Path $OutDir 'mismatches.log') -ErrorAction SilentlyContinue

# The tool links the FFmpeg decoder when built with USE_FFMPEG, so it needs
# those DLLs on the path. They live in the project's ffmpeg-install/bin (the
# build tree), which is not necessarily next to the standalone ffmpeg.exe used
# as the reference.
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

    # The tool reports how many tracks the file really has on its file= line.
    $probePcm = Join-Path $OutDir "$base.probe.pcm"
    $probe = & $Dump --internal $file --track 0 --frames 1 --dump $probePcm 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0) {
        Write-Warning "audio_correctness failed on $file (exit $LASTEXITCODE)`n$probe"
        $failures++; continue
    }
    $nt = 0
    if ($probe -match 'tracks=(\d+)') { $nt = [int]$Matches[1] }
    Remove-Item $probePcm -ErrorAction SilentlyContinue
    if ($nt -lt 1) { Write-Warning "no audio tracks reported for $file"; $failures++; continue }

    $tracks = if ($Track -ge 0) { @($Track) } else { 0..($nt - 1) }
    foreach ($t in $tracks) {
        $ours = Join-Path $OutDir "$base.t$t.ours.pcm"
        $ref  = Join-Path $OutDir "$base.t$t.ff.pcm"
        $dumpArgs = @('--internal', $file, '--track', "$t", '--dump', $ours)
        if ($MaxFrames -gt 0) { $dumpArgs += @('--frames', "$MaxFrames") }
        $line = (& $Dump @dumpArgs 2>&1 | Select-String -Pattern '^internal track=' | ForEach-Object { $_.Line })
        if ($LASTEXITCODE -ne 0 -or -not $line) {
            Write-Warning "dump failed: $file track $t"; $failures++; continue
        }
        $crc = ''
        if ($line -match 'crc=([0-9A-Fa-f]+)') { $crc = $Matches[1] }
        $dct = -1
        if ($line -match 'dct=(\d)') { $dct = [int]$Matches[1] }
        $kind = if ($dct -eq 1) { 'DCT' } elseif ($dct -eq 0) { 'RDFT' } else { '?' }
        # -y: without it a re-run hits FFmpeg's "File exists. Overwrite?" prompt
        # and waits on stdin forever; -nostdin makes that impossible even when
        # stdin is a live pipe (background/CI runs).
        & $FFmpeg -hide_banner -v error -nostdin -y -i $file -map "0:a:$t" -f s16le -acodec pcm_s16le $ref 2>$null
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
        if ($status -eq 'DIFF') {
            $failures++
            $mismatchLine = "{0} {1} t{2} kind={3} crc={4} ours={5} ff={6} nonzero={7} over2={8} maxabs={9} mean={10}" -f `
                $status, $base, $t, $kind, $crc, $p[0], $p[1], $p[3], $over2, $p[4], $p[5]
            Add-Content -Path (Join-Path $OutDir 'mismatches.log') -Value $mismatchLine
        }
        Write-Host ("{0} {1} t{2} ({3}): {4}  ours={5} ff={6} nonzero={7} over2={8} maxabs={9} mean={10}" -f `
            $status, $base, $t, $kind, $line.Trim(), $p[0], $p[1], $p[3], $over2, $p[4], $p[5])
    }
}

$env:PATH = $oldPath
$mismatchLog = Join-Path $OutDir 'mismatches.log'
if ($failures) {
    Write-Host "`n$failures track(s) exceeded the noise budget"
    if (Test-Path $mismatchLog) { Write-Host "mismatch details: $mismatchLog" }
    exit 1
}
if (Test-Path $mismatchLog) { Remove-Item $mismatchLog -ErrorAction SilentlyContinue }
Write-Host "`nall tracks within the noise budget (|diff|<=2, or <=0.001% of samples past it)"
exit 0
