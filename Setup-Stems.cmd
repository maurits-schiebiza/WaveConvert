@echo off
setlocal
cd /d "%~dp0"
set "dir=%APPDATA%\WaveConvert\stems"
set "python=%dir%\env\Scripts\python.exe"
if exist "%python%" goto packages
py -3.12 -m venv "%dir%\env"
if not errorlevel 1 goto packages
py -3.11 -m venv "%dir%\env"
if not errorlevel 1 goto packages
echo Install Python 3.12 x64 using winget install -e --id Python.Python.3.12 then reopen this script.
pause
exit /b 1
:packages
"%python%" -m pip --version >nul 2>&1
if errorlevel 1 "%python%" -m ensurepip --upgrade
"%python%" -m pip --version || goto fail
if /I "%~1"=="C" (
    set "wheel=cpu"
    goto selected
)
if /I "%~1"=="N" (
    set "wheel=cu124"
    goto selected
)
choice /C CN /M "Choose C for CPU or N for NVIDIA CUDA 12.4"
if errorlevel 255 goto fail
if errorlevel 2 (set "wheel=cu124") else (set "wheel=cpu")
:selected
echo WC_PROGRESS 15 Preparing Python environment
"%python%" -m pip install -U pip || goto fail
echo WC_PROGRESS 30 Installing PyTorch for %wheel%
"%python%" -m pip install "torch==2.6.0+%wheel%" "torchaudio==2.6.0+%wheel%" --index-url https://download.pytorch.org/whl/%wheel% || goto fail
echo WC_PROGRESS 50 Installing separation dependencies
"%python%" -m pip install "numpy<2" soundfile demucs==4.0.1 || goto fail
"%python%" -c "import torch,torchaudio; print('PyTorch',torch.__version__); print(torch.cuda.get_device_name(0) if torch.cuda.is_available() else 'CPU'); assert '%wheel%'=='cpu' or torch.cuda.is_available(), 'CUDA unavailable'" || goto fail
> "%dir%\device.txt" echo %wheel%
copy /Y "separate.py" "%dir%\separate.py" || goto fail
echo WC_PROGRESS 75 Downloading separation model weights
"%python%" "%dir%\separate.py" "%dir%" setup || goto fail
echo Stems ready. Open WaveConvert and load audio.
pause
exit /b 0
:fail
if exist "%dir%\worker.log" type "%dir%\worker.log"
echo Setup failed. Check the error above.
pause
exit /b 1
