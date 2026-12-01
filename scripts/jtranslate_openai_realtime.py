#!/usr/bin/env python3
"""Stream 24 kHz mono PCM16 from stdin to OpenAI realtime translation sessions."""

import base64
from collections import deque
import json
import os
import select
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
socket_failure_reason = ""
shutting_down = threading.Event()
boundary_requested = threading.Event()
signal.signal(signal.SIGUSR1, lambda _signum, _frame: boundary_requested.set())


def interrupt_main(_signum, _frame):
    if shutting_down.is_set():
        os._exit(0)
    raise KeyboardInterrupt


signal.signal(signal.SIGTERM, interrupt_main)
ALL_COLUMNS = ("english", "spanish", "chinese")
raw_specs = os.environ.get("JTRANSLATE_COLUMN_SPECS", "english:en,spanish:es,chinese:zh")
specs = [item.split(":", 1) for item in raw_specs.split(",") if item]
if (not specs or any(len(item) != 2 or item[0] not in ALL_COLUMNS or not item[1] for item in specs)
        or len({item[0] for item in specs}) != len(specs)):
    raise SystemExit("JTRANSLATE_COLUMN_SPECS must contain unique column:language pairs")
COLUMNS = tuple(item[0] for item in specs)
LANGUAGE_CODES = tuple(item[1] for item in specs)
SOURCE_COLUMN = COLUMNS[0] if os.environ.get("JTRANSLATE_SOURCE_TRANSCRIPTION") == "1" else None
translated_text = {column: "" for column in COLUMNS}
source_partial = ""
source_chunks = deque(maxlen=4096)
source_code = None
source_generation = 0
segment_started = time.monotonic()
detection_pending = False
silence_frames = 0
segment_boundary_pending = False
have_seen_audio = False
output_event_counts = {column: 0 for column in COLUMNS}
last_output_elapsed = {column: None for column in COLUMNS}
last_output_received = {column: time.monotonic() for column in COLUMNS}
source_fallback_text = {column: "" for column in COLUMNS}
source_event_count = 0
session_states = {column: "disconnected" for column in COLUMNS}
audio_frames_sent = {column: 0 for column in COLUMNS}
audio_input_frames = 0
last_source_received = None
publish_sequence = 0
output_broken = threading.Event()
STALL_SECONDS = float(os.environ.get("JTRANSLATE_TARGET_STALL_SECONDS", "15"))
STARTUP_STALL_SECONDS = float(os.environ.get("JTRANSLATE_TARGET_STARTUP_SECONDS", "30"))


def request_reconnect(message):
    global socket_failure_reason
    with state_lock:
        if socket_failure_reason:
            return
        socket_failure_reason = message
    publish_status("error", message)
    socket_failure.set()


def close_transport(column, ws, reason):
    print(f"JTranslate realtime: closing {column} WebSocket: {reason}",
          file=sys.stderr, flush=True)
    try:
        ws.close()
    except Exception as error:
        print(f"JTranslate realtime: {column} WebSocket close failed: {error}",
              file=sys.stderr, flush=True)


def diagnostics_locked(now):
    return {
        "publish_sequence": publish_sequence,
        "audio_input_frames": audio_input_frames,
        "audio_frames_sent": dict(audio_frames_sent),
        "output_events": dict(output_event_counts),
        "source_events": source_event_count,
        "source_language": source_code,
        "source_age_ms": (round((now - last_source_received) * 1000)
                          if last_source_received is not None else None),
        "last_output_age_ms": {
            column: (round((now - last_output_received[column]) * 1000)
                     if output_event_counts[column] else None)
            for column in COLUMNS
        },
        "last_output_elapsed_ms": dict(last_output_elapsed),
        "source_fallback": [column for column in COLUMNS if source_fallback_text[column]],
    }


def emit(value):
    if output_broken.is_set():
        return
    payload = json.dumps(value, ensure_ascii=False) + "\n"
    with print_lock:
        if output_broken.is_set():
            return
        try:
            sys.stdout.write(payload)
            sys.stdout.flush()
        except (BrokenPipeError, OSError):
            output_broken.set()
            # Prevent Python's interpreter-shutdown flush from printing a
            # second BrokenPipeError after JTranslate has closed its pipe.
            try:
                descriptor = os.open(os.devnull, os.O_WRONLY)
                os.dup2(descriptor, sys.stdout.fileno())
                os.close(descriptor)
            except OSError:
                pass


