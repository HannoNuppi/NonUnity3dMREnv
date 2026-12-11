@echo off
setlocal
cd /d "%~dp0"
set "OLLAMA_MODEL=qwen3.5:9b"
set "OLLAMA_CHAT_URL=http://127.0.0.1:11434/api/chat"
set "WHISPER_MODEL=small"
set "WHISPER_LANGUAGE=de"

where ollama >nul 2>nul
if errorlevel 1 (
  echo [FEHLER] Ollama fehlt. Installiere Ollama fuer Windows.
  echo https://ollama.com/download/windows
  pause
  exit /b 1
)
where py >nul 2>nul
if errorlevel 1 (
  echo [FEHLER] Python Launcher fehlt. Bitte Python 3.11+ installieren.
  pause
  exit /b 1
)
if not exist ".venv\Scripts\python.exe" (
  py -3 -m venv .venv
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
echo Starte Voice-Bruecke auf Port 8765 ...
echo Quest-Adresse: http://PC-LAN-IP:8765
echo Ollama bleibt auf localhost.
".venv\Scripts\python.exe" voice_ai_server.py
goto :eof
:failed
echo Setup fehlgeschlagen. Pruefe die Ausgabe.
pause
exit /b 1
