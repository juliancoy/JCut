#!/usr/bin/env python3
"""Stream 24 kHz mono PCM16 from stdin to OpenAI realtime translation sessions."""

import base64
from collections import deque
import json
import os
import re
import select
import signal
import sys
import threading
import time
import urllib.parse
import urllib.request

import websocket


URL = "wss://api.openai.com/v1/realtime/translations?model=gpt-realtime-translate"
MODEL = os.environ.get("JTRANSLATE_REALTIME_MODEL", "gpt-realtime-translate")
SPEECHMATICS = MODEL in ("standard", "enhanced")
SOURCE_LANGUAGE = os.environ.get("JTRANSLATE_REALTIME_INPUT_LANGUAGE", "en")
KEY = os.environ.get("SPEECHMATICS_API_KEY" if SPEECHMATICS else "OPENAI_API_KEY", "")
if not KEY:
    raise SystemExit("The translation provider API key is not configured")

print_lock = threading.Lock()
state_lock = threading.Lock()
audio_ready = threading.Condition(state_lock)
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
SPEECHMATICS_TARGETS = set("bg ca zh cs da de el es et fi fr gl hi hr hu id it ja ko lt lv ms nl no pl pt ro ru sk sl sv tr uk vi".split())
unsupported = {column for column, target in specs if SPEECHMATICS and
               target != SOURCE_LANGUAGE and
               not (SOURCE_LANGUAGE == "en" and target in SPEECHMATICS_TARGETS or
                    target == "en" and SOURCE_LANGUAGE in SPEECHMATICS_TARGETS)}
SOURCE_COLUMN = (COLUMNS[0] if not SPEECHMATICS and
                 os.environ.get("JTRANSLATE_SOURCE_TRANSCRIPTION") == "1" else None)
translated_text = {column: "" for column in COLUMNS}
provisional_text = dict.fromkeys(COLUMNS, "")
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
session_states = {column: "unsupported pair" if column in unsupported else "disconnected"
                  for column in COLUMNS}
audio_frames_sent = {column: 0 for column in COLUMNS}
audio_cursor = dict.fromkeys(COLUMNS, 0)
audio_high_water = dict.fromkeys(COLUMNS, 0)
audio_replayed = dict.fromkeys(COLUMNS, 0)
audio_dropped = dict.fromkeys(COLUMNS, 0)
audio_queue = deque(maxlen=150)  # 30 seconds of 200 ms frames.
reconnect_reason = {}
audio_input_frames = 0
last_source_received = None
publish_sequence = 0
output_broken = threading.Event()
STALL_SECONDS = float(os.environ.get("JTRANSLATE_TARGET_STALL_SECONDS", "15"))
STARTUP_STALL_SECONDS = float(os.environ.get("JTRANSLATE_TARGET_STARTUP_SECONDS", "30"))


def request_reconnect(column, message):
    with audio_ready:
        if column in reconnect_reason:
            return
        reconnect_reason[column] = message
        session_states[column] = "reconnecting"
        audio_ready.notify_all()
    publish_status("error", message)


def close_transport(column, ws, reason):
    print(f"JTranslate realtime: closing {column} WebSocket: {reason}",
          file=sys.stderr, flush=True)
    try:
        ws.close(timeout=1)
    except Exception as error:
        print(f"JTranslate realtime: {column} WebSocket close failed: {error}",
              file=sys.stderr, flush=True)


def diagnostics_locked(now):
    return {
        "publish_sequence": publish_sequence,
        "audio_input_frames": audio_input_frames,
        "audio_frames_sent": dict(audio_frames_sent),
        "audio_frames_queued": {column: (0 if column in unsupported else
                                        min(len(audio_queue), audio_input_frames - cursor))
                                for column, cursor in audio_cursor.items()},
        "audio_frames_replayed": dict(audio_replayed),
        "audio_frames_dropped": dict(audio_dropped),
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
            language: (translated_text.get(language, "") + provisional_text.get(language, "") +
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
        "connected": bool(set(sessions) - unsupported) and
                     all(sessions[column] == "connected" for column in sessions if column not in unsupported),
        "_diagnostics": diagnostics,
    })


def set_session_state(column, value):
    with state_lock:
        session_states[column] = value


def merge_replay(previous, current):
    # A reconnect may translate the overlap with different wording. Only
    # remove an exact word sequence at the boundary, ignoring case/punctuation.
    before = [match.group().casefold() for match in re.finditer(r"\w+", previous[-512:])][-12:]
    after = list(re.finditer(r"\w+", current[:512]))
    words = [match.group().casefold() for match in after]
    for count in range(min(len(before), len(words)), 1, -1):
        if before[-count:] == words[:count]:
            current = current[after[count - 1].end():]
            break
    if current and previous and current[0].isalnum() and not previous[-1].isspace():
        return previous + " " + current
    return previous + current


