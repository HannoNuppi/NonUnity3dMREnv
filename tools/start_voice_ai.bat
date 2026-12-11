@echo off
setlocal
cd /d "%~dp0"
set "OLLAMA_MODEL=qwen3.5:9b"
set "OLLAMA_CHAT_URL=http://127.0.0.1:11434/api/chat"
set "WHISPER_MODEL=small"
set "WHISPER_LANGUAGE=de"
set "VOXCPM_TTS_URL=http://127.0.0.1:8766"
set "VOXCPM_VOICE_DESCRIPTION=A warm, clear, natural-sounding German-speaking adult voice, medium pitch, friendly and calm delivery, conversational pacing, crisp pronunciation."

where ollama >nul 2>nul
if errorlevel 1 (
  echo [FEHLER] Ollama fehlt. Installiere Ollama fuer Windows.
  echo https://ollama.com/download/windows
  pause
  exit /b 1
)
where py >nul 2>nul
if errorlevel 1 (
  echo [FEHLER] Python 3.12 fehlt. Bitte Python 3.12 installieren.
  pause
  exit /b 1
)
if not exist ".venv\Scripts\python.exe" (
  py -3.12 -m venv .venv
  if errorlevel 1 goto :failed
)
".venv\Scripts\python.exe" -m pip install --upgrade pip
".venv\Scripts\python.exe" -m pip install -r requirements-voice.txt
if errorlevel 1 goto :failed
ollama list | findstr /i "qwen3.5:9b" >nul
if errorlevel 1 (
  echo Lade qwen3.5:9b einmalig herunter ...
  ollama pull %OLLAMA_MODEL%
  if errorlevel 1 goto :failed
)

if exist ".venv-voxcpm2\Scripts\python.exe" (
  powershell -NoProfile -Command "try { $null = Invoke-RestMethod -Uri 'http://127.0.0.1:8766/health' -TimeoutSec 2; exit 0 } catch { exit 1 }" >nul 2>nul
  if errorlevel 1 (
    echo Starte optionalen VoxCPM2-TTS-Worker ...
    start "VoxCPM2 TTS Worker" /min cmd /c ""%CD%\.venv-voxcpm2\Scripts\python.exe" "%CD%\voxcpm_tts_worker.py""
    timeout /t 2 /nobreak >nul
  )
) else (
  echo [INFO] VoxCPM2 ist noch nicht installiert. Windows-SAPI wird genutzt.
  echo       Fuer die natuerlichere Stimme zuerst install_voxcpm2.bat ausfuehren.
)

echo.
echo Starte Voice-Bruecke auf Port 8765 ...
echo Quest-Adresse: http://PC-LAN-IP:8765
echo Ollama bleibt ausschliesslich auf localhost erreichbar.
".venv\Scripts\python.exe" voice_ai_server.py
goto :eof

:failed
echo Setup fehlgeschlagen. Pruefe die Ausgabe.
pause
exit /b 1
