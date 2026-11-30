#!/usr/bin/env bash
set -euo pipefail

audio="${1:-}"
endpoint="${JTRANSLATE_WHISPER_URL:-http://127.0.0.1:8094}"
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
    -F "translate=true" \
    "${endpoint}/inference")"

python3 -c 'import json,sys; print(json.load(sys.stdin).get("text", "").strip())' <<<"${response}"
