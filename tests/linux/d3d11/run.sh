#!/bin/bash
# tests/linux/d3d11/run.sh [h1 ...]: the Direct3D 11-on-Vulkan milestones, headless.
#
# Same shape as tests/linux/d3d9/run.sh: a real PE32+ Windows program built with clang/lld against
# the import stubs win32mini.h declares, converted to a native ELF and run with
# SDL_VIDEODRIVER=offscreen so nothing appears on Kevin's desktop. A milestone passes when the
# program says so AND the frame it presented, read back out of the Vulkan image and written as a
# PNG, has the pixels it should.
#
#   DISPLAY / WAYLAND_DISPLAY are cleared: nothing here may attach to the real session.
set -u
cd "$(dirname "$0")/../../.." || exit 1
B=build/linux/d3d11; X=build/win; PY="python3 -I"
mkdir -p $B $X
IMPL="h1"
want="${*:-$IMPL}"
sel() { case " $want " in *" $1 "*) return 0;; esac; return 1; }
fails=0
ok()  { echo "ok   $*"; }
bad() { echo "FAIL  $*"; fails=1; }
for m in $want; do case " $IMPL " in *" $m "*) ;; *) bad "$m: no such milestone in $0";; esac; done

# The header a fixture compiles against and the vtables the runtime answers are generated from one
# source of truth (w64/d3d11_vtbl.h + tools/d11v_sigs.txt): a stale pair is a call that lands in the
# wrong slot and looks like anything but a table that drifted, so both are checked before anything runs.
$PY tools/gen_d11v_tables.py --check > /dev/null \
    || { bad "tests/linux/d3d11/d3d11.h or w64/linux/d11v_vtbl.inc is stale: run python3 -I tools/gen_d11v_tables.py"; exit 1; }

# d11_exe <name> <sources> <seconds> [VAR=VALUE ...] -> prints the log, returns its exit code
d11_exe() {
    local n=$1 src=$2 secs=$3; shift 3
    local -a srcs; read -r -a srcs <<< "$src"
    tools/gui_build.sh "${srcs[@]}" "$X/$n.exe" > "$B/$n.build" 2>&1 || { echo "FAIL  $n: build"; tail -12 "$B/$n.build"; return 90; }
    rm -f "$B/$n.png"
    local rc
    env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen DAISY_SHOT="$B/$n.png" "$@" \
        timeout "$secs" tools/gui_run.sh "$X/$n.exe" > "$B/$n.log" 2>&1; rc=$?
    cat "$B/$n.log"
    return $rc
}

# ---- h1: D3D11CreateDeviceAndSwapChain, ClearRenderTargetView, Present ---------------------------
# The judged frame is the second clear: the first Present has already moved the image from
# COLOR_ATTACHMENT to TRANSFER_SRC and back, so a barrier left in the wrong state shows up here.
if sel h1; then
    echo "== h1 device and clear"
    out=$(d11_exe h1 tests/linux/d3d11/h1_clear.c 180); rc=$?
    printf '%s\n' "$out" | tail -5
    if [ $rc -ne 0 ]; then bad "h1: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'h1 ok'; then bad "h1: the program did not report ok"
    elif ! printf '%s\n' "$out" | grep -q 'h1 client 240 x 160'; then bad "h1: client size"
    elif ! printf '%s\n' "$out" | grep -q 'h1 buffer 240 x 160 format 28'; then bad "h1: the back buffer is not the swap chain's 240x160 R8G8B8A8 image"
    elif ! printf '%s\n' "$out" | grep -q 'h1 device feature level 0xb000'; then bad "h1: feature level"
    elif [ ! -f "$B/h1.png" ]; then bad "h1: no frame was written"
    elif ! $PY tests/linux/gui/pngcheck.py "$B/h1.png" 240x160 solid:0,0,240,160,2060c0 > "$B/h1.px" 2>&1; then
        bad "h1: the presented frame is not the colour the program cleared to"; sed -n '1,3p' "$B/h1.px"
    else ok "h1: a 240x160 R8G8B8A8 back buffer, cleared and presented"
    fi
fi

echo
if [ $fails -ne 0 ]; then echo "d3d11: FAIL"; exit 1; fi
echo "d3d11: ok"
