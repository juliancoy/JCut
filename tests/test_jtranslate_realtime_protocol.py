#!/usr/bin/env python3
"""No-cost protocol test for JTranslate's realtime helper."""

import json
import os
from pathlib import Path
import http.server
import signal
import socketserver
import subprocess
import sys
import tempfile
import threading
import time


SOURCE = Path(__file__).resolve().parents[1]
HELPER = SOURCE / "scripts" / "jtranslate_openai_realtime.py"
FRAME_BYTES = 9_600
FAKE_WEBSOCKET = r'''
import base64
import json
import os
import queue
import threading
import time

SOURCE_LANGUAGE = os.environ.get("FAKE_SOURCE_LANGUAGE", "zh")
dropped = False

class WebSocketTimeoutException(Exception):
    pass

class WebSocket:
    def __init__(self):
        self.events = queue.Queue()
        self.frames = 0
        self.language = "en"

    def connect(self, _url, header=None, timeout=None):
        self.speechmatics = "speechmatics.com" in _url
        if self.speechmatics:
            assert header == ["Authorization: Bearer speechmatics-test-key"]

    def settimeout(self, timeout):
        assert timeout == 10

    def send(self, payload):
        global dropped
        event = json.loads(payload)
        if self.speechmatics:
            if event["message"] == "StartRecognition":
                config = event["transcription_config"]
                assert config["language"] == "es"
                assert config["model"] == os.environ["JTRANSLATE_REALTIME_MODEL"]
                self.language = event.get("translation_config", {}).get("target_languages", ["es"])[0]
                self.events.put(json.dumps({"message": "RecognitionStarted"}))
            else:
                assert event == {"message": "EndOfStream", "last_seq_no": 1}
                self.events.put(json.dumps({"message": "EndOfTranscript"}))
            return
        if event["type"] == "session.update":
            audio = event["session"]["audio"]
            self.language = audio["output"]["language"]
            if self.language == "es" and dropped:
                time.sleep(0.4)
            if os.environ.get("FAKE_SOURCE_LANGUAGE") == "es":
                expected = ({"model": "gpt-realtime-whisper"} if self.language == "en"
                            and os.environ.get("JTRANSLATE_SOURCE_TRANSCRIPTION") == "1" else None)
                assert audio["input"]["transcription"] == expected
            self.events.put(json.dumps({"type": "session.updated", "event_id": "updated"}))
        elif event["type"] == "session.input_audio_buffer.append":
            self.frames += 1
            if os.environ.get("FAKE_DROP_DURING_SILENCE"):
                assert base64.b64decode(event["audio"])[0] == self.frames
            if self.frames == 1:
                output = " Hola" if self.language == "es" else " Hello"
                delta = {"type": "session.output_transcript.delta", "event_id": "out-1",
                         "delta": output, "elapsed_ms": 200}
                self.events.put(json.dumps(delta))
                self.events.put(json.dumps(delta))
                self.events.put(json.dumps({"type": "session.input_transcript.delta",
                                            "event_id": "in-1",
                                            "delta": "Hola" if SOURCE_LANGUAGE == "es" else "你好",
                                            "elapsed_ms": 200}))
            elif self.frames == 2:
                output = " mundo" if self.language == "es" else " world"
                self.events.put(json.dumps({"type": "session.output_transcript.delta",
                                            "event_id": "out-2", "delta": output,
                                            "elapsed_ms": 400}))
                self.events.put(json.dumps({"type": "session.input_transcript.delta",
                                            "event_id": "in-2",
                                            "delta": " mundo" if SOURCE_LANGUAGE == "es" else " 世界",
                                            "elapsed_ms": 400}))
                if not dropped and os.environ.get("FAKE_DROP_DURING_SILENCE") and self.language == "es":
                    dropped = True
                    threading.Timer(0.2, self.events.put, args=("",)).start()
            elif self.frames == 3:
                self.events.put(json.dumps({"type": "session.input_transcript.delta",
                                            "event_id": "in-3", "delta": " 再见，祝你今天愉快",
                                            "elapsed_ms": 600}))
            elif self.frames == 4:
                self.events.put(json.dumps({"type": "session.output_transcript.delta",
                                            "event_id": "out-4", "delta": " again",
                                            "elapsed_ms": 600}))
        elif event["type"] == "session.close":
            if self.frames == 4:
                self.events.put(json.dumps({"type": "session.output_transcript.delta",
                                            "event_id": "out-final", "delta": ".",
                                            "elapsed_ms": 800}))
            self.events.put(json.dumps({"type": "session.closed", "event_id": "closed"}))

    def recv(self):
        try:
            return self.events.get(timeout=5)
        except queue.Empty:
            raise WebSocketTimeoutException

    def send_binary(self, pcm):
        assert self.speechmatics and pcm == bytes([4]) * 9600
        if self.language == "es":
            event = {"message": "AddTranscript", "metadata": {"transcript": "Hola", "end_time": 0.2}}
        else:
            event = {"message": "AddPartialTranslation", "language": "en",
                     "results": [{"content": "Hello there", "end_time": 0.2}]}
            self.events.put(json.dumps(event))
            event = {"message": "AddTranslation", "language": "en",
                     "results": [{"content": "Hello", "end_time": 0.2}]}
        self.events.put(json.dumps(event))

    def close(self, timeout=1):
        self.events.put("")
'''


