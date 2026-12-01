#!/usr/bin/env python3
"""Stream 24 kHz mono PCM16 from stdin to OpenAI realtime translation sessions."""

import base64
import json
import os
import sys
import threading
import urllib.parse
import urllib.request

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
source_code = None
source_generation = 0
detection_pending = False
silence_frames = 0
segment_boundary_pending = False


def publish():
    with state_lock:
        value = {
            language: (committed[language] + partial[language]).strip()
            for language in committed
        }
        for language, transcript in source_committed.items():
            if transcript:
                value[language] = transcript.strip()
        if source_code in LANGUAGE_CODES and source_partial:
            column = COLUMNS[LANGUAGE_CODES.index(source_code)]
            value[column] = (source_committed[column] + source_partial).strip()
    with print_lock:
        print(json.dumps(value, ensure_ascii=False), flush=True)


def publish_status(status, message):
    with print_lock:
        print(json.dumps({"status": status, "message": message}), flush=True)


def append(language, delta):
    with state_lock:
        partial[language] += delta
    publish()


def detect_source_language(text, generation):
    global detection_pending, source_code
    detected = None
    if any("\u3400" <= character <= "\u9fff" for character in text):
        detected = "zh"
    else:
        endpoint = os.environ.get("JTRANSLATE_TRANSLATE_URL", "http://127.0.0.1:8095")
        try:
            request = urllib.request.Request(
                endpoint.rstrip("/") + "/detect",
                data=urllib.parse.urlencode({"q": text}).encode(),
            )
            with urllib.request.urlopen(request, timeout=2) as response:
                candidates = json.load(response)
            if candidates:
                detected = candidates[0].get("language")
        except Exception:
            detected = None
    with state_lock:
        if generation == source_generation:
            source_code = detected if detected in LANGUAGE_CODES else None
            detection_pending = False
    publish()


def append_source(delta):
    global source_partial, source_code, detection_pending
    start_detection = False
    with state_lock:
        source_partial += delta
        if source_code is None and any("\u3400" <= character <= "\u9fff" for character in source_partial):
            source_code = "zh" if "zh" in LANGUAGE_CODES else None
        elif source_code is None and len(source_partial.strip()) >= 12 and not detection_pending:
            detection_pending = True
            start_detection = True
        text = source_partial
        generation = source_generation
    if start_detection:
        threading.Thread(target=detect_source_language, args=(text, generation), daemon=True).start()
    publish()


def start_source_segment():
    global source_partial, source_code, source_generation, detection_pending
    with state_lock:
        if source_partial and source_code in LANGUAGE_CODES:
            column = COLUMNS[LANGUAGE_CODES.index(source_code)]
            source_committed[column] = (
                source_committed[column] + " " + source_partial.strip()
            ).strip() + " "
        source_partial = ""
        source_code = None
        source_generation += 1
        detection_pending = False


def finish(language, event):
    final = event.get("transcript") or event.get("text") or partial[language]
    with state_lock:
        if final:
            committed[language] = (committed[language] + " " + final.strip()).strip() + " "
        partial[language] = ""
    publish()


def receive(ws, language, receive_source=False):
    try:
        while True:
            event = json.loads(ws.recv())
            kind = event.get("type", "")
            if kind == "session.output_transcript.delta":
                append(language, event.get("delta", ""))
            elif kind == "session.input_transcript.delta" and receive_source:
                append_source(event.get("delta", ""))
            elif kind in ("session.output_transcript.done", "session.output_transcript.completed"):
                finish(language, event)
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
    thread = threading.Thread(
        target=receive, args=(ws, language, language == COLUMNS[0]), daemon=True
    )
    thread.start()
    threads.append(thread)

try:
    # 4,800 PCM16 samples = 9,600 bytes = one 200 ms engine frame.
    while chunk := sys.stdin.buffer.read(9600):
        is_timing_silence = not any(chunk)
        if is_timing_silence:
            silence_frames += 1
            if silence_frames >= 3:
                segment_boundary_pending = True
        else:
            if segment_boundary_pending:
                start_source_segment()
                segment_boundary_pending = False
            silence_frames = 0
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
