#!/usr/bin/env python3
"""Pinned native renderer with larger tiles for long stereo phone recordings."""
import hashlib
import os
import sys
from pathlib import Path

binary = Path(__file__).resolve().parents[2]/'build/jcut_speech_restore'
expected = '33da5decfd2e2bf62437fdcab66852d3f7ccf0173147f768a176a93a1bc57e90'
with binary.open('rb') as stream:
    if hashlib.file_digest(stream, 'sha256').hexdigest() != expected:
        raise SystemExit('Native binary changed; verify tile parity before updating the pinned launcher')
os.execv(binary, [str(binary), '--tile-frames', '512', *sys.argv[1:]])
