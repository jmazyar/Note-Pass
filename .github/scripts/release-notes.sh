#!/usr/bin/env bash
# Writes the release notes (Markdown) for a NotePass release to stdout.
# Usage: release-notes.sh <tag> <owner/repo> <dist-dir>
set -euo pipefail
tag="$1"; repo="$2"; dist="$3"
base="https://github.com/$repo/releases/download/$tag"

row() {  # file label
  if [ -f "$dist/$1" ]; then
    echo "| $2 | [\`$1\`]($base/$1) | $(du -h "$dist/$1" | cut -f1) |"
  fi
}

cat <<NOTES
## Downloads

| Platform | File | Size |
|---|---|---|
$(row notepass-windows-x64.exe "Windows 10/11 (64-bit)")
$(row notepass-windows-x86.exe "Windows 10/11 (32-bit)")
$(row notepass-windows-arm64.exe "Windows 11 (ARM64)")
$(row notepass-macos-universal.zip "macOS 11+ (Apple Silicon and Intel)")
$(row notepass-linux-x64.tar.gz "Linux (x64)")
$(row notepass-linux-arm64.tar.gz "Linux (ARM64)")

NotePass is a single program file. Your notes and settings are stored, encrypted, inside it. Keep a copy of the file somewhere safe as a backup.

**Already using NotePass?** Open it, unlock it, and accept the update offer, or use *Settings → Check for updates*. Your note is carried over into the new version.

The files are not signed by Microsoft or Apple. On Windows, SmartScreen may show *More info → Run anyway* the first time. On macOS, move NotePass.app to Applications, then right-click it and choose *Open* the first time.

## SHA-256 checksums

\`\`\`
$(cat "$dist/SHA256SUMS.txt")
\`\`\`
NOTES
