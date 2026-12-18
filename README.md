# <img src="assets/notepass.png" width="32" alt=""> NotePass

NotePass is a password-protected notepad in a single file, created by Javad Mazyar. Your notes and settings are encrypted and stored **inside the program itself**.

[![Latest release](https://img.shields.io/github/v/release/jmazyar/Note-Pass?label=latest%20release&logo=github&sort=semver)](https://github.com/jmazyar/Note-Pass/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/jmazyar/Note-Pass/total?logo=github)](https://github.com/jmazyar/Note-Pass/releases)
[![Built with C++20](https://img.shields.io/badge/built%20with-C%2B%2B20-00599C?logo=cplusplus&logoColor=white)](https://isocpp.org)
[![Built with FLTK](https://img.shields.io/badge/built%20with-FLTK-2379F4)](https://www.fltk.org)

<p align="center">
  <a href="#download"><img alt="Download the latest version" height="50" src="https://img.shields.io/badge/%E2%AC%87%20Download%20the%20latest%20version-16A34A?style=for-the-badge&logo=github&logoColor=white"></a>
</p>

![NotePass editor with a sample note](assets/screenshot.png)

## Contents

- [Features](#features)
- [Download](#download)
- [Getting started](#getting-started)
- [Keyboard shortcuts](#keyboard-shortcuts)
- [Security](#security)
- [How the note is stored](#how-the-note-is-stored)
- [Updates](#updates)
- [Frequently asked questions](#frequently-asked-questions)
- [Building from source](#building-from-source)
- [Making a release](#making-a-release)
- [Project layout](#project-layout)
- [Credits](#credits)

## Features

- **One file, nothing else.** No installer, no settings folder, no registry entries, no temporary files left behind. Copy the file to a USB stick and take it with you.
- **Strong encryption.** Argon2id (256 MiB, 3 passes) turns your password into a key. XChaCha20-Poly1305 encrypts and authenticates everything: the note *and* the settings.
- **Safe saving.** Every save writes a complete new copy of the program, checks it, and then swaps it in with an atomic rename. If the power fails halfway, the old file is still intact.
- **Self-update.** With one click, NotePass looks for a new version on GitHub, verifies the download's checksum, and moves your encrypted note into the new version.
- **Small and fast.** Written in C++20 with [FLTK](https://www.fltk.org). The program is under 1 MB and starts at once.
- Light and dark themes, seven color styles, a choice of fonts and text size, word wrap, keep on top, undo and redo, unsaved-changes warning.

## Download

Download the file for your computer from the [latest release](https://github.com/jmazyar/Note-Pass/releases/latest):

| Platform | File |
| --- | --- |
| Windows 10 and 11 | [x64](https://github.com/jmazyar/Note-Pass/releases/latest/download/notepass-windows-x64.exe), [x86 (32-bit)](https://github.com/jmazyar/Note-Pass/releases/latest/download/notepass-windows-x86.exe), or [ARM64](https://github.com/jmazyar/Note-Pass/releases/latest/download/notepass-windows-arm64.exe) |
| Linux | [x64](https://github.com/jmazyar/Note-Pass/releases/latest/download/notepass-linux-x64.tar.gz) or [ARM64](https://github.com/jmazyar/Note-Pass/releases/latest/download/notepass-linux-arm64.tar.gz) |
| macOS 11 and later | [Universal](https://github.com/jmazyar/Note-Pass/releases/latest/download/notepass-macos-universal.zip) |

Not sure which one? Most Windows and Linux computers need **x64**. The checksums are in [SHA256SUMS.txt](https://github.com/jmazyar/Note-Pass/releases/latest/download/SHA256SUMS.txt).

Put the file in a folder you can write to, then open it. The files are not signed by Microsoft or Apple:

- **Windows:** if SmartScreen warns, choose **More info**, then **Run anyway**.
- **macOS:** unzip it and move `NotePass.app` out of *Downloads* first (for example to *Applications*), otherwise it cannot save. The first time, Control-click it and choose **Open**. If macOS says the app "is damaged", run `xattr -dr com.apple.quarantine /Applications/NotePass.app` once in Terminal.
- **Linux:** extract the archive and run `./notepass`. It needs glibc 2.35 or newer (Ubuntu 22.04, Debian 12, Fedora 36, and later) and the Pango and Cairo libraries, which practically every Linux desktop has.

On macOS your note is stored inside the app, so copy the whole `NotePass.app` to back it up.

## Getting started

1. **Put the file where you can write to it**, for example in *Documents* or on a USB stick. NotePass saves into its own file, so it cannot live in a read-only place such as *Program Files*.
2. **Rename it if you like.** `Bank.exe` and `Travel.exe` can be two separate notepads with different passwords.
3. **Start it and choose a password** (at least 8 characters). Tick **Show password** to see what you type. There is no way to recover a forgotten password.
4. **Write, then press Ctrl+S.** The status bar shows when the note was last saved. Closing with unsaved changes asks whether to save.
5. **Back up the file now and then.** The file *is* your data: copying it copies the encrypted note. Do not save a fresh download over it: that would replace your note with an empty notepad. Use the built-in update instead.

## Keyboard shortcuts

| Keys | Action |
|---|---|
| Ctrl+S | Save |
| Ctrl+Z | Undo |
| Ctrl+Y or Ctrl+Shift+Z | Redo |
| Ctrl+A | Select all |
| Ctrl+X / Ctrl+C / Ctrl+V | Cut / copy / paste |
| Ctrl++ / Ctrl+- | Larger / smaller text |
| Ctrl+0 | Reset text size |
| Esc | Close a dialog |

On macOS, use Cmd instead of Ctrl. The shortcuts are also listed in *Settings*.

## Security

| | |
|---|---|
| Key derivation | Argon2id: 256 MiB memory, 3 passes, 32-byte random salt (new salt whenever the password changes) |
| Encryption | XChaCha20-Poly1305 with a fresh 192-bit random nonce on every save |
| Integrity | The whole header (format version, Argon2 settings, salt, nonce) is authenticated. Any changed byte is detected, and NotePass refuses to show modified data. |
| Size hiding | The note is padded to a multiple of 4 KiB before encryption |
| Randomness | The operating system (`BCryptGenRandom` on Windows, `arc4random_buf` on macOS, `getrandom` on Linux) |
| Library | [Monocypher](https://monocypher.org) 4.0.3, audited, vendored in `assets/third_party/` |
| In memory | The password is never written to disk. While the note is unlocked, the derived key and the note are in memory; NotePass erases the key when you quit. Text boxes and the operating system can keep copies of the password and the note in memory that NotePass cannot erase, and the system may write memory to its swap or hibernation file. |
| Updates | Downloaded from GitHub over HTTPS and checked against the release's SHA-256 checksums (see [Updates](#updates)) |

What NotePass protects against: someone who gets a copy of the file (a lost USB stick, a stolen laptop, a cloud backup). Every password guess costs about a second and 256 MiB of memory, which makes guessing very slow.

What it cannot protect against: malware, a keylogger, or someone reading the computer's memory while you use it, or a weak password. Use a long password or a passphrase of several words.

## How the note is stored

The encrypted data is appended to the end of the program file:

```
┌──────────────────────┬────────────────────────────┬───────────────────────────┐
│ program (unchanged)  │ encrypted payload          │ 24-byte trailer           │
│                      │ header · ciphertext · tag  │ length · "NotePass~Data~v1"│
└──────────────────────┴────────────────────────────┴───────────────────────────┘
```

Windows, macOS, and Linux ignore data after the end of a program, so the file still runs normally. On macOS the code signature covers only the program part, so it stays valid. The release workflow checks on every platform that a program carrying stored data still starts. A running program cannot simply overwrite itself, so saving works like this:

1. Encrypt the note, then decrypt it again in memory to make sure the result is readable.
2. Write `program + payload` to a hidden temporary file next to NotePass, flush it to disk, and read it back to compare.
3. Replace the original with an atomic rename. On Windows the running program is first renamed aside (`NotePass.previous.exe`, hidden). When NotePass closes, it starts a short helper that deletes that file once NotePass has exited and the new file is complete.

At no point does the original exist only partly written. If something goes wrong:

- **A save fails** (disk full, file locked): the previous file stays in place, and NotePass tells you. If Windows does not even allow the previous file to be moved back, both files are kept and named in the message.
- **Power loss or a crash while saving:** the old or the new note is there. On Windows there is a very short moment in which `NotePass.exe` does not exist. If the power fails exactly then, start `NotePass.previous.exe`; it renames itself back.
- **Files left by an interrupted save** are deleted only after you have unlocked the note in the program file. If the program itself holds no note, NotePass offers the one in the leftover file.
- **A damaged file** is never treated as an empty notepad. If only the trailer is damaged, the note is found by its own header. Otherwise NotePass says that the file is damaged and does not change it.

The full format is documented in [`src/vault.h`](src/vault.h) and [`src/image.h`](src/image.h).

## Updates

*Settings → Check for updates* asks GitHub whether a newer release exists. NotePass never does this on its own. If there is one, an **Update** button appears in the same row:

1. The new program for your platform and `SHA256SUMS.txt` are downloaded with the system's `curl` (built into Windows 10/11 and macOS, and installed on almost every Linux).
2. The program is checked against the published SHA-256 checksum. If it does not match, it is discarded and nothing changes.
3. Your current note is saved, encrypted as before, **into the new program**, which replaces the old file using the safe-save steps above.
4. NotePass restarts, and you unlock it as usual.

The checksum catches broken or incomplete downloads. It comes from the same GitHub release as the program, so updates are as trustworthy as this repository.

NotePass goes online only when you check for or install an update, and sends nothing except these requests to GitHub. Development builds (version 0.0.0) never update.

## Frequently asked questions

**Can I recover a forgotten password?** No. Nobody can, which is the point.

**Where are my settings stored?** Inside the same encrypted payload as the note: window size, font and text size, theme, color, word wrap, and keep on top. They load after you unlock.

**Can I open the same file twice?** No. A second window of the same file would overwrite the first one's saves, so NotePass refuses to open it twice. Different copies (for example `Work.exe` and `Home.exe`) can be open at the same time.

**Does NotePass leave traces on my computer?** NotePass itself writes only its own file. While saving, it briefly creates a temporary file next to itself (on Windows also a hidden `NotePass.previous.exe`), which disappears again. On Linux and macOS, updates are unpacked in a private temporary folder that is removed afterwards. It creates no settings files, no registry entries, and no logs. The operating system keeps its own records of which programs were started (for example Windows Prefetch and Explorer's program history, or the macOS download quarantine list), as it does for every program. Text you copy goes to the system clipboard, and from there into the clipboard history if you have turned it on.

**Why does saving take a moment on a slow USB stick?** Each save writes the whole program file (under 1 MB plus your note) and waits until it is really on the disk.

**Which Windows version do I need?** The 64-bit file runs on almost every PC from the last 15 years. Use the 32-bit file only on a 32-bit Windows. (Settings → System → About shows "System type".)

**Why not just use an encrypted ZIP or a password manager?** You can. NotePass is for the moment when you want a quick plain-text note, protected properly, with nothing else to install.

## Building from source

Requirements: CMake 3.21+ and a C++20 compiler (MSVC 2022, GCC 11+, Clang 14+, or Xcode 14+). On Linux you also need the development packages of X11, Pango, and Cairo; on Debian and Ubuntu:

```sh
sudo apt install libx11-dev libxext-dev libxfixes-dev libxcursor-dev libxinerama-dev libxrender-dev libxft-dev libpango1.0-dev libcairo2-dev
```

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

The first build downloads FLTK and compiles it into the program, which takes a minute or two.

The Windows and macOS downloads are built by the Build/Release workflow on GitHub. It also assembles `NotePass.app`, one universal program for Apple Silicon and Intel.

## Making a release

1. Open **Actions → Build/Release → Run workflow**.
2. Enter a tag such as `v1.0.0`, or leave it empty to publish the next patch version (for example `v0.0.4` after `v0.0.3`; `v0.0.1` for the first release). Keep **Publish release** and choose the platforms.
3. The workflow builds every platform, runs the tests, checks each finished program with stored and damaged data, writes `SHA256SUMS.txt`, creates the tag, and publishes the release with a downloads table and checksums.

Tick **checks** to also use the Linux program on a virtual screen (typing, saving, undo, settings, password change, damaged files) and to take screenshots. The README screenshot is `screenshot.png` in the `screenshots-linux-x64` artifact.

A tag containing `-` (for example `v1.1.0-beta.1`) becomes a pre-release, and installed copies do not update to it. **Build only** produces the files as workflow artifacts without publishing. **Build only** with an empty tag gives a development build.

## Project layout

```
src/main.cpp        start and command line
src/app.*           application logic: unlock, save, settings, updates
src/ui.*            windows and color styles (FLTK)
src/crypto.*        Argon2id, XChaCha20-Poly1305, secure random, wiping
src/vault.*         payload format: header, settings, note, padding
src/image.*         payload inside the executable, atomic self-replacement
src/program_size.*  where the program ends and stored data begins (PE, ELF, Mach-O)
src/updater.*       GitHub release check, download, checksum check
src/platform.*      Windows/macOS/Linux specifics (processes, single instance, paths)
src/sha256.*        SHA-256 for update verification
assets/             icons, screenshot, unit tests (run with ctest), Monocypher
.github/            Build/Release workflow and its scripts
```

## Credits

- [FLTK](https://www.fltk.org): user interface toolkit (LGPL with an exception for static linking).
- [Monocypher](https://monocypher.org) by Loup Vaillant: cryptography (CC0 / BSD-2-Clause).
