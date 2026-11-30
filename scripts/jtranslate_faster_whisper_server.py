#!/usr/bin/env python3
"""Small OpenAI-free REST wrapper for the cached Faster-Whisper model."""

import cgi
import json
import os
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from faster_whisper import WhisperModel


MODEL_NAME = os.environ.get("WHISPER_MODEL", "Systran/faster-whisper-large-v3")
MODEL = WhisperModel(MODEL_NAME, device="cuda", compute_type="float16", local_files_only=True)
MODEL_LOCK = threading.Lock()


class Handler(BaseHTTPRequestHandler):
    def send_json(self, status, value):
        body = json.dumps(value, ensure_ascii=False).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path == "/health":
            self.send_json(200, {"status": "ok", "model": MODEL_NAME})
        else:
            self.send_json(404, {"error": "not found"})

    def do_POST(self):
        if self.path != "/inference":
            self.send_json(404, {"error": "not found"})
            return
        form = cgi.FieldStorage(fp=self.rfile, headers=self.headers,
                                environ={"REQUEST_METHOD": "POST",
                                         "CONTENT_TYPE": self.headers.get("Content-Type", "")})
        upload = form["file"] if "file" in form else None
        if upload is None or not getattr(upload, "file", None):
            self.send_json(400, {"error": "multipart field 'file' is required"})
            return
        with tempfile.NamedTemporaryFile(suffix=".wav") as audio:
            while block := upload.file.read(1024 * 1024):
                audio.write(block)
            audio.flush()
            with MODEL_LOCK:
                segments, _ = MODEL.transcribe(audio.name, language="en", beam_size=5,
                                               vad_filter=True, condition_on_previous_text=False)
                text = " ".join(segment.text.strip() for segment in segments).strip()
        self.send_json(200, {"text": text})

    def log_message(self, message, *args):
        print("[faster-whisper] " + message % args, flush=True)


if __name__ == "__main__":
    ThreadingHTTPServer(("0.0.0.0", 8080), Handler).serve_forever()
