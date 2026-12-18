#!/bin/bash
# Uses the Linux program like a person would, on a virtual display: types,
# clicks and closes it, and after each step reads what was really saved in the
# file. Also takes the README screenshot.
#
# Usage: interface-check.sh <notepass> <notefile tool> <output folder>
# Needs: Xvfb, openbox, xdotool, wmctrl, ImageMagick, x11-utils.
set -u
PROGRAM=$(realpath "$1") TOOL=$(realpath "$2") OUT=$(realpath -m "$3")
mkdir -p "$OUT/shots"
WORK=$(mktemp -d) && cd "$WORK" || exit 1
HOME_DIR=$WORK/home  # the program's home folder: must stay empty
mkdir "$HOME_DIR"

export DISPLAY=:99
Xvfb :99 -screen 0 1280x900x24 >/dev/null 2>&1 &
sleep 1
openbox >/dev/null 2>&1 &
sleep 1

P=longpassword Q='another password' FAILED=0 SUMMARY=""

# ── Helpers ──────────────────────────────────────────────────────────────
win() { xdotool search --onlyvisible --name "${1:-NotePass}" 2>/dev/null | tail -1; }
key() { for k in "$@"; do xdotool key "$k"; sleep .15; done; }
typ() { xdotool type --delay 15 "$1"; sleep .3; }
click() { xdotool mousemove --window "${3:-$(win)}" "$1" "$2" click 1; sleep .5; }
width() { xdotool getwindowgeometry --shell "${1:-$(win)}" | sed -n 's/WIDTH=//p'; }
size() { xdotool getwindowgeometry --shell "$(win)" | awk -F= '/WIDTH|HEIGHT/{printf "%s%s", s, $2; s="x"}'; }
shot() { import -window "${2:-$(win)}" "$OUT/shots/$1.png" 2>/dev/null; }
screen() { import -window root "$OUT/shots/$1.png" 2>/dev/null; }
note() { "$TOOL" read "${1:-n}" "${2:-$P}"; }
start() { HOME=$HOME_DIR ./n 2>>"$OUT/program.log" & APP=$!; sleep 1.5; }
stop() { kill "$APP" 2>/dev/null; wait "$APP" 2>/dev/null; }
state() { kill -0 "$APP" 2>/dev/null && echo running || echo closed; }
unlock() { local form; form=$(win); typ "${1:-$P}"; key Return; wait_for "$form" 1; }

# wait_for <window id> <seconds>: until a different window is in front (the editor after unlocking).
wait_for() { for _ in $(seq 40); do [ "$(win)" != "$1" ] && break; sleep .25; done; sleep "${2:-1}"; }

check() {  # check <what> <expected> <actual>
    if [ "$2" = "$3" ]; then
        echo "pass  $1"; SUMMARY+="| pass | $1 | |"$'\n'
    else
        echo "FAIL  $1"; echo "        expected: $2"; echo "        got:      $3"
        SUMMARY+="| **FAIL** | $1 | expected \`$2\`, got \`$3\` |"$'\n'; FAILED=$((FAILED + 1))
    fi
}

# check_note <what> <expected> [file] [password]: waits up to 10 s for the save.
check_note() {
    local got
    for _ in $(seq 40); do got=$(note "${3:-n}" "${4:-$P}"); [ "$got" = "$2" ] && break; sleep .25; done
    check "$1" "$2" "$got"
}

# ── First start ──────────────────────────────────────────────────────────
cp "$PROGRAM" n
start; shot setup
typ short; key Return; typ short; key Return; sleep .5; shot setup-short-password
key ctrl+a; typ $P; key Return ctrl+a; typ $P; key Return; sleep 3
check_note "Create a notepad" "[] theme=0 font=14"
check "Editor window size" "900x640" "$(size)"

# ── Saving and closing ───────────────────────────────────────────────────
typ 'line one'; key ctrl+s
check_note "Ctrl+S saves" "[line one] theme=0 font=14"
typ ' two'; wmctrl -c NotePass; sleep .7; screen close-asks
check "Closing with changes asks first" running "$(state)"
key Escape; sleep .3
check "Esc cancels closing" running "$(state)"
key Escape; sleep .3
check "Esc in the text does not close" running "$(state)"
wmctrl -c NotePass; sleep .5; key Return; sleep 1
check "Enter saves and closes" closed "$(state)"
check_note "Note saved on closing" "[line one two] theme=0 font=14"

# ── Unlock, undo and redo ────────────────────────────────────────────────
start; shot unlock
FORM=$(win); typ 'wrong pass'; key Return; sleep 2; shot wrong-password
check "Wrong password keeps it locked" "$FORM" "$(win)"
key ctrl+a; unlock
key ctrl+z ctrl+z ctrl+s
check_note "Undo cannot remove the loaded note" "[line one two] theme=0 font=14"
key ctrl+End; typ ' three'; key ctrl+z ctrl+y ctrl+s
check_note "Ctrl+Z, Ctrl+Y" "[line one two three] theme=0 font=14"

# Toolbar: Save is twice as wide as its text, then Undo and Redo.
key ctrl+End; typ '!'; key ctrl+s; sleep .5
click 157 22; key ctrl+s  # " three!" was typed in one go and is undone as one step
check_note "Undo button" "[line one two] theme=0 font=14"
shot after-undo-button
click 222 22; key ctrl+s
check_note "Redo button after Undo button" "[line one two three!] theme=0 font=14"
key ctrl+z; sleep .3; click 222 22; key ctrl+s
check_note "Redo button after Ctrl+Z" "[line one two three!] theme=0 font=14"

