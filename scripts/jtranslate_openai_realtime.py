#!/usr/bin/env python3
"""Stream 24 kHz mono PCM16 from stdin to OpenAI realtime translation sessions."""

import base64
import json
import os
import signal
import sys
import threading
import time
import urllib.parse
import urllib.request

import websocket


URL = "wss://api.openai.com/v1/realtime/translations?model=gpt-realtime-translate"
KEY = os.environ.get("OPENAI_API_KEY", "")
if not KEY:
    raise SystemExit("OPENAI_API_KEY is not configured")

print_lock = threading.Lock()
state_lock = threading.Lock()
socket_failure = threading.Event()
shutting_down = threading.Event()
boundary_requested = threading.Event()
signal.signal(signal.SIGUSR1, lambda _signum, _frame: boundary_requested.set())
ALL_COLUMNS = ("english", "spanish", "chinese")
raw_specs = os.environ.get("JTRANSLATE_COLUMN_SPECS", "english:en,spanish:es,chinese:zh")
specs = [item.split(":", 1) for item in raw_specs.split(",") if item]
if (not specs or any(len(item) != 2 or item[0] not in ALL_COLUMNS or not item[1] for item in specs)
        or len({item[0] for item in specs}) != len(specs)):
    raise SystemExit("JTRANSLATE_COLUMN_SPECS must contain unique column:language pairs")
COLUMNS = tuple(item[0] for item in specs)
LANGUAGE_CODES = tuple(item[1] for item in specs)
committed = {column: "" for column in COLUMNS}
partial = {column: "" for column in COLUMNS}
archived = {column: "" for column in COLUMNS}
source_partial = ""
source_code = None
source_generation = 0
detection_pending = False
silence_frames = 0
segment_boundary_pending = False
have_seen_audio = False
output_event_counts = {column: 0 for column in COLUMNS}
source_event_count = 0
session_states = {column: "disconnected" for column in COLUMNS}


def publish():
    with state_lock:
        value = {
            language: (archived.get(language, "") + " " + committed.get(language, "") +
                       partial.get(language, "")).strip()
            for language in ALL_COLUMNS
        }
        # Each output socket contains the complete conversation translated into
        # its target language, including passages already spoken in that
        # language.  Keep that stream authoritative: replacing it with source
        # transcription loses translated passages when the speaker changes
        # languages mid-session.  Source transcription is only a low-latency
        # fallback before the corresponding output socket has produced text.
        if source_code in LANGUAGE_CODES and source_partial:
            column = COLUMNS[LANGUAGE_CODES.index(source_code)]
            if not (committed[column] + partial[column]).strip():
                value[column] = (archived[column] + " " + source_partial).strip()
        value["_diagnostics"] = {
            "output_events": dict(output_event_counts),
            "source_events": source_event_count,
            "source_language": source_code,
        }
    with print_lock:
        print(json.dumps(value, ensure_ascii=False), flush=True)


def publish_status(status, message):
    with state_lock:
        counts = dict(output_event_counts)
        sources = source_event_count
        sessions = dict(session_states)
    with print_lock:
        print(json.dumps({
            "status": status,
            "message": message,
            "output_events": counts,
            "source_events": sources,
            "sessions": sessions,
        }), flush=True)


def set_session_state(column, value):
    with state_lock:
        session_states[column] = value


def append(language, delta):
    with state_lock:
        partial[language] += delta
        output_event_counts[language] += 1
    publish()


def detect_language(text):
    if any("\u3400" <= character <= "\u9fff" for character in text):
        return "zh"
    if any("\u0900" <= character <= "\u097f" for character in text):
        return "hi"
    endpoint = os.environ.get("JTRANSLATE_TRANSLATE_URL", "http://127.0.0.1:8095")
    try:
        request = urllib.request.Request(
            endpoint.rstrip("/") + "/detect",
            data=urllib.parse.urlencode({"q": text}).encode(),
        )
        with urllib.request.urlopen(request, timeout=2) as response:
            candidates = json.load(response)
        return candidates[0].get("language") if candidates else None
    except Exception:
        return None


def detect_source_language(text, generation):
    global detection_pending, source_code
    detected = detect_language(text)
    with state_lock:
        if generation == source_generation:
            source_code = detected if detected in LANGUAGE_CODES else None
            detection_pending = False
    publish()


def append_source(delta):
    global source_partial, source_code, detection_pending, source_event_count
    start_detection = False
    with state_lock:
        source_partial += delta
        source_event_count += 1
        if source_code is None and any("\u3400" <= character <= "\u9fff" for character in source_partial):
            source_code = "zh" if "zh" in LANGUAGE_CODES else None
        elif source_code is None and len(source_partial.strip()) >= 4 and not detection_pending:
            detection_pending = True
            start_detection = True
        text = source_partial
        generation = source_generation
    if start_detection:
        threading.Thread(target=detect_source_language, args=(text, generation), daemon=True).start()
    publish()


