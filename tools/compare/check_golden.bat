@echo off
set BIK=%1
set GOLDEN=%2
set EXE=%3
set TMP=%TEMP%\golden_check.pcm
"%EXE%" --internal "%BIK%" --track 0 --dump "%TMP%" >nul 2>&1
if errorlevel 1 (
    echo audio_correctness failed
    exit /b 1
)
fc /b "%TMP%" "%GOLDEN%" >nul 2>&1
if errorlevel 1 (
    echo MISMATCH
    exit /b 1
)
echo MATCH
exit /b 0