def append(language, text, elapsed_ms=None, caption_base=None):
    with state_lock:
        if caption_base is None:
            translated_text[language] += text
        else:
            translated_text[language] = merge_replay(caption_base, text)
        provisional_text[language] = ""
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
            if session_states[column] == "connected" and detected in LANGUAGE_CODES and code != detected and
               now - max(last_output_received[column], segment_started) >=
                   (STALL_SECONDS if output_event_counts[column] else STARTUP_STALL_SECONDS)]
    for column in stalled:
        request_reconnect(column, f"Stalled translation output: {column}")


def advance_source_segment():
    global source_partial, source_code, source_generation, detection_pending, segment_started
    with state_lock:
        source_partial = ""
        source_code = None
        source_generation += 1
        segment_started = time.monotonic()
        detection_pending = False

def speechmatics_output(event, target):
    kind = event.get("message")
    if kind == "Error":
        return {"type": "error", "error": {"message": event.get("reason", "Speechmatics error")}}
    if kind == "EndOfTranscript":
        return {"type": "session.closed"}
    if kind in ("AddTranscript", "AddPartialTranscript") and target == SOURCE_LANGUAGE:
        span = event["metadata"]
        words = span.get("transcript", "")
    elif kind in ("AddTranslation", "AddPartialTranslation") and event.get("language") == speechmatics_code(target):
        results = event.get("results", [])
        if not results:
            return {}
        span = results[-1]
        words = " ".join(result["content"] for result in results)
    else:
        return {}
    if not words.strip():
        return {}
    event_type = "output_partial" if kind.startswith("AddPartial") else "session.output_transcript.delta"
    return {"type": event_type, "delta": " " + words.strip(),
            "elapsed_ms": round(span["end_time"] * 1000) if "end_time" in span else None}


def speechmatics_code(language):
    return "cmn" if language == "zh" else language


def receive(ws, language, target, closing, closed, start_frame, replay):
    seen_events = set()
    recent_events = deque()
    caption_base = translated_text[language] if replay else None
    recovered = ""
    try:
        while True:
            try:
                message = ws.recv()
            except websocket.WebSocketTimeoutException:
                continue
            if not message:
                if shutting_down.is_set() or closing.is_set():
                    return
                raise RuntimeError(f"{language} WebSocket closed without a session.close event")
            event = json.loads(message)
            if SPEECHMATICS:
                event = speechmatics_output(event, target)
            event_id = event.get("event_id")
            if event_id and event_id in seen_events:
                continue
            if event_id:
                seen_events.add(event_id)
                recent_events.append(event_id)
                if len(recent_events) > 4096:
                    seen_events.discard(recent_events.popleft())
            kind = event.get("type", "")
            elapsed = event.get("elapsed_ms")
            if elapsed is not None:
                elapsed += start_frame * 200
            if kind == "session.output_transcript.delta":
                delta = event.get("delta", "")
                if caption_base is not None:
                    recovered += delta
                    append(language, recovered, elapsed, caption_base)
                    if len(recovered) >= 512 or len(recovered.split()) > 12:
                        caption_base = None
                        recovered = ""
                else:
                    append(language, delta, elapsed)
            elif kind == "output_partial":
                with state_lock:
                    provisional_text[language] = event["delta"]
                    last_output_received[language] = time.monotonic()
                publish()
            elif kind == "session.input_transcript.delta" and language == SOURCE_COLUMN:
                append_source(event.get("delta", ""), elapsed)
            elif kind == "error":
                raise RuntimeError(event.get("error", {}).get("message", "translation error"))
            elif kind == "session.closed":
                if not closing.is_set():
                    request_reconnect(language, f"{language} WebSocket session closed by service")
                closed.set()
                return
    except Exception as error:
        if shutting_down.is_set() or closing.is_set():
            return
        request_reconnect(language, f"{language} WebSocket failed: {error}")
    finally:
        closed.set()


def connect(ws, language, transcribe_source):
    if SPEECHMATICS:
        ws.connect("wss://global.rt.speechmatics.com/v2",
                   header=[f"Authorization: Bearer {KEY}"], timeout=10)
        request = {
            "message": "StartRecognition",
            "audio_format": {"type": "raw", "encoding": "pcm_s16le", "sample_rate": 24000},
            "transcription_config": {"language": speechmatics_code(SOURCE_LANGUAGE), "model": MODEL,
                                     "enable_partials": language == SOURCE_LANGUAGE},
        }
        if language != SOURCE_LANGUAGE:
            request["translation_config"] = {"target_languages": [speechmatics_code(language)],
                                             "enable_partials": True}
        ws.send(json.dumps(request))
        response = json.loads(ws.recv())
        if response.get("message") != "RecognitionStarted":
            raise RuntimeError(response.get("reason", "Speechmatics did not start recognition"))
        return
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
    ws.settimeout(10)


