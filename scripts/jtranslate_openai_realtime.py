#!/usr/bin/env python3
"""Stream 24 kHz mono PCM16 from stdin to OpenAI realtime translation sessions."""

import base64
import json
import os
import sys
import threading

import websocket


URL = "wss://api.openai.com/v1/realtime/translations?model=gpt-realtime-translate"
KEY = os.environ.get("OPENAI_API_KEY", "")
if not KEY:
    raise SystemExit("OPENAI_API_KEY is not configured")

print_lock = threading.Lock()
state_lock = threading.Lock()
state = {"english": "", "spanish": "", "chinese": ""}
fresh = {"english": True, "spanish": True, "chinese": True}


def publish():
    with state_lock:
        value = dict(state)
    with print_lock:
        print(json.dumps(value, ensure_ascii=False), flush=True)


def publish_status(status, message):
    with print_lock:
        print(json.dumps({"status": status, "message": message}), flush=True)


def append(language, delta):
    with state_lock:
        if fresh[language]:
            state[language] = ""
            fresh[language] = False
        state[language] += delta
    publish()


def receive(ws, language, use_source):
    try:
        while True:
            event = json.loads(ws.recv())
            kind = event.get("type", "")
            if kind == "session.output_transcript.delta":
                append(language, event.get("delta", ""))
            elif kind == "session.input_transcript.delta" and use_source:
                append("english", event.get("delta", ""))
            elif kind in ("session.output_transcript.done", "session.output_transcript.completed"):
                with state_lock:
                    fresh[language] = True
            elif kind in ("session.input_transcript.done", "session.input_transcript.completed") and use_source:
                with state_lock:
                    fresh["english"] = True
            elif kind == "error":
                raise RuntimeError(event.get("error", {}).get("message", "translation error"))
            elif kind == "session.closed":
                return
    except Exception as error:
        publish_status("error", f"OpenAI WebSocket error: {error}")


def connect(language):
    ws = websocket.WebSocket()
    ws.connect(URL, header=[f"Authorization: Bearer {KEY}",
                            "OpenAI-Safety-Identifier: jtranslate-desktop"])
    ws.send(json.dumps({"type": "session.update", "session": {
        "audio": {
            "input": {
                "transcription": {"model": "gpt-realtime-whisper"},
                "noise_reduction": {"type": "near_field"},
            },
            "output": {"language": language},
        }
    }}))
    return ws


publish_status("connecting", "Connecting to OpenAI realtime translation…")
try:
    sockets = {"spanish": connect("es"), "chinese": connect("zh")}
except Exception as error:
    publish_status("error", f"OpenAI WebSocket connection failed: {error}")
    raise SystemExit(1)
publish_status("connected", "Two OpenAI realtime translation WebSockets connected")
threads = []
for language, ws in sockets.items():
    thread = threading.Thread(target=receive, args=(ws, language, language == "spanish"), daemon=True)
    thread.start()
    threads.append(thread)

try:
    while chunk := sys.stdin.buffer.read(4800):
        event = json.dumps({"type": "session.input_audio_buffer.append",
                            "audio": base64.b64encode(chunk).decode()})
        for ws in sockets.values():
            ws.send(event)
finally:
    for ws in sockets.values():
        try:
            ws.send(json.dumps({"type": "session.close"}))
        except Exception:
            ws.close()
    for thread in threads:
        thread.join(timeout=15)
    for ws in sockets.values():
        ws.close()
