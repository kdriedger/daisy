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
IMPL="h1 h2 h3"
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

# The generated tables are the same kind of source of truth as the vtables: a shader blob whose
# bytes moved without the bake being re-run would be a device that cannot find its SPIR-V, which
# looks exactly like a program that never drew.
$PY tools/d11v_blobh.py --check > /dev/null \
    || { bad "tests/linux/d3d11/d11v_shaders.h is stale: run python3 -I tools/d11v_blobh.py"; exit 1; }
$PY tools/d11v_dxbc.py --bake w64/shaders/d3d11 -o w64/linux/d11v_spv.inc --check > /dev/null \
    || { bad "w64/linux/d11v_spv.inc is stale: run python3 -I tools/d11v_dxbc.py --bake w64/shaders/d3d11 -o w64/linux/d11v_spv.inc"; exit 1; }
$PY tools/d11v_hlslh.py --check > /dev/null \
    || { bad "w64/linux/d11v_hlsl.inc is stale: run python3 -I tools/d11v_hlslh.py"; exit 1; }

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

# ---- h2: DXBC vertex and pixel shaders, an input layout, Draw -----------------------------------
# Two frames, the second judged, for the same reason as h1. The triangle's vertices are red, green
# and blue at the corners, so the interior samples are interpolations: a flat colour, a wrong
# winding, a missing layout or an unflipped y all move them.
if sel h2; then
    echo "== h2 triangle from DXBC shaders"
    out=$(d11_exe h2 tests/linux/d3d11/h2_triangle.c 180); rc=$?
    printf '%s\n' "$out" | tail -6
    if [ $rc -ne 0 ]; then bad "h2: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'h2 ok'; then bad "h2: the program did not report ok"
    elif ! printf '%s\n' "$out" | grep -q 'h2 shaders vs 444 bytes ps 248 bytes'; then bad "h2: the shader blobs are not the recorded ones"
    elif ! printf '%s\n' "$out" | grep -q 'h2 layout elements 2 stride 28'; then bad "h2: input layout"
    elif ! printf '%s\n' "$out" | grep -q 'h2 buffer 84 bytes, 3 vertices'; then bad "h2: vertex buffer"
    elif [ ! -f "$B/h2.png" ]; then bad "h2: no frame was written"
    elif ! $PY tests/linux/gui/pngcheck.py "$B/h2.png" 240x160 \
            solid:0,0,240,16,101820 solid:0,0,12,160,101820 solid:230,0,240,160,101820 \
            sample:120,20,f60504,6 sample:120,30,e20f0e,6 \
            sample:210,140,07e711,6 sample:30,140,0712e6,6 \
            sample:120,101,555655,6 sample:120,80,7f4140,6 > "$B/h2.px" 2>&1; then
        bad "h2: the triangle is not where its vertices put it"; sed -n '1,12p' "$B/h2.px"
    else ok "h2: two DXBC shaders, an input layout and Draw(3) put an interpolated triangle on screen"
    fi
fi

# ---- h3: a texture, a constant buffer, and a depth buffer -------------------------------------
# One vertex buffer, two draws, and only cb0 changes between them: the two cubes differ in size and
# place because sixty-four bytes arrived in the vertex shader.  The far cube is drawn second and is
# wider than the near one, so white where its rim shows and no white where the near cube covers it
# is a depth test that rejected fragments, not a draw order that happened to look right.
if sel h3; then
    echo "== h3 textured cube, constants and depth"
    out=$(d11_exe h3 tests/linux/d3d11/h3_cube.c 180); rc=$?
    printf '%s\n' "$out" | tail -7
    if [ $rc -ne 0 ]; then bad "h3: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'h3 ok'; then bad "h3: the program did not report ok"
    elif ! printf '%s\n' "$out" | grep -q 'h3 shaders vs 564 bytes ps 296 bytes'; then bad "h3: the shader blobs are not the recorded ones"
    elif ! printf '%s\n' "$out" | grep -q 'h3 layout elements 2 stride 20'; then bad "h3: input layout"
    elif ! printf '%s\n' "$out" | grep -q 'h3 constants 64 bytes'; then bad "h3: the constant buffer is not the 64-byte one the shader reads"
    elif ! printf '%s\n' "$out" | grep -q 'h3 depth 240 x 160 format 40'; then bad "h3: depth target"
    elif [ ! -f "$B/h3.png" ]; then bad "h3: no frame was written"
    elif ! $PY tests/linux/gui/pngcheck.py "$B/h3.png" 240x160 \
            solid:0,0,240,40,101820 solid:0,0,80,160,101820 \
            solid:82,42,158,56,ffffff solid:82,56,96,104,ffffff \
            solid:96,56,120,80,ff0000 solid:120,56,144,80,00ff00 \
            solid:96,80,120,104,0000ff solid:120,80,144,104,ffff00 \
            absent:96,56,144,104,ffffff,0 > "$B/h3.px" 2>&1; then
        bad "h3: the two cubes are not where the constants put them"; sed -n '1,12p' "$B/h3.px"
    else ok "h3: one vertex buffer, two constant-buffer matrices, four texels, and a far cube the depth buffer kept out"
    fi
fi

echo
if [ $fails -ne 0 ]; then echo "d3d11: FAIL"; exit 1; fi
echo "d3d11: ok"
