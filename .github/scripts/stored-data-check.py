#!/usr/bin/env python3
"""Checks how a finished NotePass program deals with data stored in it.

NotePass keeps its encrypted note at the end of its own executable. This
script checks, with the program that will be published, that
  - the untouched program recognises itself as empty,
  - it still starts after data was added (on macOS this proves that the code
    signature allows it), and
  - a damaged or cut-off note is never mistaken for an empty notepad.

Usage: stored-data-check.py <program> <work-dir>
"""
import os
import shutil
import struct
import subprocess
import sys

program, work = sys.argv[1], sys.argv[2]
os.makedirs(work, exist_ok=True)
with open(program, "rb") as f:
    original = f.read()

# A payload with a valid header (see src/vault.h) and random content.
size = 4096
payload = (b"NotePass" + struct.pack("<HBBIII", 1, 1, 1, 256 * 1024, 3, 1)
           + os.urandom(32 + 24) + struct.pack("<Q", size) + os.urandom(size + 16))
trailer = struct.pack("<Q", len(payload)) + b"NotePass~Data~v1"


def run(data, argument):
    copy = os.path.join(work, os.path.basename(program))
    if os.path.exists(copy):
        os.remove(copy)
    with open(copy, "wb") as f:
        f.write(data)
    shutil.copymode(program, copy)
    result = subprocess.run([copy, argument], capture_output=True, timeout=120)
    if result.returncode != 0:
        print(result.stderr.decode(errors="replace"))
        sys.exit(f"FAILED: {argument} ended with exit code {result.returncode}")
    return result.stdout.decode(errors="replace").strip()


print(run(original + payload + trailer, "--version"))
failed = False
for name, data, expected in [
    ("untouched program", original, "empty"),
    ("with a note", original + payload + trailer, "note"),
    ("trailer damaged", original + payload + trailer[:-1] + b"?", "note"),
    ("trailer missing", original + payload, "note"),
    ("note cut off", original + payload[:2000], "damaged"),
    ("note cut off after 10 bytes", original + payload[:10], "damaged"),
]:
    status = run(data, "--storage-status")
    print(f"{'ok' if status == expected else 'FAILED'}: {name}: {status} (expected {expected})")
    failed |= status != expected
sys.exit(1 if failed else 0)
