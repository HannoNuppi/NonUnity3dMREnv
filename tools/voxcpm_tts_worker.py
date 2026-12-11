"""Small localhost-only VoxCPM2 worker with explicit VRAM lifecycle control."""

import base64
import io
import json
import os
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from threading import RLock

HOST = "127.0.0.1"
PORT = int(os.getenv("VOXCPM_WORKER_PORT", "8766"))
MODEL_ID = os.getenv("VOXCPM_MODEL_ID", "openbmb/VoxCPM2")
VOICE_DESCRIPTION = os.getenv(
    "VOXCPM_VOICE_DESCRIPTION",
    "A warm, clear, natural-sounding German-speaking adult voice, medium pitch, "
    "friendly and calm delivery, conversational pacing, crisp pronunciation.",
)
CFG_VALUE = float(os.getenv("VOXCPM_CFG_VALUE", "2.0"))
INFERENCE_TIMESTEPS = int(os.getenv("VOXCPM_INFERENCE_TIMESTEPS", "10"))
MAX_TEXT_CHARS = 900
MAX_BODY_BYTES = 64 * 1024
MAX_WAV_BYTES = 8 * 1024 * 1024

_model = None
_model_lock = RLock()


def _load_model():
    global _model
    if _model is not None:
        return _model

    import torch
    from voxcpm import VoxCPM

    if not torch.cuda.is_available():
        raise RuntimeError(
            "CUDA ist in dieser VoxCPM2-Python-Umgebung nicht verfügbar. "
            "Installiere die CUDA-12.8-PyTorch-Version erneut."
        )

    print(f"[VoxCPM2] Lade {MODEL_ID} auf die NVIDIA-GPU ...", flush=True)
    _model = VoxCPM.from_pretrained(
        MODEL_ID,
        load_denoiser=False,
        optimize=False,
        device="cuda",
    )
    print("[VoxCPM2] Modell ist geladen.", flush=True)
    return _model


def _unload_model():
    global _model
    if _model is None:
        return
    print("[VoxCPM2] Gebe GPU-Speicher frei ...", flush=True)
    _model = None
    try:
        import gc
        import torch

        gc.collect()
        if torch.cuda.is_available():
            torch.cuda.empty_cache()
            torch.cuda.ipc_collect()
    except Exception as exc:
        print(f"[VoxCPM2] Hinweis beim Freigeben des VRAM: {exc}", flush=True)
    print("[VoxCPM2] GPU-Speicher wurde freigegeben.", flush=True)


class Handler(BaseHTTPRequestHandler):
    server_version = "VoxCPM2-Worker/1.0"

    def log_message(self, fmt, *args):
        print("[VoxCPM2-HTTP] " + (fmt % args), flush=True)

    def _send_json(self, status, value):
        raw = json.dumps(value, ensure_ascii=False).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def _read_json(self):
        try:
            length = int(self.headers.get("Content-Length", "0"))
        except ValueError as exc:
            raise ValueError("Ungültige Content-Length.") from exc
        if length <= 0 or length > MAX_BODY_BYTES:
            raise ValueError("Anfrage fehlt oder ist zu groß.")
        return json.loads(self.rfile.read(length).decode("utf-8"))

    def do_GET(self):
        if self.path != "/health":
            self._send_json(404, {"error": "Not found"})
            return
        with _model_lock:
            self._send_json(200, {
                "status": "ok",
                "model": MODEL_ID,
                "model_loaded": _model is not None,
                "device": "cuda",
            })

    def do_POST(self):
        if self.path not in ("/synthesize", "/unload"):
            self._send_json(404, {"error": "Not found"})
            return
        try:
            payload = self._read_json()
            with _model_lock:
                if self.path == "/unload":
                    _unload_model()
                    self._send_json(200, {"status": "ok", "model_loaded": False})
                    return

                text = payload.get("text", "")
                if not isinstance(text, str) or not text.strip():
                    self._send_json(400, {"error": "Text fehlt."})
                    return
                text = text.strip()[:MAX_TEXT_CHARS]
                designed_text = f"({VOICE_DESCRIPTION}){text}"

                import soundfile as sf
                import torch

                model = _load_model()
                print(f"[VoxCPM2] Erzeuge Sprachausgabe ({len(text)} Zeichen) ...", flush=True)
                with torch.inference_mode():
                    waveform = model.generate(
                        text=designed_text,
                        cfg_value=CFG_VALUE,
                        inference_timesteps=INFERENCE_TIMESTEPS,
                    )

                output = io.BytesIO()
                sf.write(
                    output,
                    waveform,
                    int(model.tts_model.sample_rate),
                    format="WAV",
                    subtype="PCM_16",
                )
                wav_bytes = output.getvalue()
                if len(wav_bytes) < 44 or len(wav_bytes) > MAX_WAV_BYTES:
                    raise ValueError(
                        f"Die erzeugte WAV-Datei hat eine ungültige Größe ({len(wav_bytes)} Bytes)."
                    )
                self._send_json(200, {
                    "status": "ok",
                    "sample_rate": int(model.tts_model.sample_rate),
                    "audio_base64": base64.b64encode(wav_bytes).decode("ascii"),
                })
                print("[VoxCPM2] Sprachausgabe fertig.", flush=True)
        except Exception as exc:
            print(f"[VoxCPM2] Fehler: {exc}", flush=True)
            self._send_json(500, {"error": str(exc)})


class Server(ThreadingHTTPServer):
    allow_reuse_address = True
    daemon_threads = True


if __name__ == "__main__":
    print(f"[VoxCPM2] Worker hört nur lokal auf http://{HOST}:{PORT}", flush=True)
    print("[VoxCPM2] Das Modell wird erst bei der ersten Sprachausgabe geladen.", flush=True)
    try:
        Server((HOST, PORT), Handler).serve_forever()
    except KeyboardInterrupt:
        print("\n[VoxCPM2] Beende Worker ...", flush=True)
        with _model_lock:
            _unload_model()
