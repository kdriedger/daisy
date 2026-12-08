#!/bin/bash
# tests/linux/d3d9/run.sh [f1 f2 f3 f4 g1]: the Direct3D 9-on-Vulkan milestones, headless.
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
IMPL="f1 f2 f3 f4 g1 g2"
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
# and the fixed-function shaders are compiled ahead of time: the device only ever loads the blobs
if command -v glslangValidator > /dev/null; then
    $PY tools/d9v_shaders.py --check > /dev/null || { bad "w64/linux/d9v_spv.inc is stale: run python3 -I tools/d9v_shaders.py"; exit 1; }
fi

# d3d_exe <name> <source> <seconds> [VAR=VALUE ...] -> prints the log, returns its exit code
d3d_exe() {
    local n=$1 src=$2 secs=$3; shift 3
    # src may name more than one file: the f4 rung links a third party's C++ demo with the shim that
    # stands in for the host it was written for, and a build that names one file silently misses the
    # other half (the demo's entry point lives in the shim)
    local -a srcs; read -r -a srcs <<< "$src"
    tools/gui_build.sh "${srcs[@]}" "$X/$n.exe" > "$B/$n.build" 2>&1 || { echo "FAIL  $n: build"; tail -12 "$B/$n.build"; return 90; }
    rm -f "$B/$n.png"
    local rc
    env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen DAISY_SHOT="$B/$n.png" "$@" \
        timeout "$secs" tools/gui_run.sh "$X/$n.exe" > "$B/$n.log" 2>&1; rc=$?
    cat "$B/$n.log"
    return $rc
}

# ---- the shader bake: learn, bake, check - before any frame that uses a shader is judged ---------
# A D3D9 program ships bytecode and the runtime has no shader compiler in it. The learn run records
# the bytecode a program hands to CreateVertexShader/CreatePixelShader; tools/d9v_bake.py turns each
# recording into SPIR-V keyed by a hash of that bytecode, so a build carries the result and a shader
# nobody recorded draws nothing instead of being compiled on the spot. The table is a build artifact
# that lives in the tree, so the gate is exact: a fresh learn run of these fixtures must bake to
# exactly the committed table. A fixture whose shaders changed without re-baking fails here.
if sel f3; then
    echo "== shaders: learn and bake"
    learn=$B/learn
    rm -rf "$learn"; mkdir -p "$learn"
    out=$(d3d_exe f3learn tests/linux/d3d9/f3_cube.c 180 DAISY_LEARN_DIR="$learn" F3_FRAMES=1); rc=$?
    if [ $rc -ne 0 ]; then bad "f3 learn: exit $rc"
    elif ! printf '%s\n' "$out" | grep -q 'learned vertex shader'; then bad "f3 learn: the vertex shader was not recorded"
    elif ! printf '%s\n' "$out" | grep -q 'learned pixel shader'; then bad "f3 learn: the pixel shader was not recorded"
    else ok "f3: both shaders recorded from the bytecode the program shipped"
    fi
    $PY tools/d9v_asm.py --inc tests/linux/d3d9/shaders -o tests/linux/d3d9/f3_shaders.inc --check > /dev/null \
        && ok "f3: f3_shaders.inc is what the .asm assembles to" \
        || bad "f3: f3_shaders.inc is stale: python3 -I tools/d9v_asm.py --inc tests/linux/d3d9/shaders -o tests/linux/d3d9/f3_shaders.inc"
    $PY tools/d9v_bake.py "$learn" -o w64/linux/d9v_bake.inc --check > "$B/bake.log" 2>&1 \
        && ok "f3: w64/linux/d9v_bake.inc is what these shaders bake to" \
        || { bad "f3: w64/linux/d9v_bake.inc is stale: python3 -I tools/d9v_bake.py $learn -o w64/linux/d9v_bake.inc"; sed -n '1,4p' "$B/bake.log"; }
fi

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

# ---- f2: the triangle, through all three ways a program hands over vertices ---------------------
if sel f2; then
    echo "== f2 triangle"
    out=$(d3d_exe f2 tests/linux/d3d9/f2_triangle.c 180); rc=$?
    printf '%s\n' "$out" | tail -4
    if [ $rc -ne 0 ]; then bad "f2: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'f2 ok'; then bad "f2: the program did not report ok"
    elif ! printf '%s\n' "$out" | grep -q 'f2 device 240x160'; then bad "f2: device size"
    else
        $PY tests/linux/gui/pngcheck.py "$B/f2.png" 240x160 \
            solid:4,4,116,44,c81e28 \
            solid:124,4,236,44,1e9e4a \
            sample:119,20,c81e28,0 \
            sample:120,20,1e9e4a,0 \
            sample:12,50,c81e28,30 \
            sample:228,50,1e9e4a,30 \
            sample:120,94,2050c8,30 \
            solid:4,102,236,156,2050c8 \
            && ok "f2: 4 fills landed - UP, a locked vertex buffer, a gradient, and a locked index buffer" \
            || bad "f2: the captured frame does not have the bands the four draws put there"
    fi
