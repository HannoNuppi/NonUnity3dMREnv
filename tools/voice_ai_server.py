import base64
import json
import os
import tempfile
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
MAX_AUDIO_BYTES = 12 * 1024 * 1024
MAX_IMAGE_BYTES = 4 * 1024 * 1024
MAX_TTS_TEXT_CHARS = 1800

app = FastAPI(title="NonUnity MR Local Voice AI", version="0.2.0")
model_lock = Lock()
tts_lock = Lock()


def synthesize_speech(text: str) -> Optional[str]:
    """Create an optional offline WAV response using the Windows SAPI voice."""
    if not text:
        return None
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
            if len(audio) < 44 or audio[:4] != b"RIFF" or len(audio) > 8 * 1024 * 1024:
                return None
            return base64.b64encode(audio).decode("ascii")
    except Exception as exc:
        # Keep text chat available even when Windows has no usable SAPI voice.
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
        "tts": "Windows SAPI (optional)",
    }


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

    payload = json.dumps({
        "model": OLLAMA_MODEL,
        "messages": messages,
        "stream": False,
        "options": {"temperature": 0.65, "num_predict": 256},
    }).encode("utf-8")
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
    speech_audio = synthesize_speech(answer)
    return {
        "transcript": transcript,
        "answer": answer,
        "images_received": len(image_data),
        "speech_audio_base64": speech_audio or "",
    }


if __name__ == "__main__":
    import uvicorn
    uvicorn.run(app, host="0.0.0.0", port=8765)