input_finished = threading.Event()


def run_session(column, code):
    retry_delay = 0.5
    while True:
        ws = websocket.WebSocket()
        closing, closed = threading.Event(), threading.Event()
        receiver = None
        sent_on_socket = 0
        reason = "audio input ended"
        try:
            with audio_ready:
                reconnect_reason.pop(column, None)
                session_states[column] = "connecting" if audio_high_water[column] == 0 else "reconnecting"
            publish_status("connecting", f"Opening {code} translation WebSocket")
            connect(ws, code, column == SOURCE_COLUMN)
            with audio_ready:
                cursor = audio_cursor[column]
                oldest = audio_input_frames - len(audio_queue)
                sent = audio_high_water[column]
                audio_cursor[column] = start = max(oldest, sent - 5)
                audio_dropped[column] += max(0, oldest - max(cursor, sent))
                replay = start < audio_high_water[column]
                provisional_text[column] = ""
                session_states[column] = "connected"
                last_output_received[column] = time.monotonic()
            receiver = threading.Thread(target=receive, args=(ws, column, code, closing, closed, start, replay),
                                        daemon=True)
            receiver.start()
            publish_status("connected", f"{code} translation WebSocket connected")
            next_send = time.monotonic()
            while True:
                with audio_ready:
                    audio_ready.wait_for(lambda: column in reconnect_reason or input_finished.is_set()
                                         or audio_cursor[column] < audio_input_frames)
                    if column in reconnect_reason:
                        reason = reconnect_reason[column]
                        break
                    cursor = audio_cursor[column]
                    if cursor == audio_input_frames:
                        break
                    oldest = audio_input_frames - len(audio_queue)
                    if cursor < oldest:
                        audio_dropped[column] += oldest - cursor
                        cursor = audio_cursor[column] = oldest
                    event = audio_queue[cursor - oldest]
                # Drain at up to twice realtime speed so delayed audio can catch up.
                time.sleep(max(0, next_send - time.monotonic()))
                if SPEECHMATICS:
                    ws.send_binary(event)
                else:
                    ws.send(event)
                sent_on_socket += 1
                next_send = time.monotonic() + 0.1
                with audio_ready:
                    audio_frames_sent[column] += 1
                    audio_replayed[column] += cursor < audio_high_water[column]
                    audio_cursor[column] = cursor + 1
                    audio_high_water[column] = max(audio_high_water[column], cursor + 1)
                retry_delay = 0.5
            if input_finished.is_set() and column not in reconnect_reason:
                closing.set()
                end = ({"message": "EndOfStream", "last_seq_no": sent_on_socket}
                       if SPEECHMATICS else {"type": "session.close"})
                ws.send(json.dumps(end))
                closed.wait(timeout=10)
        except Exception as error:
            reason = f"{column} WebSocket failed: {error}"
            request_reconnect(column, reason)
        finally:
            closing.set()
            set_session_state(column, "disconnected" if input_finished.is_set() else "reconnecting")
            close_transport(column, ws, reason)
            if receiver:
                receiver.join(timeout=1)
            publish_status("closing", f"Closed {column} WebSocket: {reason}")
        if input_finished.wait(retry_delay):
            return
        retry_delay = min(retry_delay * 2, 5)


def audio_frames():
    fd = sys.stdin.fileno()
    pending = bytearray()
    next_report = time.monotonic()
    while not output_broken.is_set():
        if time.monotonic() >= next_report:
            publish_status("metrics", "")
            next_report = time.monotonic() + 0.5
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


threads = [threading.Thread(target=run_session, args=spec, daemon=True)
           for spec in specs if spec[0] not in unsupported]
try:
    if unsupported:
        publish_status("error", "Unsupported Speechmatics language pairs for: " + ", ".join(sorted(unsupported)))
    for thread in threads:
        thread.start()
    # 4,800 PCM16 samples = 9,600 bytes = one 200 ms engine frame.
    for chunk in audio_frames():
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
        event = chunk if SPEECHMATICS else json.dumps({
            "type": "session.input_audio_buffer.append", "audio": base64.b64encode(chunk).decode()})
        with audio_ready:
            audio_queue.append(event)
            audio_input_frames += 1
            audio_ready.notify_all()
except KeyboardInterrupt:
    pass
finally:
    # session.close asks the service to flush buffered audio. Keep receiving
    # until each translation socket acknowledges session.closed; closing the
    # transports first can drop the last utterance (especially after a source
    # language handoff).
    shutting_down.set()
    with audio_ready:
        input_finished.set()
        audio_ready.notify_all()
    deadline = time.monotonic() + 15
    for thread in threads:
        if thread.ident is not None:
            thread.join(timeout=max(0, deadline - time.monotonic()))
