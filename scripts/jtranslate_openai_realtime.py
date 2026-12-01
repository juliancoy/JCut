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
COLUMNS = ("english", "spanish", "chinese")
LANGUAGE_CODES = tuple(
    code.strip() for code in os.environ.get("JTRANSLATE_LANGUAGES", "en,es,zh").split(",")
)
if len(LANGUAGE_CODES) != len(COLUMNS) or any(not code for code in LANGUAGE_CODES):
    raise SystemExit("JTRANSLATE_LANGUAGES must contain exactly three language codes")
committed = {column: "" for column in COLUMNS}
partial = {column: "" for column in COLUMNS}
source_committed = {column: "" for column in COLUMNS}
source_partial = ""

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
        return "zh"
    words = re.findall(r"[^\W\d_]+", text.lower(), flags=re.UNICODE)
    spanish = sum(word in SPANISH_WORDS for word in words)
    english = sum(word in ENGLISH_WORDS for word in words)
    if re.search(r"[áéíóúüñ¿¡]", text.lower()):
        spanish += 3
    return "es" if spanish > english else "en"


def source_column(text):
    code = source_language(text)
    return COLUMNS[LANGUAGE_CODES.index(code)] if code in LANGUAGE_CODES else None


def publish():
    with state_lock:
        value = {
            language: (committed[language] + partial[language]).strip()
            for language in committed
        }
        for language, transcript in source_committed.items():
            if transcript:
                value[language] = transcript.strip()
        if source_partial:
            language = source_column(source_partial)
            if language:
                value[language] = (source_committed[language] + source_partial).strip()
    with print_lock:
        print(json.dumps(value, ensure_ascii=False), flush=True)


def publish_status(status, message):
    with print_lock:
        print(json.dumps({"status": status, "message": message}), flush=True)


def append(language, delta):
    with state_lock:
        partial[language] += delta
    publish()


def append_source(delta):
    global source_partial
    with state_lock:
        source_partial += delta
    publish()


def finish(language, event):
    final = event.get("transcript") or event.get("text") or partial[language]
    with state_lock:
        if final:
            committed[language] = (committed[language] + " " + final.strip()).strip() + " "
        partial[language] = ""
    publish()


def finish_source(event):
    global source_partial
    final = event.get("transcript") or event.get("text") or source_partial
    with state_lock:
        if final:
            language = source_column(final)
            if language:
                source_committed[language] = (
                    source_committed[language] + " " + final.strip()
                ).strip() + " "
        source_partial = ""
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
                finish(language, event)
            elif kind in ("session.input_transcript.done", "session.input_transcript.completed") and use_source:
                finish_source(event)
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
    sockets = {
        column: connect(code) for column, code in zip(COLUMNS, LANGUAGE_CODES)
    }
except Exception as error:
    publish_status("error", f"OpenAI WebSocket connection failed: {error}")
    raise SystemExit(1)
publish_status("connected", f"Translation WebSockets connected: {', '.join(LANGUAGE_CODES)}")
threads = []
for language, ws in sockets.items():
    thread = threading.Thread(target=receive, args=(ws, language, language == "english"), daemon=True)
    thread.start()
    threads.append(thread)

try:
    while chunk := sys.stdin.buffer.read(4800):
        event = json.dumps({"type": "session.input_audio_buffer.append",
                            "audio": base64.b64encode(chunk).decode()})
        try:
            for ws in sockets.values():
                ws.send(event)
        except Exception as error:
            publish_status("error", f"OpenAI audio stream closed: {error}")
            break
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
