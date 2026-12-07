#!/bin/bash
# tests/linux/d3d9/run.sh [f1 f2 f3 f4]: the Direct3D 9-on-Vulkan milestones, headless.
#
# Same shape as tests/linux/gui/run.sh: a real PE32+ Windows program, built with clang/lld against
# the same import stubs, converted to a native Linux ELF and run with SDL_VIDEODRIVER=offscreen so
# nothing appears on Kevin's desktop. A milestone passes when the program says so AND the frame it
# presented, read back out of the Vulkan image and written as a PNG, has the pixels it should.
#
#   DISPLAY / WAYLAND_DISPLAY are cleared: nothing here may attach to the real session.
set -u
cd "$(dirname "$0")/../../.." || exit 1
B=build/linux/d3d9; X=build/win; PY="python3 -I"
mkdir -p $B $X
IMPL="f1"
want="${*:-$IMPL}"
sel() { case " $want " in *" $1 "*) return 0;; esac; return 1; }
fails=0
ok()  { echo "ok   $*"; }
bad() { echo "FAIL  $*"; fails=1; }
for m in $want; do case " $IMPL " in *" $m "*) ;; *) bad "$m: no such milestone in $0";; esac; done

# the header a fixture compiles against and the vtables the runtime answers come from one table: a
# stale one is a slot that quietly means something else, so it is checked before anything runs
$PY tools/gen_d3d9_h.py --check > /dev/null || { bad "tests/linux/d3d9/d3d9.h is stale: run python3 -I tools/gen_d3d9_h.py"; exit 1; }
$PY tools/gen_d9v_vtbl.py --check > /dev/null || { bad "w64/linux/d9v_vtbl.inc is stale: run python3 -I tools/gen_d9v_vtbl.py"; exit 1; }

# d3d_exe <name> <source> <seconds> [VAR=VALUE ...] -> prints the log, returns its exit code
d3d_exe() {
    local n=$1 src=$2 secs=$3; shift 3
    tools/gui_build.sh "$src" "$X/$n.exe" > "$B/$n.build" 2>&1 || { echo "FAIL  $n: build"; tail -12 "$B/$n.build"; return 90; }
    rm -f "$B/$n.png"
    local rc
    env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen DAISY_SHOT="$B/$n.png" "$@" \
        timeout "$secs" tools/gui_run.sh "$X/$n.exe" > "$B/$n.log" 2>&1; rc=$?
    cat "$B/$n.log"
    return $rc
}

# ---- f1: Direct3DCreate9, CreateDevice, Clear, Present ------------------------------------------
if sel f1; then
    echo "== f1 device and clear"
    out=$(d3d_exe f1 tests/linux/d3d9/f1_clear.c 180); rc=$?
    printf '%s\n' "$out" | tail -4
    if [ $rc -ne 0 ]; then bad "f1: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'f1 ok'; then bad "f1: the program did not report ok"
    elif ! printf '%s\n' "$out" | grep -q 'f1 client 240 x 160'; then bad "f1: client size"
    else
        $PY tests/linux/gui/pngcheck.py "$B/f1.png" 240x160 \
            solid:0,0,240,160,2060c0 \
            && ok "f1: Clear reached the window through a Vulkan image and a readback" \
            || bad "f1: the captured frame is not the colour Clear set"
    fi
fi

exit $fails
