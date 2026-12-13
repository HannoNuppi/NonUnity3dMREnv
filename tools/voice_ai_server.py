import base64
import json
import os
import tempfile
import time
import urllib.error
import urllib.request
from functools import lru_cache
from pathlib import Path
from threading import Lock
from typing import List, Optional

from fastapi import FastAPI, File, Form, HTTPException, UploadFile
from faster_whisper import WhisperModel

OLLAMA_URL = os.getenv("OLLAMA_CHAT_URL", "http://127.0.0.1:11434/api/chat")
OLLAMA_MODEL = os.getenv("OLLAMA_MODEL", "qwen3.5:9b")
WHISPER_MODEL = os.getenv("WHISPER_MODEL", "small")
WHISPER_LANGUAGE = os.getenv("WHISPER_LANGUAGE", "de")
VOXCPM_TTS_URL = os.getenv("VOXCPM_TTS_URL", "http://127.0.0.1:8766").rstrip("/")
MAX_AUDIO_BYTES = 12 * 1024 * 1024
MAX_IMAGE_BYTES = 4 * 1024 * 1024
MAX_TTS_TEXT_CHARS = 1800
MAX_VOXCPM_TTS_TEXT_CHARS = 900
MAX_TTS_WAV_BYTES = 8 * 1024 * 1024

app = FastAPI(title="NonUnity MR Local Voice AI", version="0.3.0")
model_lock = Lock()
tts_lock = Lock()


def _voxcpm_request(path: str, payload: Optional[dict] = None, timeout: int = 8) -> dict:
    data = None
    headers = {"Accept": "application/json"}
    method = "GET"
    if payload is not None:
        data = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        headers["Content-Type"] = "application/json"
        method = "POST"
    request = urllib.request.Request(
        f"{VOXCPM_TTS_URL}{path}", data=data, headers=headers, method=method
    )
    with urllib.request.urlopen(request, timeout=timeout) as response:
        return json.loads(response.read().decode("utf-8"))


def voxcpm_worker_available() -> bool:
    try:
        result = _voxcpm_request("/health", timeout=2)
        return result.get("status") == "ok"
    except Exception:
        return False


def release_voxcpm_for_chat() -> bool:
    """Free VRAM before Ollama loads its model."""
    if not voxcpm_worker_available():
        return False
    try:
        _voxcpm_request("/unload", payload={}, timeout=15)
        return True
    except Exception as exc:
        print(f"[TTS] VoxCPM2 konnte vor Ollama nicht entladen werden: {exc}")
        return False


def wait_for_ollama_unload(timeout_seconds: int = 45) -> bool:
    """Wait until Ollama has released its GPU model before loading VoxCPM2."""
    if "/api/chat" in OLLAMA_URL:
        ps_url = OLLAMA_URL.rsplit("/api/chat", 1)[0].rstrip("/") + "/api/ps"
    else:
        return False

    deadline = time.monotonic() + timeout_seconds
    while time.monotonic() < deadline:
        try:
            request = urllib.request.Request(ps_url, headers={"Accept": "application/json"})
            with urllib.request.urlopen(request, timeout=4) as response:
                state = json.loads(response.read().decode("utf-8"))
            # Wait for every Ollama model to leave memory, not just the selected chat model.
            if not state.get("models", []):
                return True
        except Exception as exc:
            print(f"[TTS] Ollama-VRAM-Status nicht lesbar: {exc}")
            return False
        time.sleep(1)
    print("[TTS] Ollama hat sein Modell nicht rechtzeitig freigegeben; nutze SAPI als Fallback.")
    return False


def _synthesize_voxcpm(text: str) -> Optional[str]:
    with tts_lock:
        result = _voxcpm_request(
            "/synthesize",
            {"text": text[:MAX_VOXCPM_TTS_TEXT_CHARS]},
            timeout=175,
        )
    audio = result.get("audio_base64", "")
    if not isinstance(audio, str) or not audio:
        return None
    decoded = base64.b64decode(audio, validate=True)
    if len(decoded) < 44 or decoded[:4] != b"RIFF" or len(decoded) > MAX_TTS_WAV_BYTES:
        raise ValueError("VoxCPM2 hat eine ungültige oder zu große WAV-Datei geliefert.")
    return audio


