#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 1 || ! -f "$1" ]]; then
    echo "usage: $0 AUDIO.wav" >&2
    exit 2
fi

image="ghcr.io/jim60105/whisperx:large-v3-tl-77e20c4"
audio_path="$(realpath "$1")"
audio_dir="$(dirname "${audio_path}")"
audio_name="$(basename "${audio_path}")"
output_dir="$(mktemp -d)"
cleanup() { rm -rf "${output_dir}"; }
trap cleanup EXIT

docker image inspect "${image}" >/dev/null 2>&1 || {
    echo "Required local image is missing: ${image}" >&2
    exit 3
}

if ! docker run --rm --gpus all \
    --user "$(id -u):$(id -g)" \
    --entrypoint whisperx \
    -e HOME=/tmp \
    -e MPLCONFIGDIR=/tmp/matplotlib \
    -e XDG_CACHE_HOME=/.cache \
    -e HF_HOME=/.cache/huggingface \
    -e TORCH_HOME=/.cache/torch \
    -v "${audio_dir}:/media:ro" \
    -v "${output_dir}:/output" \
    -v "/mnt/Cancer/JCut_runtime_cache/huggingface:/.cache/huggingface" \
    -v "/mnt/Cancer/JCut_runtime_cache/torch:/.cache/torch" \
    "${image}" \
    "/media/${audio_name}" \
    --model large-v3 \
    --device cuda \
    --compute_type float16 \
    --batch_size 4 \
    --task translate \
    --no_align \
    --output_dir /output \
    --output_format txt \
    --verbose False \
    > /dev/null 2>"${output_dir}/whisperx.log"; then
    cat "${output_dir}/whisperx.log" >&2
    exit 4
fi

result="${output_dir}/${audio_name%.*}.txt"
[[ -f "${result}" ]] && tr '\n' ' ' < "${result}" | sed 's/[[:space:]]*$//'