def archive_source_segment():
    global source_partial, source_code, source_generation, detection_pending
    detected = source_code or detect_language(source_partial)
    with state_lock:
        source_text = source_partial.strip()
        for column, code in zip(COLUMNS, LANGUAGE_CODES):
            output_text = (committed[column] + partial[column]).strip()
            segment_text = source_text if source_text and code == detected else output_text
            if segment_text:
                archived[column] = (archived[column] + " " + segment_text).strip() + " "
            committed[column] = ""
            partial[column] = ""
        source_partial = ""
        source_code = None
        source_generation += 1
        detection_pending = False
    publish()


def finish(language, event):
    final = event.get("transcript") or event.get("text") or partial[language]
    with state_lock:
        if final:
            committed[language] = (committed[language] + " " + final.strip()).strip() + " "
        partial[language] = ""
    publish()


def receive(ws, language, closing, closed, receive_source=False):
    try:
        while True:
            message = ws.recv()
            if not message:
                if shutting_down.is_set() or closing.is_set():
                    return
                raise RuntimeError(f"{language} WebSocket closed without a session.close event")
            event = json.loads(message)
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
                closed.set()
                return
    except Exception as error:
        if shutting_down.is_set() or closing.is_set():
            return
        set_session_state(language, "failed")
        if not socket_failure.is_set():
            publish_status("error", f"{language} WebSocket failed; reconnecting all sessions: {error}")
        socket_failure.set()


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


def start_sessions():
    active = {}
    for column, code in zip(COLUMNS, LANGUAGE_CODES):
        set_session_state(column, "connecting")
        publish_status("connecting", f"Connecting {code} translation WebSocket…")
        try:
            active[column] = connect(code)
        except Exception:
            set_session_state(column, "failed")
            publish_status("error", f"{code} translation WebSocket failed to connect")
            for socket in active.values():
                socket.close()
            raise
        set_session_state(column, "connected")
        publish_status("connecting", f"Connected {code}; opening remaining translation WebSockets…")
    closing = {column: threading.Event() for column in COLUMNS}
    closed = {column: threading.Event() for column in COLUMNS}
    active_threads = []
    for language, ws in active.items():
        thread = threading.Thread(
            target=receive,
            args=(ws, language, closing[language], closed[language], language == COLUMNS[0]),
            daemon=True,
        )
        thread.start()
        active_threads.append(thread)
    return active, closing, closed, active_threads


def close_sessions(active, closing, closed, active_threads):
    for column in active:
        set_session_state(column, "closing")
    for event in closing.values():
        event.set()
    for ws in active.values():
        try:
            ws.send(json.dumps({"type": "session.close"}))
        except Exception:
            pass
    deadline = time.monotonic() + 15
    for event in closed.values():
        event.wait(timeout=max(0, deadline - time.monotonic()))
    for ws in active.values():
        ws.close()
    for thread in active_threads:
        thread.join(timeout=2)
    for column in active:
        set_session_state(column, "disconnected")


publish_status("connecting", "Connecting to OpenAI realtime translation…")
try:
    sockets, closing_events, closed_events, threads = start_sessions()
except Exception as error:
    publish_status("error", f"OpenAI WebSocket connection failed: {error}")
    raise SystemExit(1)
publish_status("connected", f"Translation WebSockets connected: {', '.join(LANGUAGE_CODES)}")

try:
    # 4,800 PCM16 samples = 9,600 bytes = one 200 ms engine frame.
    while chunk := sys.stdin.buffer.read(9600):
        if socket_failure.is_set():
            break
        if boundary_requested.is_set():
            boundary_requested.clear()
            if have_seen_audio:
                segment_boundary_pending = True
        is_timing_silence = not any(chunk)
        if is_timing_silence:
            silence_frames += 1
            if have_seen_audio and silence_frames >= 5:
                segment_boundary_pending = True
        else:
            if segment_boundary_pending:
                archive_source_segment()
                segment_boundary_pending = False
            have_seen_audio = True
            silence_frames = 0
        event = json.dumps({"type": "session.input_audio_buffer.append",
                            "audio": base64.b64encode(chunk).decode()})
        try:
            for ws in sockets.values():
                ws.send(event)
        except Exception as error:
            publish_status("error", f"OpenAI audio stream closed: {error}")
            socket_failure.set()
            break
finally:
    # session.close asks the service to flush buffered audio. Keep receiving
    # until each translation socket acknowledges session.closed; closing the
    # transports first can drop the last utterance (especially after a source
    # language handoff).
    close_sessions(sockets, closing_events, closed_events, threads)
    archive_source_segment()
    shutting_down.set()