fi

# ---- f3: the textured cube, drawn by the program's own vertex and pixel shaders ------------------
# Two cameras of the same fixture: at yaw 0 the front face is exactly x=45..194, y=30..129 and the
# rest of the frame is Clear's colour; at yaw 45 the silhouette is x=14..225, so the pixels the first
# frame calls background are cube in the second. Both must be one of the two checker colours, and in
# both, which is what says the texture arrived through a sampler and the pixel shader's own constant
# (c0 = white) was not zero: a stage that never got its texture or its constants is not this picture.
if sel f3; then
    echo "== f3 textured cube"
    out=$(d3d_exe f3a tests/linux/d3d9/f3_cube.c 180 F3_FRAMES=1); rc=$?
    printf '%s\n' "$out" | tail -4
    if [ $rc -ne 0 ]; then bad "f3 yaw 0: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'f3 ok'; then bad "f3 yaw 0: the program did not report ok"
    elif ! printf '%s\n' "$out" | grep -q 'f3 drew 1 frames'; then bad "f3 yaw 0: wrong frame count"
    else
        $PY tests/linux/gui/pngcheck.py "$B/f3a.png" 240x160 \
            solid:0,0,45,160,101820 \
            solid:195,0,240,160,101820 \
            sample:25,80,101820,0 \
            sample:215,80,101820,0 \
            count:46,31,194,129,e04020,7000 \
            count:46,31,194,129,2040e0,7000 \
            && ok "f3 yaw 0: the front face is the checker, sampled through the pixel shader" \
            || bad "f3 yaw 0: the frame is not a textured front face on Clear's colour"
    fi

    out=$(d3d_exe f3b tests/linux/d3d9/f3_cube.c 180 F3_FRAMES=2); rc=$?
    printf '%s\n' "$out" | tail -4
    if [ $rc -ne 0 ]; then bad "f3 yaw 45: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'f3 ok'; then bad "f3 yaw 45: the program did not report ok"
    elif ! printf '%s\n' "$out" | grep -q 'f3 drew 2 frames'; then bad "f3 yaw 45: wrong frame count"
    else
        $PY tests/linux/gui/pngcheck.py "$B/f3b.png" 240x160 \
            solid:0,0,14,160,101820 \
            solid:226,0,240,160,101820 \
            sample:20,80,e04020,0 \
            sample:220,80,2040e0,0 \
            count:0,0,240,160,e04020,10000 \
            count:0,0,240,160,2040e0,10000 \
            && ok "f3 yaw 45: the second frame is the cube turned, wider than the first by the matrix" \
            || bad "f3 yaw 45: the frame did not change the way the transform says it must"
    fi
fi

# ---- f4: a third party's own D3D9 program, built from source, drawn by the fixed-function path ----
# The demo is not ours: it is a WebGL-era cube that talks to a device through SetTransform/SetFVF, a
# managed vertex buffer, an index buffer and a 64x64 procedural checker, and the only code we supply
# is the shim standing in for the browser host it was written for. So this frame is evidence for a
# program nobody here wrote, which is what the rung is for.
#
# What the frame must be, at the one angle F4_FRAMES=1 reaches: a cube at x 235..559, y 138..482 of
# 800x600 - the demo's own world rotation of 0.02, then its LookAtLH eye at (0,3,-5) and its 45-degree
# perspective. Two checker colours are exact and both must be present in quantity, because that pair
# is what a texture sampled through a sampler and modulated by the vertex colour looks like; a cube
# that lost its transform fills the frame with one of them, and a frame that lost its texture is a
# flat quad of neither. Everything outside the silhouette is Clear's navy, which is what pins the
# transform: the cube in the wrong place is the failure this rung was opened for.
if sel f4; then
    echo "== f4 third-party demo"
    out=$(d3d_exe f4 "tests/linux/d3d9/third_party/rotating-cube/main.cpp tests/linux/d3d9/third_party/shim/f4_shim.cpp" 180 F4_FRAMES=1); rc=$?
    printf '%s\n' "$out" | tail -4
    if [ $rc -ne 0 ]; then bad "f4: exit $rc"
    elif ! printf '%s\n' "$out" | grep -q 'Fallback to procedural texture'; then bad "f4: the demo did not report taking its own texture fallback"
    elif ! printf '%s\n' "$out" | grep -qx 'f4: ran 1 frame(s)'; then bad "f4: the shim did not run the demo's frame loop once"
    else
        $PY tests/linux/gui/pngcheck.py "$B/f4.png" 800x600 \
            solid:0,0,235,600,000040 \
            solid:560,0,800,600,000040 \
            solid:0,483,800,600,000040 \
            sample:400,300,800020,0 \
            count:235,138,560,483,800020,20000 \
            count:235,138,560,483,8080a0,20000 \
            && ok "f4: the demo's cube is where its own matrices put it, both checker colours present" \
            || bad "f4: the frame is not the third party demo's cube at the place its matrices name"
    fi
