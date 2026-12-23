@echo off
setlocal
set "dir=%APPDATA%\WaveConvert\stems"
if not exist "%dir%\separate.py" goto setup
copy /Y "%~dp0separate.py" "%dir%\separate.py" || goto fail
echo Separation worker updated. Reopen WaveConvert.
pause
exit /b 0
:setup
echo Run Setup-Stems.cmd first.
pause
exit /b 1
:fail
echo Copy failed. Close the DAW and try again.
pause
exit /b 1