def synthesize_speech(text: str, use_voxcpm: bool = False) -> Optional[str]:
    """Prefer local VoxCPM2; fall back to the existing Windows SAPI voice."""
    if not text:
        return None

    if use_voxcpm:
        try:
            audio = _synthesize_voxcpm(text)
            if audio:
                return audio
        except Exception as exc:
            print(f"[TTS] VoxCPM2 nicht verfügbar; verwende SAPI-Fallback: {exc}")

    audio_path = None
    try:
        import pyttsx3

        with tts_lock:
            engine = pyttsx3.init(driverName="sapi5" if os.name == "nt" else None)
            voices = engine.getProperty("voices") or []
            for voice in voices:
                details = " ".join(
                    [str(getattr(voice, "id", "")), str(getattr(voice, "name", "")),
                     str(getattr(voice, "languages", ""))]
                ).lower()
                if "german" in details or "de-de" in details or "de_" in details or "de-" in details:
                    engine.setProperty("voice", voice.id)
                    break
            engine.setProperty("rate", int(os.getenv("TTS_RATE", "178")))
            with tempfile.NamedTemporaryFile(suffix=".wav", delete=False) as handle:
                audio_path = Path(handle.name)
            engine.save_to_file(text[:MAX_TTS_TEXT_CHARS], str(audio_path))
            engine.runAndWait()
            engine.stop()
            audio = audio_path.read_bytes()
            if len(audio) < 44 or audio[:4] != b"RIFF" or len(audio) > MAX_TTS_WAV_BYTES:
                return None
            return base64.b64encode(audio).decode("ascii")
    except Exception as exc:
        # Keep text chat available even when no local speech engine is usable.
        print(f"[TTS] Lokale Sprachausgabe nicht verfügbar: {exc}")
        return None
    finally:
        if audio_path is not None:
            try:
                audio_path.unlink(missing_ok=True)
            except OSError:
                pass


@lru_cache(maxsize=1)
def get_whisper() -> WhisperModel:
    with model_lock:
        return WhisperModel(WHISPER_MODEL, device="cpu", compute_type="int8")


@app.get("/health")
def health():
    return {
        "status": "ok",
        "model": OLLAMA_MODEL,
        "whisper": WHISPER_MODEL,
        "tts": "VoxCPM2 with SAPI fallback" if voxcpm_worker_available() else "Windows SAPI (optional)",
    }


def extract_assistant_action(answer: str):
    """Separate one explicitly marked tool request from the text that is shown and spoken."""
    opening = "[[ASSISTANT_ACTION]]"
    closing = "[[/ASSISTANT_ACTION]]"
    if opening not in answer:
        return answer, None
    if answer.count(opening) != 1 or answer.count(closing) != 1:
        return answer, None

    start = answer.index(opening)
    payload_start = start + len(opening)
    end = answer.find(closing, payload_start)
    if end < 0:
        return answer, None

    display_text = (answer[:start] + answer[end + len(closing):]).strip()
    payload_text = answer[payload_start:end].strip()
    try:
        command = json.loads(payload_text)
    except (TypeError, ValueError, json.JSONDecodeError):
        return display_text, None

    if not isinstance(command, dict):
        return display_text, None
    action = command.get("action")
    allowed = {
        "open", "open_external", "back", "forward", "reload",
        "scroll", "click_link", "type", "close", "open_app",
    }
    value = command.get("value", command.get("url", ""))
    if not isinstance(action, str) or action not in allowed or not isinstance(value, str) or len(value) > 2048:
        return display_text, None
    if action == "type" and len(value) > 500:
        return display_text, None
    if action == "click_link" and len(value) > 160:
        return display_text, None
    return display_text, command