fi

# ---- g1: Dear ImGui's DX9 example, upstream source unmodified, driven headless --------------------
# Every rung above is a program written here, which means each of them was written by someone who
# knew what this runtime does. This one was not. It is Dear ImGui v1.93.1's
# examples/example_win32_directx9, built straight from the tag by tools/imgui_build.sh, and it
# arrives with a renderer's assumptions already baked in: one state block captured and applied per
# draw list, pre-transformed vertices through D3DFVF_XYZRHW, an A8B8G8R8 font atlas, and a message
# loop that ends when its window does. A frame drawn correctly here is evidence about a program
# nobody in this repository wrote.
#
# Two runs, because the second one carries the interesting pixels. The first closes the window at
# 300 ms and must *exit on its own*: PeekMessage handing WM_QUIT over more than once never gives the
# program an empty queue, its inner loop never ends, and this rung's timeout kills it instead. The
# second clicks the demo window's checkbox and the demo window must be gone afterwards while the
# window that stays is still drawing - input reached Dear ImGui and the frame after it is the new
# frame. Client (76,113) is desktop (176,213) because the example creates its window at 100,100.
# ---- g2: pointer input reaches the widget under the pointer, not one window-origin away ----------
# The bug a hand on the machine reported: a window the compositor placed somewhere other than where
# its program asked had its clicks mapped as if the client area started at the desktop origin, so
# every click landed one origin up and to the left and the right and bottom of the window went dead.
# Offscreen cannot be in that state by itself - the driver honours SetWindowPosition exactly - so
# DAISY_WIN_ORIGIN states it. The same click coordinates must reach the same widget either way: that
# is what the `same` against the (0,0) frame says, and the fps readout is the one row a program's own
# arithmetic moves, so it is held out of both boxes.
if sel g2; then
    echo "== g2 input routing"
    G2IMG=$(pwd)/build/linux/gui/gui-imgui-dx9/gui-imgui-dx9
    G2ABS=$(pwd)/$B
    bash tools/imgui_build.sh > "$B/g2.build" 2>&1
    if ! grep -q 'upstream source, unmodified' "$B/g2.build"; then
        bad "g2: the example did not build"; tail -12 "$B/g2.build"
    elif ! DAISY_BUILD_ONLY=1 tools/gui_run.sh "$X/imgui-dx9.exe" > "$B/g2.link" 2>&1; then
        bad "g2: the example did not link"; tail -12 "$B/g2.link"
    else
        rm -f "$B"/g2_*.png "$B/imgui.ini"      # the example saves its window layout beside itself
        ( cd "$B" && env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen \
              DAISY_SHOT="$G2ABS/g2_click0.png" DAISY_EVENTS="400:move:176,213 450:down 520:up 700:close" \
              timeout -s KILL 60 "$G2IMG" > g2_click0.log 2>&1 )
        rc0=$?
        rm -f "$B/imgui.ini"
        ( cd "$B" && env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen \
              DAISY_WIN_ORIGIN=140,70 DAISY_SHOT="$G2ABS/g2_click140.png" \
              DAISY_EVENTS="400:cmove:76,113 450:cdown 520:cup 700:close" \
              timeout -s KILL 60 "$G2IMG" > g2_click140.log 2>&1 )
        rc1=$?
        rm -f "$B/imgui.ini"
        ( cd "$B" && env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen \
              DAISY_WIN_ORIGIN=140,70 DAISY_SHOT="$G2ABS/g2_drag0.png" DAISY_EVENTS="700:close" \
              timeout -s KILL 60 "$G2IMG" > g2_drag0.log 2>&1 )
        rc2=$?
        rm -f "$B/imgui.ini"
        ( cd "$B" && env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen \
              DAISY_WIN_ORIGIN=140,70 DAISY_SHOT="$G2ABS/g2_drag1.png" \
              DAISY_EVENTS="300:move:340,158 350:down 500:move:740,470 550:up 700:close" \
              timeout -s KILL 60 "$G2IMG" > g2_drag1.log 2>&1 )
        rc3=$?
        rm -f "$B/imgui.ini"
        if [ $rc0 -ne 0 ] || [ $rc1 -ne 0 ] || [ $rc2 -ne 0 ] || [ $rc3 -ne 0 ]; then
            bad "g2: a run did not exit ($rc0/$rc1/$rc2/$rc3)"
        # g2_click0 comes from the scripted *desktop* lane (a hand at a place on the desk); g2_click140
        # uses the c-prefixed verbs, which carry the client-space point SDL's own events carry, with the
        # compositor having put the window at (140,70) instead of where the program asked. Both have to
        # toggle the same checkbox: 76,113 is the client point the desktop click at 176,213 reaches when
        # the program's own window sits at (100,100).
        elif ! $PY tests/linux/gui/pngcheck.py "$B/g2_click140.png" 1280x800 \
                --against="$B/g2_click0.png" \
                same:0,0,1280,215,200 \
                same:0,235,1280,800,200 \
                solid:700,60,1100,240,728c99,1 \
                grey:68,64,386,230,150 \
                > "$B/g2_click.check"; then
            bad "g2 click: the click did not reach the same widget with the compositor having put the window at 140,70"
            sed 's/^/    /' "$B/g2_click.check"
        else
            ok "g2 click: the same widget was hit where the program placed the window and at 140,70"
        fi
        if ! $PY tests/linux/gui/pngcheck.py "$B/g2_drag1.png" 1280x800 \
                --against="$B/g2_drag0.png" \
                changed:420,360,840,580,5000 \
                > "$B/g2_drag.check"; then
            bad "g2 drag: the hello window's title bar did not move it from 59,78 to 459,390"
            sed 's/^/    /' "$B/g2_drag.check"
        else
            ok "g2 drag: dragging the title bar moved the window by the pointer's own delta"
        fi
    fi
