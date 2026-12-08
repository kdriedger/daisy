#!/bin/bash
# tests/linux/d3d12/run.sh [i1 ...]: the Direct3D 12-on-Vulkan milestones, headless.
#
# Same shape as tests/linux/d3d11/run.sh: a real PE32+ Windows program built with clang/lld against
# the import stubs win32mini.h declares, converted to a native ELF and run with
# SDL_VIDEODRIVER=offscreen so nothing appears on Kevin's desktop. A milestone passes when the
# program says so AND the frame it presented, read back out of the Vulkan image and written as a
# PNG, has the pixels it should.
#
#   DISPLAY / WAYLAND_DISPLAY are cleared: nothing here may attach to the real session.
set -u
cd "$(dirname "$0")/../../.." || exit 1
B=build/linux/d3d12; X=build/win; PY="python3 -I"
mkdir -p $B $X
IMPL="i1 i2"
want="${*:-$IMPL}"
sel() { case " $want " in *" $1 "*) return 0;; esac; return 1; }
fails=0
ok()  { echo "ok   $*"; }
bad() { echo "FAIL  $*"; fails=1; }
for m in $want; do case " $IMPL " in *" $m "*) ;; *) bad "$m: no such milestone in $0";; esac; done

# The header a fixture compiles against and the vtables the runtime answers are generated from one
# source of truth (w64/d3d11_vtbl.h + tools/d12v_sigs.txt): a stale pair is a call that lands in the
# wrong slot and looks like anything but a table that drifted, so both are checked before anything runs.
$PY tools/gen_d12v_tables.py --check > /dev/null \
    || { bad "tests/linux/d3d12/d3d12.h or w64/linux/d12v_vtbl.inc is stale: run python3 -I tools/gen_d12v_tables.py"; exit 1; }

# d12_exe <name> <sources> <seconds> [VAR=VALUE ...] -> prints the log, returns its exit code
d12_exe() {
    local n=$1 src=$2 secs=$3; shift 3
    local -a srcs; read -r -a srcs <<< "$src"
    tools/gui_build.sh "${srcs[@]}" "$X/$n.exe" > "$B/$n.build" 2>&1 \
        || { echo "FAIL  $n: build"; tail -12 "$B/$n.build"; return 90; }
    rm -f "$B/$n.png"
    local rc
    env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen DAISY_SHOT="$B/$n.png" "$@" \
        timeout "$secs" tools/gui_run.sh "$X/$n.exe" > "$B/$n.log" 2>&1; rc=$?
    cat "$B/$n.log"
    return $rc
}

# ---- i1: D3D12CreateDevice, a swap chain, a clear on each buffer, Present ------------------------
# The judged frame is the second: it is buffer 1, not buffer 0, so a backend that kept showing one
# image would clear twice and present the same pixels twice.
if sel i1; then
    echo "== i1 device and clear"
    out=$(d12_exe i1 tests/linux/d3d12/i1_clear.c 180); rc=$?
    printf '%s\n' "$out" | tail -8
    if [ $rc -ne 0 ]; then bad "i1: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx "i1 ok"; then bad "i1: no 'i1 ok'"
    elif ! printf '%s\n' "$out" | grep -qx "i1 device nodes 1"; then bad "i1: GetNodeCount"
    elif ! printf '%s\n' "$out" | grep -qx "i1 swap chain 240 x 160 format 28 buffers 2"; then bad "i1: swap chain"
    elif ! printf '%s\n' "$out" | grep -qx "i1 heap rtv increment 32"; then bad "i1: descriptor increment"
    elif ! printf '%s\n' "$out" | grep -qx "i1 presented 2 frames"; then bad "i1: presented"
    elif ! $PY tests/linux/gui/pngcheck.py "$B/i1.png" 240x160 solid:0,0,240,160,1fbf61,3 > "$B/i1.px" 2>&1; then
        bad "i1: pixels"; cat "$B/i1.px"
    else ok "i1 device, swap chain, clear on both buffers, present"
    fi
fi

# ---- i2: a triangle from a program-made root signature and pipeline state ------------------------
# Every object a draw needs is made by the program: a root signature serialised by the program,
# a pipeline state whose shader blobs are i2's DXIL (converted to SPIR-V at build time), an upload
# buffer written through Map.  The red triangle sits in a 0x336699 field: the centre must be red
# and the four corners must still be the clear colour, so a draw that never happened, a pipeline
# that filled the screen, and a vertex buffer that was not read all fail the same pixel check.
if sel i2; then
    echo "== i2 triangle"
    out=$(d12_exe i2 tests/linux/d3d12/i2_triangle.c 180); rc=$?
    printf '%s\n' "$out" | tail -10
    if [ $rc -ne 0 ]; then bad "i2: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx "i2 ok"; then bad "i2: no 'i2 ok'"
    elif ! printf '%s\n' "$out" | grep -Eq "^i2 root signature [1-9][0-9]* bytes, 0 parameter\(s\)$"; then bad "i2: root signature"
    elif ! printf '%s\n' "$out" | grep -Eq "^i2 pipeline vs [1-9][0-9]* bytes ps [1-9][0-9]* bytes$"; then bad "i2: pipeline state"
    elif ! printf '%s\n' "$out" | grep -Eq "^i2 vertex buffer 48 bytes, stride 16, at [1-9a-f][0-9a-f]*$"; then bad "i2: vertex buffer"
    elif ! printf '%s\n' "$out" | grep -qx "i2 drew 3 vertices on 2 buffers"; then bad "i2: draw"
    elif ! $PY tests/linux/gui/pngcheck.py "$B/i2.png" 240x160 \
            solid:0,0,12,12,336699 solid:228,0,240,12,336699 solid:0,148,12,160,336699 solid:228,148,240,160,336699 \
            solid:110,70,130,90,ff0000 > "$B/i2.px" 2>&1; then
        bad "i2: pixels"; cat "$B/i2.px"
    else ok "i2 triangle from a program root signature, pipeline state and mapped vertex buffer"
    fi
fi

exit $fails
