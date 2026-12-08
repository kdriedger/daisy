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
IMPL="h1 h2 h3 h4"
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

# ---- h4: the Dear ImGui DirectX 11 example, clicked and dragged -------------------------------
# The first three rungs are fixtures written to ask one question each. This is the specimen: an
# upstream program, unmodified, whose own backends/imgui_impl_dx11.cpp compiles its shaders through
# D3DCompile and whose vertex shader reads a cbuffer matrix the way D3D packs one - column by
# column, so each clip-space component is a dot product across all four registers rather than with
# one. Nothing but a real program says that out loud, which is why h4 is it and not a fourth fixture.
#
# The four lanes are g1/g2's, on the dx11 build: one frame per question, judged against the frame
# the same program rendered before the input.  DAISY_WIN_ORIGIN puts the compositor somewhere other
# than where the program asked, so the pointer verbs used are the c-prefixed ones - SDL's own
# client-space points - and a click that lands one window-origin away cannot pass.
if sel h4; then
    echo "== h4 dear imgui dx11 example"
    H4IMG=$(pwd)/build/linux/gui/gui-imgui-dx11/gui-imgui-dx11
    H4ABS=$(pwd)/$B
    bash tools/imgui_build.sh --dx11 > "$B/h4.build" 2>&1
    if ! grep -q 'upstream source, unmodified' "$B/h4.build"; then
        bad "h4: the example did not build"; tail -12 "$B/h4.build"
    elif ! DAISY_BUILD_ONLY=1 tools/gui_run.sh "$X/imgui-dx11.exe" > "$B/h4.link" 2>&1; then
        bad "h4: the example did not link"; tail -12 "$B/h4.link"
    else
        rm -f "$B"/h4_*.png "$B/imgui.ini"     # the example saves its window layout beside itself
        h4_run() {   # h4_run <png> <events> [VAR=VALUE ...] -> exits with the program's code
            local png=$1 ev=$2; shift 2
            rm -f "$B/imgui.ini"
            ( cd "$B" && env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen \
                  DAISY_WIN_ORIGIN=140,70 DAISY_SHOT="$H4ABS/$png" DAISY_EVENTS="$ev" "$@" \
                  timeout -s KILL 90 "$H4IMG" > "${png%.png}.log" 2>&1 )
        }
        h4_run h4_open.png "700:close" DAISY_D3D_TRACE=1; r0=$?
        h4_run h4_click.png "400:cmove:76,113 450:cdown 520:cup 700:close"; r1=$?
        h4_run h4_drag0.png "700:close"; r2=$?
        h4_run h4_drag1.png "300:cmove:200,88 350:cdown 500:cmove:600,400 550:cup 700:close"; r3=$?
        rm -f "$B/imgui.ini"
        if [ $r0 -ne 0 ] || [ $r1 -ne 0 ] || [ $r2 -ne 0 ] || [ $r3 -ne 0 ]; then
            bad "h4: a run did not exit ($r0/$r1/$r2/$r3)"
        # The trace is where the program's own shaders show up: bytes that came from the bake and a
        # SPIR-V module found for them, then a pipeline with the example's three-element layout.
        elif ! grep -q 'CreateVertexShader: .*, [0-9]* words of SPIR-V' "$B/h4_open.log"; then
            bad "h4: the example's vertex shader never reached the bake"; grep -m3 'D3DCompile\|CreateVertexShader' "$B/h4_open.log"
        elif ! grep -q 'CreatePixelShader: .*, [0-9]* words of SPIR-V' "$B/h4_open.log"; then
            bad "h4: the example's pixel shader never reached the bake"; grep -m3 'CreatePixelShader' "$B/h4_open.log"
        elif ! grep -q 'pipeline .*3 element(s), topology 4' "$B/h4_open.log"; then
            bad "h4: no pipeline over the example's input layout"
        elif ! grep -q 'DrawIndexed:' "$B/h4_open.log"; then
            bad "h4: the example never issued an indexed draw"
        elif [ ! -f "$B/h4_open.png" ] || [ ! -f "$B/h4_click.png" ] \
             || [ ! -f "$B/h4_drag0.png" ] || [ ! -f "$B/h4_drag1.png" ]; then
            bad "h4: a frame was not written"
        # The open frame: the demo window is a wall of dark pixels on the right, and the hello
        # window's glyphs are neutral grey - which is the font atlas arriving with all three of its
        # colour channels, not a single-channel R8 texture sampled as (r,0,0,1).
        elif ! $PY tests/linux/gui/pngcheck.py "$B/h4_open.png" 1280x800 \
                diff:800,120,1200,300,738c99,20000 \
                grey:208,134,526,300,150 \
                solid:0,760,1280,800,738c99,1 > "$B/h4_open.px" 2>&1; then
            bad "h4: the example's first frame is not two windows on its clear colour"
            sed -n '1,6p' "$B/h4_open.px"
        # The click: 76,113 in the client area is the demo window's checkbox.  One click later the
        # demo window is gone from the right and the hello window is still there, which the same
        # point could not have produced had the pointer been mapped one origin away.
        elif ! $PY tests/linux/gui/pngcheck.py "$B/h4_click.png" 1280x800 \
                solid:800,120,1200,300,738c99,1 \
                grey:208,134,526,300,150 \
                diff:200,140,560,320,738c99,8000 > "$B/h4_click.px" 2>&1; then
            bad "h4: the click did not close the demo window"
            sed -n '1,6p' "$B/h4_click.px"
        # The drag: the pointer takes the hello window's title bar from 200,88 to 600,400 in client
        # space and the window follows by the pointer's own delta, so the difference between the two
        # frames has to be where the window now is.
        elif ! $PY tests/linux/gui/pngcheck.py "$B/h4_drag1.png" 1280x800 \
                --against="$B/h4_drag0.png" \
                changed:420,360,840,580,5000 > "$B/h4_drag.px" 2>&1; then
            bad "h4: dragging the title bar did not move the window by the pointer's delta"
            sed -n '1,6p' "$B/h4_drag.px"
        else ok "h4: the Dear ImGui dx11 example's own shaders, clicked and dragged"
        fi
    fi
fi

echo
if [ $fails -ne 0 ]; then echo "d3d11: FAIL"; exit 1; fi
echo "d3d11: ok"