def environment(module_directory, specs="english:zh", stall_seconds=None,
                source_language=None, translate_url=None, transcribe_source=True):
    value = os.environ.copy()
    value["OPENAI_API_KEY"] = "test-key"
    value["JTRANSLATE_COLUMN_SPECS"] = specs
    value.pop("JTRANSLATE_REALTIME_MODEL", None)
    value.pop("JTRANSLATE_SOURCE_TRANSCRIPTION", None)
    if transcribe_source:
        value["JTRANSLATE_SOURCE_TRANSCRIPTION"] = "1"
    value["PYTHONPATH"] = str(module_directory)
    if stall_seconds is not None:
        value["JTRANSLATE_TARGET_STALL_SECONDS"] = str(stall_seconds)
    if source_language is not None:
        value["FAKE_SOURCE_LANGUAGE"] = source_language
    if translate_url is not None:
        value["JTRANSLATE_TRANSLATE_URL"] = translate_url
    return value


def wait_for(messages, predicate, timeout=2.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        for timestamp, message in list(messages):
            if predicate(message):
                return timestamp, message
        time.sleep(0.01)
    raise AssertionError(f"timed out waiting for helper output; received {messages!r}")


def require_logged_shutdown(label, return_code, stderr, sockets):
    if return_code != 0 or "Traceback" in stderr or "BrokenPipeError" in stderr:
        raise AssertionError(f"{label} shutdown failed ({return_code}): {stderr}")
    closes = [line for line in stderr.splitlines()
              if line.startswith("JTranslate realtime: closing ")]
    if len(closes) != sockets:
        raise AssertionError(f"{label} logged {len(closes)} of {sockets} socket closes: {stderr}")


class SpanishDetector(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        payload = b'[{"language":"es","confidence":1.0}]'
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def log_message(self, _format, *_args):
        pass


def streaming_test(module_directory):
    process = subprocess.Popen(
        [sys.executable, str(HELPER)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=subprocess.PIPE, env=environment(module_directory), text=False,
    )
    messages = []

    def read_output():
        for raw in process.stdout:
            messages.append((time.monotonic(), json.loads(raw)))

    reader = threading.Thread(target=read_output, daemon=True)
    reader.start()
    wait_for(messages, lambda item: item.get("status") == "connected")

    first_sent = time.monotonic()
    process.stdin.write(bytes([1]) * FRAME_BYTES)
    process.stdin.flush()
    first_received, _ = wait_for(
        messages, lambda item: item.get("english", "").strip() == "Hello")
    if first_received - first_sent > 1.0:
        raise AssertionError(f"first transcript delta took {first_received - first_sent:.3f}s")

    os.kill(process.pid, signal.SIGUSR1)
    time.sleep(0.25)
    second_sent = time.monotonic()
    process.stdin.write(bytes([2]) * FRAME_BYTES)
    process.stdin.flush()
    second_received, final = wait_for(
        messages, lambda item: item.get("english", "").strip() == "Hello world")
    if second_received - second_sent > 1.0:
        raise AssertionError(f"resumed transcript delta took {second_received - second_sent:.3f}s")
    if final["english"].strip() != "Hello world":
        raise AssertionError(f"append-only assembly duplicated text: {final['english']!r}")
    if final["_diagnostics"]["output_events"]["english"] != 2:
        raise AssertionError("duplicate event_id was not suppressed")
    diagnostics = final["_diagnostics"]
    if diagnostics["audio_frames_sent"]["english"] != diagnostics["audio_input_frames"]:
        raise AssertionError(f"audio fan-out lost a frame: {diagnostics!r}")

    time.sleep(1.05)
    process.stdin.write(bytes([3]) * FRAME_BYTES)
    process.stdin.flush()
    _, fallback = wait_for(
        messages, lambda item: item.get("english", "").strip() == "Hello world 再见，祝你今天愉快")
    if fallback["_diagnostics"].get("source_fallback") != ["english"]:
        raise AssertionError(f"stale target did not enter source fallback: {fallback!r}")

    process.stdin.write(bytes([4]) * FRAME_BYTES)
    process.stdin.flush()
    _, resumed = wait_for(messages, lambda item:
        item.get("english", "").strip() == "Hello world again" and
        not item.get("_diagnostics", {}).get("source_fallback"))
    if resumed["english"].strip() != "Hello world again":
        raise AssertionError(f"resumed target duplicated fallback text: {resumed!r}")

    process.stdin.close()
    return_code = process.wait(timeout=5)
    reader.join(timeout=1)
    stderr = process.stderr.read().decode(errors="replace")
    require_logged_shutdown("streaming", return_code, stderr, 1)
    final_results = [message for _, message in messages if "status" not in message]
    if not final_results or final_results[-1].get("english", "").strip() != "Hello world again.":
        raise AssertionError(f"shutdown lost the final delta: {final_results[-1:]!r}")


def broken_pipe_shutdown_test(module_directory):
    process = subprocess.Popen(
        [sys.executable, str(HELPER)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=subprocess.PIPE, env=environment(module_directory), text=False,
    )
    deadline = time.monotonic() + 2
    while time.monotonic() < deadline:
        message = json.loads(process.stdout.readline())
        if message.get("status") == "connected":
            break
    else:
        raise AssertionError("helper did not connect")
    process.stdout.close()
    os.kill(process.pid, signal.SIGINT)
    return_code = process.wait(timeout=5)
    stderr = process.stderr.read().decode(errors="replace")
    require_logged_shutdown("SIGINT", return_code, stderr, 1)


def recovery_during_idle_test(module_directory, remote_close=False):
    env = environment(module_directory, specs="english:en,spanish:zh", stall_seconds=0.5)
    expected = "Stalled translation output: english"
    if remote_close:
        env["JTRANSLATE_COLUMN_SPECS"] = "english:en,spanish:es"
        env["FAKE_DROP_DURING_SILENCE"] = "1"
        expected = "spanish WebSocket failed"
    process = subprocess.Popen(
        [sys.executable, str(HELPER)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        env=env, text=False,
    )
    messages = []

    def read_output():
        for raw in process.stdout:
            messages.append((time.monotonic(), json.loads(raw)))

    reader = threading.Thread(target=read_output, daemon=True)
    reader.start()
    wait_for(messages, lambda item: item.get("status") == "connected")
    process.stdin.write(bytes([1]) * FRAME_BYTES)
    process.stdin.write(bytes([2]) * FRAME_BYTES)
    process.stdin.flush()
    wait_for(messages, lambda item: item.get("english") == "Hello world")
    if not remote_close:
        time.sleep(0.6)
        process.stdin.write(bytes([3]) * FRAME_BYTES)
        process.stdin.flush()
    # Keep stdin open without sending another frame. Recovery should replay
    # only the affected socket, while the healthy socket keeps its connection.
    try:
        wait_for(messages, lambda item:
            item.get("status") == "closing" and expected in item.get("message", ""))
        affected, healthy = ("spanish", "english") if remote_close else ("english", "spanish")
        if remote_close:
            process.stdin.write(bytes([3]) * FRAME_BYTES + bytes([4]) * FRAME_BYTES)
            process.stdin.flush()
            wait_for(messages, lambda item: (
                item.get("_diagnostics", {}).get("audio_frames_queued", {}).get(affected, 0) >= 2
                and item.get("_diagnostics", {}).get("audio_frames_sent", {}).get(healthy, 0) == 4))
        _, replay = wait_for(messages, lambda item:
            item.get("_diagnostics", {}).get("audio_frames_replayed", {}).get(affected, 0) >= 2)
        assert replay["_diagnostics"]["audio_frames_replayed"][healthy] == 0
        if remote_close:
            wait_for(messages, lambda item:
                     item.get("_diagnostics", {}).get("audio_frames_sent", {}).get(affected, 0) == 6)
        process.stdin.close()
        return_code = process.wait(timeout=5)
    finally:
        process.stdin.close()
        if process.poll() is None:
            process.kill()
            process.wait(timeout=5)
    reader.join(timeout=1)
    stderr = process.stderr.read().decode(errors="replace")
    require_logged_shutdown(expected, return_code, stderr, 3)
    if remote_close:
        assert [item["spanish"] for _, item in messages if "spanish" in item][-1] == "Hola mundo again."


def resumed_speech_grace_test(module_directory):
    process = subprocess.Popen(
        [sys.executable, str(HELPER)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        env=environment(module_directory, specs="english:en,spanish:zh", stall_seconds=0.5), text=False,
    )
    messages = []

    def read_output():
        for raw in process.stdout:
            messages.append((time.monotonic(), json.loads(raw)))

    reader = threading.Thread(target=read_output, daemon=True)
    reader.start()
    wait_for(messages, lambda item: item.get("status") == "connected")
    process.stdin.write(bytes([1]) * FRAME_BYTES)
    process.stdin.write(bytes([2]) * FRAME_BYTES)
    process.stdin.flush()
    wait_for(messages, lambda item: item.get("english", "").strip() == "Hello world")
    os.kill(process.pid, signal.SIGUSR1)
    time.sleep(0.6)
    process.stdin.write(bytes([3]) * FRAME_BYTES)
    process.stdin.flush()
    time.sleep(0.2)
    errors = [item for _, item in messages if item.get("status") == "error"]
    if errors:
        raise AssertionError(f"speech resumption inherited stale pause time: {errors!r}")
    process.stdin.close()
    return_code = process.wait(timeout=5)
    reader.join(timeout=1)
    stderr = process.stderr.read().decode(errors="replace")
    require_logged_shutdown("speech-resume grace", return_code, stderr, 2)


def spanish_to_english_test(module_directory, transcribe_source):
    with socketserver.TCPServer(("127.0.0.1", 0), SpanishDetector) as detector:
        detector_thread = threading.Thread(target=detector.serve_forever, daemon=True)
        detector_thread.start()
        translate_url = f"http://127.0.0.1:{detector.server_address[1]}"
        process = subprocess.Popen(
            [sys.executable, str(HELPER)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            env=environment(module_directory, specs="english:en,spanish:es",
                            source_language="es", translate_url=translate_url,
                            transcribe_source=transcribe_source), text=False,
        )
        messages = []

        def read_output():
            for raw in process.stdout:
                messages.append((time.monotonic(), json.loads(raw)))

        reader = threading.Thread(target=read_output, daemon=True)
        reader.start()
        wait_for(messages, lambda item: item.get("status") == "connected")
        process.stdin.write(bytes([1]) * FRAME_BYTES)
        process.stdin.write(bytes([2]) * FRAME_BYTES)
        process.stdin.flush()
        _, result = wait_for(messages, lambda item:
            item.get("_diagnostics", {}).get("source_language") == ("es" if transcribe_source else None) and
            item.get("english", "").strip() == "Hello world" and
            item.get("spanish", "").strip() == "Hola mundo")
        if result["english"].strip() != "Hello world":
            raise AssertionError(f"Spanish source was not translated to English: {result!r}")
        diagnostics = result["_diagnostics"]
        if not transcribe_source and (diagnostics["source_events"] or diagnostics["source_fallback"]):
            raise AssertionError(f"unexpected source transcription: {diagnostics!r}")
        sent = diagnostics["audio_frames_sent"]
        if sent["english"] != sent["spanish"] or sent["english"] != diagnostics["audio_input_frames"]:
            raise AssertionError(f"language sockets did not receive identical frame counts: {diagnostics!r}")
        process.stdin.close()
        return_code = process.wait(timeout=5)
        reader.join(timeout=1)
        stderr = process.stderr.read().decode(errors="replace")
        detector.shutdown()
        detector_thread.join(timeout=1)
        require_logged_shutdown("Spanish round-trip", return_code, stderr, 2)


def speechmatics_test(module_directory, model):
    env = environment(module_directory, specs="english:en,spanish:es,chinese:zh", transcribe_source=False)
    env.update(JTRANSLATE_REALTIME_MODEL=model, JTRANSLATE_REALTIME_INPUT_LANGUAGE="es",
               SPEECHMATICS_API_KEY="speechmatics-test-key")
    result = subprocess.run([sys.executable, str(HELPER)], env=env, input=bytes([4]) * FRAME_BYTES,
                            capture_output=True, timeout=10)
    require_logged_shutdown(model, result.returncode, result.stderr.decode(), 2)
    messages = [json.loads(line) for line in result.stdout.splitlines()]
    captions = [item for item in messages if "english" in item]
    assert any(item["english"] == "Hello there" for item in captions), messages
    assert (captions[-1]["english"], captions[-1]["spanish"]) == ("Hello", "Hola"), messages
    assert any(item.get("sessions", {}).get("chinese") == "unsupported pair" for item in messages)


def main():
    with tempfile.TemporaryDirectory(prefix="jtranslate-protocol-") as temporary:
        module_directory = Path(temporary)
        (module_directory / "websocket.py").write_text(FAKE_WEBSOCKET, encoding="utf-8")
        streaming_test(module_directory)
        spanish_to_english_test(module_directory, transcribe_source=False)
        spanish_to_english_test(module_directory, transcribe_source=True)
        resumed_speech_grace_test(module_directory)
        recovery_during_idle_test(module_directory)
        recovery_during_idle_test(module_directory, remote_close=True)
        broken_pipe_shutdown_test(module_directory)
        for model in ("standard", "enhanced"):
            speechmatics_test(module_directory, model)


if __name__ == "__main__":
    main()