key ctrl+a; typ 'new text'; key ctrl+s
check_note "Select all, then type" "[new text] theme=0 font=14"
key ctrl+equal ctrl+equal ctrl+s
check_note "Ctrl++ makes the text larger" "[new text] theme=0 font=16"
key ctrl+0 ctrl+s
check_note "Ctrl+0 resets the text size" "[new text] theme=0 font=14"

# ── Settings ─────────────────────────────────────────────────────────────
EDITOR=$(win); click $(( $(width) - 50 )) 22
SETTINGS=$(win Settings); shot settings "$SETTINGS"
check "Settings opens" yes "$([ -n "$SETTINGS" ] && echo yes)"
click 300 111 "$SETTINGS"; key Down Return; sleep .3       # theme: Light
click 300 150 "$SETTINGS"; key Down Down Down Return; sleep .3  # color: Green
shot settings-changed "$SETTINGS"; key Escape; sleep .4; shot light-green "$EDITOR"
typ ' more'; key ctrl+s
check_note "Typing goes to the note after Settings" "[new text more] theme=1 font=14"
wmctrl -c NotePass; sleep 1
check "Closes without asking when saved" closed "$(state)"

# ── Change the password ──────────────────────────────────────────────────
start; unlock; click $(( $(width) - 145 )) 22; FORM=$(win)
typ $P; key Return; typ "$Q"; key Return; typ "$Q"; shot change-password "$FORM"; key Return; sleep 5
check "Old password no longer opens it" "WRONG PASSWORD" "$(note)"
check_note "New password opens it" "[new text more] theme=1 font=14" n "$Q"

# ── The same file twice ──────────────────────────────────────────────────
HOME=$HOME_DIR ./n 2>/dev/null & SECOND=$!; sleep 1.5; screen second-copy  # shows "already open in another window"
key Return; sleep .5
check "A second copy of the same file only shows a message" closed "$(kill -0 $SECOND 2>/dev/null && echo running || echo closed)"
check "The first copy stays open" running "$(state)"; stop

# ── Damaged files ────────────────────────────────────────────────────────
cp n good
head -c -3 good > n; start; unlock "$Q"; typ 'x'; key ctrl+s
check_note "Opens with a damaged trailer" "[xnew text more] theme=1 font=14" n "$Q"; stop
cp n .n.aaa.tmp; cp "$PROGRAM" n; start; shot recover; unlock "$Q"
check_note "Note brought back from an interrupted save" "[xnew text more] theme=1 font=14" n "$Q"
check "Leftover file deleted" 0 "$(ls -A | grep -c '\.tmp$')"; stop
head -c -2000 good > n; HASH=$(sha256sum < n); start; shot damaged; key Return; sleep .5
check "A cut-off note is not opened" closed "$(state)"
check "A cut-off note is left unchanged" "$HASH" "$(sha256sum < n)"

# ── Small window ─────────────────────────────────────────────────────────
"$TOOL" make "$PROGRAM" n 1 0 820 560; start; unlock; W=$(win)
xdotool windowsize "$W" 100 100; sleep .6
check "Smallest window" "460x240" "$(size)"; shot narrow
xdotool windowsize "$W" 619 400; sleep .5; shot width-619
xdotool windowsize "$W" 620 400; sleep .5; shot width-620
stop

# ── Pasting after a tab draws the text in the right place ────────────────
"$TOOL" make "$PROGRAM" n 1 0 820 560; start; unlock; W=$(win)
redraw_check() {  # compares the text as drawn with a complete redraw
    import -window "$W" -crop 600x130+0+60 +repage drawn.png
    xdotool windowsize "$W" 817 557; sleep .4; import -window "$W" -crop 600x130+0+60 +repage redrawn.png
    xdotool windowsize "$W" 820 560; sleep .3
    check "Drawn correctly: $1" 0 "$(compare -metric AE drawn.png redrawn.png null: 2>&1)"
}
key ctrl+a Delete; typ 'hello'; key shift+Home ctrl+c End Tab ctrl+v; redraw_check "paste after a tab"
key Tab ctrl+v; redraw_check "paste after a second tab"
key Home Right ctrl+v; redraw_check "paste right after the first tab"
key ctrl+a Delete; key Tab; typ 'one'; key Tab; typ 'two'; key shift+Home ctrl+c End Return ctrl+v
redraw_check "paste text that contains tabs"
stop

# ── README screenshot ────────────────────────────────────────────────────
"$TOOL" make "$PROGRAM" n 1 0 820 560; start; unlock; key ctrl+Home
import -window "$(win)" "$OUT/screenshot.png"; stop
"$TOOL" make "$PROGRAM" n 2 0 820 560; start; unlock; key ctrl+Home; shot dark; stop

# ── No traces ────────────────────────────────────────────────────────────
# Font caches are written by the system's font library for every program.
check "Nothing written to the home folder" "" "$(cd "$HOME_DIR" && find . -mindepth 1 -not -path './.cache' -not -path './.cache/fontconfig*' | sort | xargs)"

# ── Result ───────────────────────────────────────────────────────────────
if [ -s "$OUT/program.log" ]; then echo "Program messages:"; sort "$OUT/program.log" | uniq -c | head -20; fi
if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
    { echo "### Interface checks (Linux)"; echo; echo "| Result | Check | |"; echo "|---|---|---|"; printf '%s' "$SUMMARY"; } >> "$GITHUB_STEP_SUMMARY"
fi
echo "$FAILED failed"
exit $(( FAILED > 0 ))
