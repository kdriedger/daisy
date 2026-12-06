#!/bin/bash
# tests/linux/gui/run.sh [e1 e2 e3 e4 e5]: the GUI milestones, headless.
#
# Every test here is a real PE32+ Windows program (built by tools/gui_build.sh with clang/lld and
# import libraries, no C runtime of its own) converted to a native Linux ELF and run against the
# SDL3 platform layer. SDL_VIDEODRIVER=offscreen / SDL_AUDIODRIVER=disk mean no display and no
# sound card are needed: the same code path a desktop takes, with the frame and the PCM captured
# to files that pngcheck.py / cmp judge instead of eyes and ears.
set -u
cd "$(dirname "$0")/../../.." || exit 1
B=build/linux/gui; X=build/win; PY="python3 -I"
mkdir -p $B $X
want="${*:-e1 e2 e3 e4 e5}"
sel() { case " $want " in *" $1 "*) return 0;; esac; return 1; }
fails=0
ok()  { echo "ok   $*"; }
bad() { echo "FAIL  $*"; fails=1; }

# a test program: build the PE, run it headless, keep its output in $B/<name>.log
# gui_exe <name> <source> <events> <seconds>  -> prints the log, returns the program's exit code
gui_exe() {
    local n=$1 src=$2 ev=$3 secs=$4
    tools/gui_build.sh "$src" "$X/$n.exe" > "$B/$n.build" 2>&1 || { echo "FAIL  $n: build"; tail -5 "$B/$n.build"; return 90; }
    rm -f "$B/$n.png"
    SDL_VIDEODRIVER=offscreen DAISY_EVENTS="$ev" DAISY_SHOT="$B/$n.png" \
        timeout "$secs" tools/gui_run.sh "$X/$n.exe" > "$B/$n.log" 2>&1
    cat "$B/$n.log"
    return $?
}

# ---- e1: a GDI window, a message loop, pixels ---------------------------------------------------
if sel e1; then
    echo "== e1 window"
    out=$(gui_exe e1 tests/linux/gui/e1_window.c "400:close" 120); rc=$?
    printf '%s\n' "$out" | tail -4
    if [ $rc -ne 0 ]; then bad "e1: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e1 ok'; then bad "e1: the program did not report ok"
    elif ! printf '%s\n' "$out" | grep -q 'e1 client 200 x 120'; then bad "e1: client size"
    else
        $PY tests/linux/gui/pngcheck.py "$B/e1.png" 200x120 \
            count:0,0,200,40,cc2020,7000 solid:0,40,200,80,20b040 solid:0,80,200,120,2040d0 \
            ink:0,0,200,40,cc2020,60 \
            && ok "e1: three FillRect bands and TextOut glyphs, read back from the PNG" \
            || bad "e1: the captured frame does not match what WM_PAINT drew"
    fi
fi

# ---- e2: keyboard and mouse -----------------------------------------------------------------
if sel e2; then
    echo "== e2 input"
    out=$(gui_exe e2 tests/linux/gui/e2_input.c \
        "200:keydown:0x41 250:keyup:0x41 300:move:100,90 350:down:1 400:up:1 450:close" 120); rc=$?
    printf '%s\n' "$out" | grep -E '^e2 ' | tail -12
    if [ $rc -ne 0 ]; then bad "e2: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e2 ok'; then bad "e2: the program reported failed checks"
    else
        printf '%s\n' "$out" | grep -q '^  FAIL' && bad "e2: a check failed" \
            || ok "e2: keydown/keyup, WM_CHAR, motion, buttons, GetAsyncKeyState, GetCursorPos"
    fi
fi

exit $fails