@app.post("/voice-chat")
async def voice_chat(
    audio: UploadFile = File(...),
    history: str = Form("[]"),
    hand_state: str = Form("{}"),
    images: Optional[List[UploadFile]] = File(default=None),
):
    audio_bytes = await audio.read()
    if not audio_bytes or len(audio_bytes) > MAX_AUDIO_BYTES:
        raise HTTPException(status_code=413, detail="Audio fehlt oder überschreitet 12 MB.")
    if len(history) > 160_000:
        raise HTTPException(status_code=413, detail="Chatverlauf ist zu groß.")
    try:
        prior_messages = json.loads(history)
        hand_data = json.loads(hand_state)
        if not isinstance(prior_messages, list):
            raise ValueError("history must be an array")
    except (ValueError, json.JSONDecodeError) as exc:
        raise HTTPException(status_code=400, detail=f"Ungültiger Kontext: {exc}") from exc

    audio_path = None
    try:
        with tempfile.NamedTemporaryFile(suffix=".wav", delete=False) as temp_audio:
            temp_audio.write(audio_bytes)
            audio_path = temp_audio.name
        segments, _ = get_whisper().transcribe(
            audio_path, language=WHISPER_LANGUAGE or None, beam_size=3, vad_filter=True
        )
        transcript = " ".join(segment.text.strip() for segment in segments).strip()
    except Exception as exc:
        raise HTTPException(status_code=500, detail=f"Whisper fehlgeschlagen: {exc}") from exc
    finally:
        if audio_path:
            try:
                Path(audio_path).unlink(missing_ok=True)
            except OSError:
                pass
    if not transcript:
        raise HTTPException(status_code=422, detail="Es wurde keine Sprache erkannt.")

    image_data = []
    for upload in images or []:
        raw = await upload.read()
        if raw and len(raw) > MAX_IMAGE_BYTES:
            raise HTTPException(status_code=413, detail="Ein Kamerabild überschreitet 4 MB.")
        if raw:
            image_data.append(base64.b64encode(raw).decode("ascii"))

    hand_text = json.dumps(hand_data, ensure_ascii=False, separators=(",", ":"))
    user_text = (
        f"Gesprochene Nachricht: {transcript}\n\n"
        "Handtracking (OpenXR-Lokalraum, Meter; pinch = angenäherte Daumen-Zeigefinger-Geste):\n"
        f"{hand_text}\n"
        "Kamerabilder sind kurze Momentaufnahmen vom Beginn und kurz nach dem Sprechen. "
        "Beschreibe nur, was tatsächlich erkennbar ist."
    )
    messages = []
    for item in prior_messages[-16:]:
        if isinstance(item, dict) and item.get("role") in ("system", "user", "assistant") and isinstance(item.get("content"), str):
            messages.append({"role": item["role"], "content": item["content"]})
    latest = {"role": "user", "content": user_text}
    if image_data:
        latest["images"] = image_data
    messages.append(latest)

    # On a 16 GB GPU, don't keep the 9B chat model and VoxCPM2 resident together.
    vox_ready = release_voxcpm_for_chat()
    ollama_payload = {
        "model": OLLAMA_MODEL,
        "messages": messages,
        "stream": False,
        "options": {"temperature": 0.65, "num_predict": 256},
    }
    if vox_ready:
        # Ollama unloads the chat model after its response; VoxCPM2 loads only afterwards.
        ollama_payload["keep_alive"] = 0

    payload = json.dumps(ollama_payload).encode("utf-8")
    request = urllib.request.Request(
        OLLAMA_URL, data=payload, headers={"Content-Type": "application/json"}, method="POST"
    )
    try:
        with urllib.request.urlopen(request, timeout=180) as response:
            result = json.loads(response.read().decode("utf-8"))
        answer = result.get("message", {}).get("content", "").strip()
    except urllib.error.URLError as exc:
        raise HTTPException(status_code=502, detail=f"Ollama nicht erreichbar: {exc}") from exc
    except (ValueError, KeyError) as exc:
        raise HTTPException(status_code=502, detail=f"Ungültige Ollama-Antwort: {exc}") from exc
    if not answer:
        raise HTTPException(status_code=502, detail="Ollama hat leer geantwortet.")

    answer, assistant_action = extract_assistant_action(answer)
    if not answer:
        answer = "Ich habe eine Aktion vorbereitet."

    use_voxcpm = vox_ready and wait_for_ollama_unload()
    speech_audio = synthesize_speech(answer, use_voxcpm=use_voxcpm)
    return {
        "transcript": transcript,
        "answer": answer,
        "assistant_action": assistant_action,
        "images_received": len(image_data),
        "speech_audio_base64": speech_audio or "",
    }


if __name__ == "__main__":
    import uvicorn
    uvicorn.run(app, host="0.0.0.0", port=8765)
