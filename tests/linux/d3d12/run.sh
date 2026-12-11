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
IMPL="i1 i2 i3 i4_imgui"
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

# ---- i3: a textured cube - root constants, an SRV table, a static sampler, a depth buffer ------
# One vertex buffer, two draws, and only the sixteen constants in root parameter 0 change between
# them: the two cubes differ in size and place because those words arrived in the vertex shader.
# The far cube is drawn second and is wider than the near one, so white where its rim shows past
# the near cube and no white inside it is a depth test that rejected fragments, not a draw order
# that happened to look right.  The four texels of the near cube's face are the 2x2 texture that
# was copied out of a row-pitched upload buffer at 256 bytes a row.
if sel i3; then
    echo "== i3 textured cube, root constants and depth"
    out=$(d12_exe i3 tests/linux/d3d12/i3_cube.c 180); rc=$?
    printf '%s\n' "$out" | tail -10
    if [ $rc -ne 0 ]; then bad "i3: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx "i3 ok"; then bad "i3: no 'i3 ok'"
    elif ! printf '%s\n' "$out" | grep -Eq "^i3 root signature [1-9][0-9]* bytes, 2 parameter\(s\)$"; then bad "i3: root signature"
    elif ! printf '%s\n' "$out" | grep -Eq "^i3 pipeline vs [1-9][0-9]* bytes ps [1-9][0-9]* bytes$"; then bad "i3: pipeline state"
    elif ! printf '%s\n' "$out" | grep -qx "i3 depth 240 x 160 format 40"; then bad "i3: depth target"
    elif ! printf '%s\n' "$out" | grep -Eq "^i3 vertex buffer 720 bytes, stride 20, at [1-9a-f][0-9a-f]*$"; then bad "i3: vertex buffer"
    elif ! printf '%s\n' "$out" | grep -qx "i3 textures 2x2 and 1x1, nearest"; then bad "i3: textures"
    elif ! printf '%s\n' "$out" | grep -qx "i3 drew 36 vertices twice on 2 buffers"; then bad "i3: draws"
    elif ! printf '%s\n' "$out" | grep -qx "i3 indexed draw 36 x 16-bit indices"; then bad "i3: indexed draw"
    elif ! $PY tests/linux/gui/pngcheck.py "$B/i3.png" 240x160 \
            solid:0,0,240,40,101820 solid:0,0,80,160,101820 \
            solid:82,42,158,56,ffffff solid:82,56,96,104,ffffff \
            solid:96,56,120,80,ff0000 solid:120,56,144,80,00ff00 \
            solid:96,80,120,104,0000ff solid:120,80,144,104,ffff00 \
            absent:96,56,144,104,ffffff,0 > "$B/i3.px" 2>&1; then
        bad "i3: the cubes, the texels or the depth test are not where the program put them"
        sed -n '1,12p' "$B/i3.px"
    else ok "i3 textured cube from root constants, an SRV table, a static sampler and a depth buffer"
    fi
fi

# ---- i4: Dear ImGui's DX12 example, upstream source unmodified, headless ----------------------
# Every rung above is a fixture written here, by someone who knew what this runtime does. This one
# was not: it is Dear ImGui v1.93.1's examples/example_win32_directx12, built straight from the tag
# by tools/imgui_build.sh --dx12, and its own back end records the frame through a root signature
# whose parameter 0 is sixteen 32-bit constants (the projection matrix), a descriptor table for the
# font atlas, and a static sampler.  The example compiles its two shaders from HLSL text at run
# time, and D3DCompile is answered from the bake, so nothing is compiled while the program runs.
#
# The judged frame is the one the window closes on: exit 0 means the message loop ended by itself
# and the shutdown released every buffer it made (a resource freed twice aborts there), and the
# pixels are the demo window over the example's clear colour - the same two windows the DX9 rung
# (g1) draws, because it is the same Dear ImGui version, not merely some non-clear pixels.
if sel i4_imgui; then
    echo "== i4 dear imgui dx12 example"
    I4IMG=$(pwd)/build/linux/gui/gui-imgui-dx12/gui-imgui-dx12
    I4ABS=$(pwd)/$B
    bash tools/imgui_build.sh --dx12 "$X/imgui-dx12.exe" > "$B/i4.build" 2>&1
    if ! grep -q 'upstream source, unmodified' "$B/i4.build"; then
        bad "i4: the example did not build"; tail -12 "$B/i4.build"
    elif ! DAISY_BUILD_ONLY=1 tools/gui_run.sh "$X/imgui-dx12.exe" > "$B/i4.link" 2>&1; then
        bad "i4: the example did not link"; tail -12 "$B/i4.link"
    else
        rm -f "$B/i4.png" "$B/imgui.ini"     # the example saves its window layout beside itself
        ( cd "$B" && env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen \
              DAISY_D3D_TRACE=1 DAISY_SHOT="$I4ABS/i4.png" DAISY_EVENTS="2000:close" \
              timeout -s KILL 90 "$I4IMG" > i4.log 2>&1 )
        rc=$?
        rm -f "$B/imgui.ini"
        if [ $rc -ne 0 ]; then
            bad "i4: exit $rc - the message loop or the shutdown did not finish"
        elif ! grep -q 'D3DCompile hash .* from the bake (im_vs.dxil' "$B/i4.log"; then
            bad "i4: the example's vertex shader never reached the bake"
        elif ! grep -q 'D3DCompile hash .* from the bake (im_ps.dxil' "$B/i4.log"; then
            bad "i4: the example's pixel shader never reached the bake"
        elif ! grep -q 'draw indexed' "$B/i4.log"; then
            bad "i4: the example never issued an indexed draw"
        elif ! $PY tests/linux/gui/pngcheck.py "$B/i4.png" 1280x800 \
                diff:0,0,1280,800,738c99,100000 \
                grey:68,64,386,230,200 \
                solid:0,760,1280,800,738c99,1 > "$B/i4.px" 2>&1; then
            bad "i4: the demo window is not drawn over the example's clear colour"
            sed -n '1,6p' "$B/i4.px"
        else ok "i4 Dear ImGui's DX12 example: root constants, a font SRV table and a static sampler drew the demo window, and the program exited on its own"
        fi
    fi
fi

exit $fails
