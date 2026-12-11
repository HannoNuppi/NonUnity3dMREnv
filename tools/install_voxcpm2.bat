@echo off
setlocal
cd /d "%~dp0"
set "PIP_DISABLE_PIP_VERSION_CHECK=1"
set "PYTHONNOUSERSITE=1"

echo ============================================
echo   VoxCPM2 - lokale Sprachsynthese einrichten
echo ============================================
echo.
echo Es wird eine eigene Python-Umgebung angelegt.
echo Qwen/Whisper in der normalen Voice-Umgebung
echo werden dadurch nicht veraendert.
echo.

where py >nul 2>nul
if errorlevel 1 (
  echo [FEHLER] Python Launcher fehlt. Bitte Python 3.12 installieren.
  pause
  exit /b 1
)

if not exist ".venv-voxcpm2\Scripts\python.exe" (
  py -3.12 -m venv .venv-voxcpm2
  if errorlevel 1 goto :failed
)

echo [1/4] Aktualisiere pip ...
".venv-voxcpm2\Scripts\python.exe" -m pip install --upgrade pip setuptools wheel
if errorlevel 1 goto :failed

echo.
echo [2/4] Installiere PyTorch mit CUDA 12.8 ...
".venv-voxcpm2\Scripts\python.exe" -m pip install torch torchaudio --index-url https://download.pytorch.org/whl/cu128
if errorlevel 1 goto :failed

echo.
echo [3/4] Installiere VoxCPM2 ...
".venv-voxcpm2\Scripts\python.exe" -m pip install voxcpm
if errorlevel 1 goto :failed

echo.
echo Pruefe CUDA ...
".venv-voxcpm2\Scripts\python.exe" -c "import torch; print('PyTorch:', torch.__version__); print('CUDA build:', torch.version.cuda); print('CUDA verfuegbar:', torch.cuda.is_available()); print('GPU:', torch.cuda.get_device_name(0) if torch.cuda.is_available() else 'keine CUDA-GPU'); raise SystemExit(0 if torch.cuda.is_available() else 2)"
if errorlevel 1 (
  echo.
  echo [FEHLER] PyTorch erkennt keine CUDA-GPU.
  echo Pruefe den NVIDIA-Treiber und starte dieses Setup erneut.
  goto :failed
)

echo.
echo [4/4] Lade die VoxCPM2-Modellgewichte herunter ...
echo Dieser Download ist mehrere GB gross und erfolgt nur einmal.
".venv-voxcpm2\Scripts\python.exe" -c "from huggingface_hub import snapshot_download; print(snapshot_download('openbmb/VoxCPM2'))"
if errorlevel 1 goto :failed

echo.
echo [OK] VoxCPM2 ist installiert und das Modell wurde heruntergeladen.
echo Starte jetzt tools\start_voice_ai.bat. Der VoxCPM2-Worker
echo wird dann automatisch mit der Voice-Bruecke gestartet.
pause
exit /b 0

:failed
echo.
echo [FEHLER] VoxCPM2-Setup fehlgeschlagen. Pruefe die Ausgabe.
pause
exit /b 1
