#!/usr/bin/env python3
"""Stream 24 kHz mono PCM16 from stdin to OpenAI realtime translation sessions."""

import base64
import json
import os
import re
import sys
import threading

import websocket


URL = "wss://api.openai.com/v1/realtime/translations?model=gpt-realtime-translate"
KEY = os.environ.get("OPENAI_API_KEY", "")
if not KEY:
    raise SystemExit("OPENAI_API_KEY is not configured")

print_lock = threading.Lock()
state_lock = threading.Lock()
translations = {"english": "", "spanish": "", "chinese": ""}
fresh = {"english": True, "spanish": True, "chinese": True}
source = ""

SPANISH_WORDS = {
    "aquí", "así", "bien", "como", "cómo", "con", "de", "el", "ella", "en",
    "es", "esta", "está", "gracias", "hablar", "hola", "la", "las", "lo", "los",
    "me", "mejor", "mi", "muy", "no", "para", "pero", "por", "que", "qué", "se",
    "sí", "soy", "su", "un", "una", "y", "yo",
}
ENGLISH_WORDS = {
    "a", "and", "are", "better", "but", "for", "here", "how", "i", "in", "is",
    "it", "me", "my", "name", "not", "of", "on", "that", "the", "this", "to",
    "we", "what", "with", "you",
}


def source_language(text):
    if any("\u3400" <= character <= "\u9fff" for character in text):
        return "chinese"
    words = re.findall(r"[^\W\d_]+", text.lower(), flags=re.UNICODE)
    spanish = sum(word in SPANISH_WORDS for word in words)
    english = sum(word in ENGLISH_WORDS for word in words)
    if re.search(r"[áéíóúüñ¿¡]", text.lower()):
        spanish += 3
    return "spanish" if spanish > english else "english"


def publish():
    with state_lock:
        value = dict(translations)
        if source:
            value[source_language(source)] = source
    with print_lock:
        print(json.dumps(value, ensure_ascii=False), flush=True)


def publish_status(status, message):
    with print_lock:
        print(json.dumps({"status": status, "message": message}), flush=True)


def append(language, delta):
    with state_lock:
        if fresh[language]:
            translations[language] = ""
            fresh[language] = False
        translations[language] += delta
    publish()


def append_source(delta):
    global source
    with state_lock:
        source += delta
    publish()


def receive(ws, language, use_source):
    try:
        while True:
            event = json.loads(ws.recv())
            kind = event.get("type", "")
            if kind == "session.output_transcript.delta":
                append(language, event.get("delta", ""))
            elif kind == "session.input_transcript.delta" and use_source:
                append_source(event.get("delta", ""))
            elif kind in ("session.output_transcript.done", "session.output_transcript.completed"):
                with state_lock:
                    fresh[language] = True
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
    sockets = {"english": connect("en"), "spanish": connect("es"), "chinese": connect("zh")}
except Exception as error:
    publish_status("error", f"OpenAI WebSocket connection failed: {error}")
    raise SystemExit(1)
publish_status("connected", "English, Spanish, and Chinese translation WebSockets connected")
threads = []
for language, ws in sockets.items():
    thread = threading.Thread(target=receive, args=(ws, language, language == "english"), daemon=True)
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
