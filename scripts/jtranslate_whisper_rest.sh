#!/usr/bin/env bash
set -euo pipefail

audio="${1:-}"
endpoint="${JTRANSLATE_WHISPER_URL:-http://127.0.0.1:8094}"
translate_endpoint="${JTRANSLATE_TRANSLATE_URL:-http://127.0.0.1:8095}"
if [[ ! -f "${audio}" ]]; then
    echo "usage: $0 AUDIO.wav" >&2
    exit 2
fi
if ! curl --fail --silent --max-time 2 "${endpoint}/health" >/dev/null; then
    echo "Whisper REST service is unavailable: ${endpoint}" >&2
    exit 3
fi

response="$(curl --fail --silent --show-error --max-time 60 \
    -F "file=@${audio}" \
    -F "response_format=json" \
    -F "translate=false" \
    -F "audio_ctx=512" \
    "${endpoint}/inference")"

english="$(python3 -c 'import json,sys; print(json.load(sys.stdin).get("text", "").strip())' <<<"${response}")"
if [[ -z "${english}" ]]; then
    printf '{"english":"","spanish":"","chinese":""}\n'
    exit 0
fi

temporary="$(mktemp -d)"
trap 'rm -rf -- "${temporary}"' EXIT
curl --fail --silent --show-error --max-time 20 \
    --data-urlencode "q=${english}" -d source=en -d target=es -d format=text \
    "${translate_endpoint}/translate" >"${temporary}/spanish.json" &
spanish_pid=$!
curl --fail --silent --show-error --max-time 20 \
    --data-urlencode "q=${english}" -d source=en -d target=zh-Hans -d format=text \
    "${translate_endpoint}/translate" >"${temporary}/chinese.json" &
chinese_pid=$!
wait "${spanish_pid}" || true
wait "${chinese_pid}" || true

python3 - "${english}" "${temporary}/spanish.json" "${temporary}/chinese.json" <<'PY'
import json
import sys

def translation(path):
    try:
        with open(path, encoding="utf-8") as stream:
            return json.load(stream).get("translatedText", "").strip()
    except (OSError, ValueError):
        return ""

print(json.dumps({
    "english": sys.argv[1],
    "spanish": translation(sys.argv[2]),
    "chinese": translation(sys.argv[3]),
}, ensure_ascii=False))
PY
