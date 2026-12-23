@echo off
echo Downloads yt-dlp, Deno and FFmpeg for Windows x64 into your user profile.
powershell.exe -NoProfile -Command "$ErrorActionPreference='Stop'; $p=Join-Path $env:APPDATA 'WaveConvert\tools'; New-Item -ItemType Directory -Force $p | Out-Null; Set-Location $p; $ProgressPreference='SilentlyContinue'; Invoke-WebRequest -UseBasicParsing https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe -OutFile yt-dlp.exe; Invoke-WebRequest -UseBasicParsing https://github.com/denoland/deno/releases/latest/download/deno-x86_64-pc-windows-msvc.zip -OutFile deno.zip; Expand-Archive deno.zip -DestinationPath . -Force; Invoke-WebRequest -UseBasicParsing https://www.gyan.dev/ffmpeg/builds/ffmpeg-release-essentials.zip -OutFile ff.zip; Expand-Archive ff.zip -DestinationPath ff -Force; Copy-Item ff\*\bin\ffmpeg.exe . -Force; Get-Item yt-dlp.exe,ffmpeg.exe,deno.exe"
if errorlevel 1 echo Download failed. See README for manual installation.
pause
