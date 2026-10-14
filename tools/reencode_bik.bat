@echo off
REM reencode_bik.bat — Перекодирование .bik видео в高质量 MP4
REM Устраняет banding за счёт повышения битрейта и deband фильтра

set FFMPEG=D:\Git\openbinkw32\ffmpeg-install\bin\ffmpeg.exe

if "%~1"=="" (
    echo Использование: reencode_bik.bat input.bik [output.mp4]
    echo.
    echo Примеры:
    echo   reencode_bik.bat A00_F00E.BIK
    echo   reencode_bik.bat A00_F00E.BIK high_quality.mp4
    echo.
    echo Параметры по умолчанию:
    echo   CRF 18 (высокое качество)
    echo   H.264 slow preset
    echo   double deband filter
    exit /b 1
)

set INPUT=%~1
if "%~2"=="" (
    set OUTPUT=%~dpn1_v2.mp4
) else (
    set OUTPUT=%~2
)

echo Перекодирование: %INPUT% → %OUTPUT%
echo CRF 18, H.264 slow, double deband

"%FFMPEG%" -y -i "%INPUT%" ^
    -c:v libx264 -crf 18 -preset slow -tune film ^
    -vf "deband=range=16:blur=false:crg=0:band_type=1,deband=range=8:blur=false:crg=0:band_type=1" ^
    -pix_fmt yuv420p ^
    -an ^
    "%OUTPUT%"

if %ERRORLEVEL% EQU 0 (
    echo Готово: %OUTPUT%
    echo Замени оригинальный .bik файл в .mix архиве на новый
) else (
    echo Ошибка перекодирования
)
