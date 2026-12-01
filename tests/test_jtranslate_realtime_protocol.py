#!/usr/bin/env python3
"""No-cost protocol test for JTranslate's realtime helper."""

import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import threading
import time


SOURCE = Path(__file__).resolve().parents[1]
HELPER = SOURCE / "scripts" / "jtranslate_openai_realtime.py"
FRAME_BYTES = 9_600
FAKE_WEBSOCKET = r'''
import json
import queue

class WebSocket:
    def __init__(self):
        self.events = queue.Queue()
        self.frames = 0
        self.language = "en"

    def connect(self, _url, header=None):
        pass

    def send(self, payload):
        event = json.loads(payload)
        if event["type"] == "session.update":
            self.language = event["session"]["audio"]["output"]["language"]
            self.events.put(json.dumps({"type": "session.updated", "event_id": "updated"}))
        elif event["type"] == "session.input_audio_buffer.append":
            self.frames += 1
            if self.frames == 1:
                delta = {"type": "session.output_transcript.delta", "event_id": "out-1",
                         "delta": " Hello", "elapsed_ms": 200}
                self.events.put(json.dumps(delta))
                self.events.put(json.dumps(delta))
                self.events.put(json.dumps({"type": "session.input_transcript.delta",
                                            "event_id": "in-1", "delta": "Hello",
                                            "elapsed_ms": 200}))
            elif self.frames == 2:
                self.events.put(json.dumps({"type": "session.output_transcript.delta",
                                            "event_id": "out-2", "delta": " world",
                                            "elapsed_ms": 400}))
        elif event["type"] == "session.close":
            self.events.put(json.dumps({"type": "session.closed", "event_id": "closed"}))

    def recv(self):
        return self.events.get(timeout=5)

    def close(self):
        pass
'''


def environment(module_directory):
    value = os.environ.copy()
    value["OPENAI_API_KEY"] = "test-key"
    value["JTRANSLATE_COLUMN_SPECS"] = "english:en"
    value["PYTHONPATH"] = str(module_directory)
    return value


def wait_for(messages, predicate, timeout=2.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        for timestamp, message in list(messages):
            if predicate(message):
                return timestamp, message
        time.sleep(0.01)
    raise AssertionError(f"timed out waiting for helper output; received {messages!r}")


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

    process.stdin.close()
    return_code = process.wait(timeout=5)
    reader.join(timeout=1)
    stderr = process.stderr.read().decode(errors="replace")
    if return_code != 0 or stderr:
        raise AssertionError(f"helper shutdown failed ({return_code}): {stderr}")
    final_results = [message for _, message in messages if "status" not in message]
    if not final_results or final_results[-1].get("english", "").strip() != "Hello world":
        raise AssertionError(f"shutdown replaced the final transcript: {final_results[-1:]!r}")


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
    if return_code != 0:
        raise AssertionError(f"SIGINT shutdown returned {return_code}: {stderr}")
    if "Traceback" in stderr or "BrokenPipeError" in stderr:
        raise AssertionError(f"noisy shutdown: {stderr}")


def main():
    with tempfile.TemporaryDirectory(prefix="jtranslate-protocol-") as temporary:
        module_directory = Path(temporary)
        (module_directory / "websocket.py").write_text(FAKE_WEBSOCKET, encoding="utf-8")
        streaming_test(module_directory)
        broken_pipe_shutdown_test(module_directory)


if __name__ == "__main__":
    main()