def publish():
    global publish_sequence
    with state_lock:
        publish_sequence += 1
        value = {
            language: (translated_text.get(language, "") +
                       source_fallback_text.get(language, "")).strip()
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
            output_stale = time.monotonic() - last_output_received[column] >= 1.0
            if not translated_text[column].strip() or output_stale:
                elapsed = last_output_elapsed[column]
                suffix = "".join(delta for chunk_elapsed, received, delta in source_chunks
                    if (elapsed is not None and chunk_elapsed is not None and chunk_elapsed > elapsed) or
                       ((elapsed is None or chunk_elapsed is None) and
                        received > last_output_received[column]))
                if suffix:
                    source_fallback_text[column] = suffix
                    value[column] = (translated_text[column] + source_fallback_text[column]).strip()
        value["_diagnostics"] = diagnostics_locked(time.monotonic())
    emit(value)


def publish_status(status, message):
    with state_lock:
        sessions = dict(session_states)
        diagnostics = diagnostics_locked(time.monotonic())
    emit({
        "status": status,
        "message": message,
        "sessions": sessions,
        "_diagnostics": diagnostics,
    })


def set_session_state(column, value):
    with state_lock:
        session_states[column] = value


def append(language, delta, elapsed_ms=None):
    with state_lock:
        translated_text[language] += delta
        source_fallback_text[language] = ""
        output_event_counts[language] += 1
        last_output_received[language] = time.monotonic()
        if elapsed_ms is not None:
            last_output_elapsed[language] = elapsed_ms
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
    check_stalled_targets()


def append_source(delta, elapsed_ms=None):
    global source_partial, source_code, detection_pending, source_event_count, last_source_received
    start_detection = False
    with state_lock:
        source_partial += delta
        source_chunks.append((elapsed_ms, time.monotonic(), delta))
        last_source_received = time.monotonic()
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
    check_stalled_targets()


def check_stalled_targets():
    with state_lock:
        detected = source_code
        now = time.monotonic()
        stalled = [column for column, code in zip(COLUMNS, LANGUAGE_CODES)
            if detected in LANGUAGE_CODES and code != detected and
               now - max(last_output_received[column], segment_started) >=
                   (STALL_SECONDS if output_event_counts[column] else STARTUP_STALL_SECONDS)]
    if stalled and not socket_failure.is_set():
        request_reconnect("Stalled translation output: " + ", ".join(stalled) +
                          "; reconnecting all sessions")


def advance_source_segment():
    global source_partial, source_code, source_generation, detection_pending, segment_started
    with state_lock:
        source_partial = ""
        source_code = None
        source_generation += 1
        segment_started = time.monotonic()
        detection_pending = False

def receive(ws, language, closing, closed, receive_source=False):
    seen_events = set()
    recent_events = deque()
    try:
        while True:
            message = ws.recv()
            if not message:
                if shutting_down.is_set() or closing.is_set():
                    return
                raise RuntimeError(f"{language} WebSocket closed without a session.close event")
            event = json.loads(message)
            event_id = event.get("event_id")
            if event_id and event_id in seen_events:
                continue
            if event_id:
                seen_events.add(event_id)
                recent_events.append(event_id)
                if len(recent_events) > 4096:
                    seen_events.discard(recent_events.popleft())
            kind = event.get("type", "")
            if kind == "session.output_transcript.delta":
                append(language, event.get("delta", ""), event.get("elapsed_ms"))
            elif kind == "session.input_transcript.delta" and receive_source:
                append_source(event.get("delta", ""), event.get("elapsed_ms"))
            elif kind == "error":
                raise RuntimeError(event.get("error", {}).get("message", "translation error"))
            elif kind == "session.closed":
                closed.set()
                return
    except Exception as error:
        if shutting_down.is_set() or closing.is_set():
            return
        set_session_state(language, "failed")
        request_reconnect(f"{language} WebSocket failed; reconnecting all sessions: {error}")
    finally:
        closed.set()


def connect(language, transcribe_source):
    ws = websocket.WebSocket()
    ws.connect(URL, header=[f"Authorization: Bearer {KEY}",
                            "OpenAI-Safety-Identifier: jtranslate-desktop"], timeout=10)
    ws.send(json.dumps({"type": "session.update", "session": {
        "audio": {
            "input": {
                "transcription": {"model": "gpt-realtime-whisper"} if transcribe_source else None,
                "noise_reduction": {"type": "near_field"},
            },
            "output": {"language": language},
        }
    }}))
    # The handshake timeout must not become an idle receive timeout.
    ws.settimeout(None)
    return ws


def start_sessions():
    active = {}
    for column, code in zip(COLUMNS, LANGUAGE_CODES):
        set_session_state(column, "connecting")
        publish_status("connecting", f"Connecting {code} translation WebSocket…")
        try:
            active[column] = connect(code, column == SOURCE_COLUMN)
        except Exception:
            set_session_state(column, "failed")
            publish_status("error", f"{code} translation WebSocket failed to connect")
            for column, socket in active.items():
                close_transport(column, socket, f"connection setup failed for {code}")
            raise
        set_session_state(column, "connected")
        publish_status("connecting", f"Connected {code}; opening remaining translation WebSockets…")
    closing = {column: threading.Event() for column in COLUMNS}
    closed = {column: threading.Event() for column in COLUMNS}
    active_threads = []
    for language, ws in active.items():
        thread = threading.Thread(
            target=receive,
            args=(ws, language, closing[language], closed[language], language == SOURCE_COLUMN),
            daemon=True,
        )
        thread.start()
        active_threads.append(thread)
    return active, closing, closed, active_threads


def close_sessions(active, closing, closed, active_threads, reason):
    publish_status("closing", f"Closing translation WebSockets: {reason}")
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
    for column, ws in active.items():
        close_transport(column, ws, reason)
    for thread in active_threads:
        thread.join(timeout=2)
    for column in active:
        set_session_state(column, "disconnected")


def audio_frames():
    fd = sys.stdin.fileno()
    pending = bytearray()
    while not socket_failure.is_set() and not output_broken.is_set():
        if not select.select([fd], [], [], 0.1)[0]:
            continue
        chunk = os.read(fd, 9600 - len(pending))
        if not chunk:
            if pending:
                yield bytes(pending)
            return
        pending.extend(chunk)
        if len(pending) == 9600:
            yield bytes(pending)
            pending.clear()


sockets = {}
closing_events = {}
closed_events = {}
threads = []
close_reason = "audio input ended"
try:
    publish_status("connecting", "Connecting to OpenAI realtime translation…")
    try:
        sockets, closing_events, closed_events, threads = start_sessions()
    except Exception as error:
        publish_status("error", f"OpenAI WebSocket connection failed: {error}")
        raise SystemExit(1)
    publish_status("connected", f"Translation WebSockets connected: {', '.join(LANGUAGE_CODES)}")
    # 4,800 PCM16 samples = 9,600 bytes = one 200 ms engine frame.
    for chunk in audio_frames():
        with state_lock:
            audio_input_frames += 1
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
                advance_source_segment()
                segment_boundary_pending = False
            have_seen_audio = True
            silence_frames = 0
        event = json.dumps({"type": "session.input_audio_buffer.append",
                            "audio": base64.b64encode(chunk).decode()})
        try:
            for column, ws in sockets.items():
                ws.send(event)
                with state_lock:
                    audio_frames_sent[column] += 1
        except Exception as error:
            close_reason = f"audio send failed: {error}"
            request_reconnect(f"OpenAI audio stream closed: {error}")
            break
except KeyboardInterrupt:
    close_reason = "helper interrupted"
    shutting_down.set()
finally:
    # session.close asks the service to flush buffered audio. Keep receiving
    # until each translation socket acknowledges session.closed; closing the
    # transports first can drop the last utterance (especially after a source
    # language handoff).
    shutting_down.set()
    if sockets:
        close_sessions(sockets, closing_events, closed_events, threads,
                       socket_failure_reason or close_reason)
    advance_source_segment()
