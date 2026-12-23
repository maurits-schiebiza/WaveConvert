@echo off
setlocal
pushd "%~dp0" || exit /b 1
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%vswhere%" goto need
for /f "usebackq tokens=*" %%i in (`"%vswhere%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%i"
if not defined VSROOT goto need
call "%VSROOT%\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 || goto fail
where cmake.exe >nul || goto need
cmake -S . -B build -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release || goto fail
cmake --build build --target WaveConvert_VST3 WaveConvert_Standalone || goto fail
set "out=build\WaveConvert_artefacts\Release"
if not exist "%out%\VST3\WaveConvert.vst3" goto fail
echo Built successfully. See README for installation.
start "" explorer.exe "%CD%\%out%"
goto end
:need
echo Install Visual Studio Build Tools with Desktop development with C++ including CMake and Windows SDK. See README.
goto end
:fail
echo Build failed. See the first error above.
:end
popd
pause
