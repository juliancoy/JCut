#!/usr/bin/env python3
"""Paid live integration test for JTranslate's OpenAI translation backend."""

import hashlib
import json
import os
from pathlib import Path
import signal
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import urllib.request

SOURCE = Path(__file__).resolve().parents[1]
HELPER = SOURCE / "scripts" / "jtranslate_openai_realtime.py"
HINDI_URL = "https://tryscriptorium.com/static/demo/samples/hi.mp3"
HINDI_SHA256 = "b799a22cf0db34cc2b9ba1f2fc2cff3db2a5fd84f3b795a884d1c4d84b6db4f3"
SPANISH_URL = "https://tryscriptorium.com/static/demo/samples/es.mp3"
SPANISH_SHA256 = "d5e2b1c61662f3aa579578762b3b6f47bc51f323fd66cd64099046acba35b8b0"
FRAME_BYTES = 4_800 * 2
MAX_LIVE_UPDATE_GAP_SECONDS = 5.0


def skip(message):
    print(f"SKIP: {message}", file=sys.stderr)
    raise SystemExit(77)


def api_key():
    value = os.environ.get("OPENAI_API_KEY", "").strip()
    if value:
        return value
    root = Path(os.environ.get("XDG_CONFIG_HOME", Path.home() / ".config"))
    try:
        return (root / "JCut" / "jtranslate-openai-key").read_text(encoding="utf-8").strip()
    except OSError:
        return ""


def download_hindi(cache):
    path = cache / "common_voice_hi_sample.mp3"
    if not path.exists() or hashlib.sha256(path.read_bytes()).hexdigest() != HINDI_SHA256:
        with urllib.request.urlopen(HINDI_URL, timeout=30) as response:
            contents = response.read()
        if hashlib.sha256(contents).hexdigest() != HINDI_SHA256:
            raise RuntimeError("Hindi fixture checksum does not match its pinned CC0 sample")
        path.write_bytes(contents)
    return path


def download_spanish(cache):
    path = cache / "librivox_spanish_sample.mp3"
    if not path.exists() or hashlib.sha256(path.read_bytes()).hexdigest() != SPANISH_SHA256:
        with urllib.request.urlopen(SPANISH_URL, timeout=30) as response:
            contents = response.read()
        if hashlib.sha256(contents).hexdigest() != SPANISH_SHA256:
            raise RuntimeError("Spanish fixture checksum does not match its pinned public-domain sample")
        path.write_bytes(contents)
    return path


def pcm(audio, start, duration):
    command = ["ffmpeg", "-hide_banner", "-loglevel", "error"]
    if start:
        command += ["-ss", str(start)]
    command += ["-t", str(duration), "-i", str(audio), "-ar", "24000", "-ac", "1",
                "-f", "s16le", "-acodec", "pcm_s16le", "-"]
    return subprocess.check_output(command)