fi

if sel g1; then
    echo "== g1 dear imgui dx9 example"
    G1IMG=$(pwd)/build/linux/gui/gui-imgui-dx9/gui-imgui-dx9
    BABS=$(pwd)/$B
    bash tools/imgui_build.sh > "$B/g1.build" 2>&1
    if ! grep -q 'upstream source, unmodified' "$B/g1.build"; then
        bad "g1: the example did not build"; tail -12 "$B/g1.build"
    elif ! DAISY_BUILD_ONLY=1 tools/gui_run.sh "$X/imgui-dx9.exe" > "$B/g1.link" 2>&1; then
        bad "g1: the example did not link"; tail -12 "$B/g1.link"
    else
        # the example writes imgui.ini beside its working directory, so it runs with $B as one
        rm -f "$B/g1_open.png" "$B/g1_click.png"
        ( cd "$B" && env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen \
              DAISY_SHOT="$BABS/g1_open.png" DAISY_EVENTS="300:close" \
              timeout -s KILL 60 "$G1IMG" > g1_open.log 2>&1 )
        rc=$?
        ( cd "$B" && env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen \
              DAISY_SHOT="$BABS/g1_click.png" DAISY_EVENTS="400:move:176,213 450:down 520:up 700:close" \
              timeout -s KILL 60 "$G1IMG" > g1_click.log 2>&1 )
        rc2=$?
        if [ $rc -ne 0 ]; then
            bad "g1 open: exit $rc - the message loop did not end when the window closed"
        elif [ $rc2 -ne 0 ]; then
            bad "g1 click: exit $rc2"
        elif ! $PY tests/linux/gui/pngcheck.py "$B/g1_open.png" 1280x800 \
                diff:700,60,1100,240,728c99,30000 \
                grey:68,64,386,230,200 \
                > "$B/g1_open.check"; then
            bad "g1 open: the frame is not Dear ImGui's demo window over Clear's colour"
            sed 's/^/    /' "$B/g1_open.check"
        else
            ok "g1 open: the demo window drew, its text is neutral rather than one channel of the atlas"
        fi
        if [ $rc2 -eq 0 ] && ! $PY tests/linux/gui/pngcheck.py "$B/g1_click.png" 1280x800 \
                solid:700,60,1100,240,728c99,1 \
                grey:68,64,386,230,150 \
                > "$B/g1_click.check"; then
            bad "g1 click: the demo window is still there after its checkbox was clicked"
            sed 's/^/    /' "$B/g1_click.check"
        elif [ $rc2 -eq 0 ]; then
            ok "g1 click: the click closed the demo window and the other window still drew"
        fi
    fi
fi

exit $fails
