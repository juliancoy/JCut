#!/usr/bin/env python3
"""Paid live integration test for JTranslate's OpenAI translation backend."""

import hashlib
import json
import os
from pathlib import Path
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
FRAME_BYTES = 4_800 * 2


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


def pcm(audio, start, duration):
    command = ["ffmpeg", "-hide_banner", "-loglevel", "error"]
    if start:
        command += ["-ss", str(start)]
    command += ["-t", str(duration), "-i", str(audio), "-ar", "24000", "-ac", "1",
                "-f", "s16le", "-acodec", "pcm_s16le", "-"]
    return subprocess.check_output(command)


def silence(seconds):
    return bytes(round(seconds * 24_000) * 2)


def stream_case(name, audio, languages):
    environment = os.environ.copy()
    environment["OPENAI_API_KEY"] = api_key()
    environment["JTRANSLATE_LANGUAGES"] = ",".join(languages)
    process = subprocess.Popen(
        [sys.executable, str(HELPER)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=subprocess.PIPE, env=environment, text=False,
    )
    messages = []
    parse_errors = []

    def read_output():
        for raw in process.stdout:
            try:
                messages.append(json.loads(raw))
            except Exception as error:
                parse_errors.append(f"{error}: {raw!r}")

    reader = threading.Thread(target=read_output, daemon=True)
    reader.start()
    payload = bytes(FRAME_BYTES * 5) + audio + bytes(FRAME_BYTES * 10)
    try:
        for offset in range(0, len(payload), FRAME_BYTES):
            frame = payload[offset:offset + FRAME_BYTES]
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
    final = results[-1]
    values = dict(zip(languages, (final.get("english", ""), final.get("spanish", ""),
                                  final.get("chinese", ""))))
    print(json.dumps({"case": name, "languages": values}, ensure_ascii=False, indent=2))
    return values


def require_any(label, text, alternatives):
    if not any(value.casefold() in text.casefold() for value in alternatives):
        raise AssertionError(f"{label}: expected one of {alternatives!r} in {text!r}")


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

        # One uninterrupted connection must survive a source-language change.
        # The explicit pause resembles a speaker handoff and exercises the
        # production segment-boundary and per-segment language detection path.
        mixed_audio = pcm(techunity, 55, 9) + silence(1.2) + pcm(hindi_path, 0, 18)
        mixed = stream_case("english-to-hindi-handoff", mixed_audio, ("en", "hi", "es"))
        require_any("Mixed English before switch", mixed["en"], ("water", "hydrated"))
        require_any("Mixed English after switch", mixed["en"], ("tomorrow", "seven", "forget"))
        require_any("Mixed Hindi before switch", mixed["hi"], ("पानी", "हाइड्रेट"))
        require_any("Mixed Hindi after switch", mixed["hi"], ("कल", "सात", "भूलना"))
        require_any("Mixed Spanish before switch", mixed["es"], ("agua", "hidrat"))
        require_any("Mixed Spanish after switch", mixed["es"], ("mañana", "siete", "olvid"))


if __name__ == "__main__":
    main()