def stream_case(name, audio, languages, idle_boundaries=None):
    environment = os.environ.copy()
    environment["OPENAI_API_KEY"] = api_key()
    environment["JTRANSLATE_SOURCE_TRANSCRIPTION"] = "1"
    environment["JTRANSLATE_COLUMN_SPECS"] = ",".join(
        f"{column}:{language}"
        for column, language in zip(("english", "spanish", "chinese"), languages)
    )
    process = subprocess.Popen(
        [sys.executable, str(HELPER)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=subprocess.PIPE, env=environment, text=False,
    )
    messages = []
    parse_errors = []
    connected = threading.Event()
    columns = ("english", "spanish", "chinese")[:len(languages)]
    result_times = {column: [] for column in columns}
    last_visible_text = {column: "" for column in columns}
    audio_started = [None]

    def read_output():
        for raw in process.stdout:
            try:
                message = json.loads(raw)
                messages.append(message)
                if message.get("status") == "connected" and message.get("connected"):
                    connected.set()
                elif "status" not in message and audio_started[0] is not None:
                    for column in columns:
                        visible = message.get(column, "")
                        if visible and visible != last_visible_text[column]:
                            result_times[column].append(time.monotonic() - audio_started[0])
                            last_visible_text[column] = visible
            except Exception as error:
                parse_errors.append(f"{error}: {raw!r}")

    reader = threading.Thread(target=read_output, daemon=True)
    reader.start()
    boundaries = dict(idle_boundaries or [])
    try:
        if not connected.wait(timeout=20):
            raise AssertionError(f"{name}: realtime sessions did not connect")
        audio_started[0] = time.monotonic()
        for offset in range(0, len(audio), FRAME_BYTES):
            if offset in boundaries:
                os.kill(process.pid, signal.SIGUSR1)
                time.sleep(boundaries[offset])
            frame = audio[offset:offset + FRAME_BYTES]
            process.stdin.write(frame.ljust(FRAME_BYTES, b"\0"))
            process.stdin.flush()
            time.sleep(0.2)
        process.stdin.close()
        return_code = process.wait(timeout=20)
    except Exception:
        process.kill()
        raise
    reader.join(timeout=2)
    stderr = process.stderr.read().decode("utf-8", errors="replace")
    if return_code != 0 or parse_errors:
        raise AssertionError(f"{name}: helper failed ({return_code}): {stderr} {parse_errors}")
    failures = [item for item in messages if item.get("status") == "error"]
    if failures:
        raise AssertionError(f"{name}: backend error: {failures[-1].get('message')}")
    results = [item for item in messages if "status" not in item]
    if not results:
        raise AssertionError(f"{name}: backend returned no transcripts")
    latency = {}
    maximum_gap = {}
    for column in columns:
        times = result_times[column]
        latency[column] = times[0] if times else float("inf")
        gaps = [later - earlier for earlier, later in zip(times, times[1:])]
        maximum_gap[column] = max(gaps, default=0.0)
        if latency[column] > 4.0:
            raise AssertionError(f"{name}: first {column} update took {latency[column]:.3f}s")
        if maximum_gap[column] > MAX_LIVE_UPDATE_GAP_SECONDS:
            raise AssertionError(
                f"{name}: {column} transcript update gap reached {maximum_gap[column]:.3f}s")
    connections = [item for item in messages if item.get("status") == "connected"]
    if len(connections) != len(languages):
        raise AssertionError(f"{name}: expected one connection per language, got {len(connections)}")
    final = results[-1]
    values = dict(zip(languages, (final.get("english", ""), final.get("spanish", ""),
                                  final.get("chinese", ""))))
    print(json.dumps({"case": name, "languages": values,
                      "first_update_seconds": {key: round(value, 3) for key, value in latency.items()},
                      "maximum_update_gap_seconds": {
                          key: round(value, 3) for key, value in maximum_gap.items()}},
                     ensure_ascii=False, indent=2))
    return values


def require_any(label, text, alternatives):
    if not any(value.casefold() in text.casefold() for value in alternatives):
        raise AssertionError(f"{label}: expected one of {alternatives!r} in {text!r}")


def silence_flush_probe(audio):
    environment = os.environ.copy()
    environment["OPENAI_API_KEY"] = api_key()
    environment["JTRANSLATE_SOURCE_TRANSCRIPTION"] = "1"
    environment["JTRANSLATE_COLUMN_SPECS"] = "english:en"
    process = subprocess.Popen(
        [sys.executable, str(HELPER)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=subprocess.PIPE, env=environment, text=False,
    )
    messages = []

    def read_output():
        for raw in process.stdout:
            messages.append(json.loads(raw))

    reader = threading.Thread(target=read_output, daemon=True)
    reader.start()
    for offset in range(0, len(audio), FRAME_BYTES):
        process.stdin.write(audio[offset:offset + FRAME_BYTES].ljust(FRAME_BYTES, b"\0"))
        process.stdin.flush()
        time.sleep(0.2)

    def latest_text():
        results = [item for item in messages if "status" not in item]
        return results[-1].get("english", "") if results else ""

    time.sleep(0.5)
    no_audio_500ms = latest_text()
    time.sleep(0.5)
    no_audio_1s = latest_text()
    time.sleep(1.0)
    no_audio_2s = latest_text()
    time.sleep(3.0)
    no_audio_5s = latest_text()
    process.stdin.write(bytes(FRAME_BYTES))
    process.stdin.flush()
    time.sleep(2.0)
    one_keepalive = latest_text()
    process.stdin.write(bytes(FRAME_BYTES))
    process.stdin.flush()
    time.sleep(2.0)
    two_keepalives = latest_text()
    process.stdin.close()
    return_code = process.wait(timeout=20)
    reader.join(timeout=2)
    final_text = latest_text()
    stderr = process.stderr.read().decode("utf-8", errors="replace")
    if return_code != 0:
        raise AssertionError(f"silence flush probe failed ({return_code}): {stderr}")
    result = {"no_audio_500ms": no_audio_500ms, "no_audio_1s": no_audio_1s,
              "no_audio_2s": no_audio_2s, "no_audio_5s": no_audio_5s,
              "after_one_200ms_frame": one_keepalive,
              "after_two_200ms_frames": two_keepalives, "after_session_close": final_text}
    print(json.dumps({"case": "silence-final-word-probe", **result}, ensure_ascii=False, indent=2))
    return result


def main():
    if os.environ.get("JTRANSLATE_RUN_PAID_TEST") != "1":
        skip("set JTRANSLATE_RUN_PAID_TEST=1 to authorize paid OpenAI audio")
    if not api_key():
        skip("OpenAI key is not configured in the environment or JTranslate config")
    if not shutil.which("ffmpeg"):
        skip("ffmpeg is required")
    techunity = Path(os.environ.get(
        "JTRANSLATE_TECHUNITY_AUDIO",
        SOURCE.parent / "Organization" / "CodeCollective" / "audio" / "techunity.mp3",
    ))
    if not techunity.exists():
        skip(f"TechUnity audio not found: {techunity}")

    with tempfile.TemporaryDirectory(prefix="jtranslate-live-test-") as temporary:
        cache = Path(os.environ.get("JTRANSLATE_TEST_CACHE", temporary))
        cache.mkdir(parents=True, exist_ok=True)
        flush = silence_flush_probe(pcm(techunity, 55, 9))
        for stage, transcript in flush.items():
            require_any(f"Silence flush {stage}", transcript, ("front", "too loud"))
        tech = stream_case("techunity-natural-pauses", pcm(techunity, 55, 18), ("en", "es", "zh"))
        for language in ("en", "es", "zh"):
            if len(tech[language].strip()) < 12:
                raise AssertionError(f"TechUnity: missing {language} result: {tech[language]!r}")
        require_any("TechUnity English opening", tech["en"], ("water", "hydrated"))
        require_any("TechUnity English after pauses", tech["en"], ("hear me", "microphone stand"))
        require_any("TechUnity Spanish", tech["es"], ("agua", "micrófono"))
        require_any("TechUnity Chinese", tech["zh"], ("水", "麦克风"))

        hindi_path = download_hindi(cache)
        hindi = stream_case("common-voice-hindi", pcm(hindi_path, 0, 7), ("hi", "en", "es"))
        require_any("Hindi source", hindi["hi"], ("कल", "सात", "भूलना", "स्पेन"))
        require_any("Hindi to English", hindi["en"], ("tomorrow", "seven", "forget", "spain"))
        require_any("Hindi to Spanish", hindi["es"], ("mañana", "siete", "olvid", "españa"))

        spanish_path = download_spanish(cache)
        spanish = stream_case("spanish-back-to-english", pcm(spanish_path, 0, 12), ("en", "es", "zh"))
        require_any("Spanish source", spanish["es"], ("temas", "júpiter", "olvides", "palabras"))
        require_any("Spanish to English", spanish["en"], ("fear", "jupiter", "forget", "words", "wishes"))

        # A normal speech pause must not replace otherwise healthy sockets.
        # No bytes are written during the gap, matching production dead-air
        # suppression while exercising caption continuity across stop/start.
        english_turn = pcm(techunity, 55, 9)
        resumed_audio = english_turn + pcm(techunity, 64, 9)
        resumed = stream_case("english-silence-resume", resumed_audio, ("en", "es", "zh"),
                              ((len(english_turn), 1.2),))
        require_any("Resumed English before silence", resumed["en"], ("water", "hydrated"))
        require_any("Resumed English after silence", resumed["en"], ("microphone", "height adjustment"))
        require_any("Resumed Spanish before silence", resumed["es"], ("agua", "hidrat"))
        require_any("Resumed Spanish after silence", resumed["es"], ("micrófono", "altura"))
        require_any("Resumed Chinese before silence", resumed["zh"], ("水", "补充"))
        require_any("Resumed Chinese after silence", resumed["zh"], ("麦克风", "高度"))


if __name__ == "__main__":
    main()
