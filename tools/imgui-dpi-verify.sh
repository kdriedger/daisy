#!/bin/bash
# imgui-dpi-verify.sh: prove the nice-font build renders crisp text at 1.5x, offscreen.
#
# The claim under test is the one that has no screenshot in it: a DPI-aware program is handed real
# pixels and bakes the font at 24 px for a 1.5x screen, so the glyphs land 1:1 - where a DPI-unaware
# one draws 16 px and the compositor stretches those 16 px across 24, which reads as mush.
#
# Three captures, one compositor absent:
#   * nice exe, DAISY_DPI=1.5   -> a 1920x1200 frame: the window main.cpp asked for (1280x800) times
#                                  the scale it was told about, with the font rasterised at 24 px.
#   * nice exe, no DAISY_DPI    -> 1280x800, the same program on a 96 dpi session.
#   * the second frame bilinearly stretched to 1920x1200: what Kevin's compositor does to an
#     unaware window, i.e. the blur this build exists to avoid.
#
# Crispness is measured, not eyeballed: variance of the Laplacian, which collapses when an edge is
# smeared over two or three pixels. The gate is a ratio (>= 3x), not a magic absolute number, so it
# survives a change of theme or font.
set -u
cd "$(dirname "$0")/.." || exit 1
W=build/imgui-nice
mkdir -p "$W"
bash tools/imgui_build_nice.sh || exit 1

run() {                                  # run <out.png> [DAISY_DPI]
    rm -f "$W/$1" imgui.ini
    env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen ${2:+DAISY_DPI=$2} \
        DAISY_EVENTS="900:close" DAISY_SHOT="$PWD/$W/$1" \
        timeout 180 tools/gui_run.sh build/win/imgui-dx9-nice.exe > "$W/$1.log" 2>&1
    rc=$?
    rm -f imgui.ini
    return $rc
}
run shot-dpi15.png 1.5 || { echo "FAIL  the 1.5 run exited $rc"; tail -5 "$W/shot-dpi15.png.log"; exit 1; }
run shot-dpi10.png ""  || { echo "FAIL  the 96 dpi run exited $rc"; tail -5 "$W/shot-dpi10.png.log"; exit 1; }

python3 - <<'PY' || exit 1
import sys
from PIL import Image
import numpy as np
W = 'build/imgui-nice/'
crisp = Image.open(W + 'shot-dpi15.png').convert('L')
base  = Image.open(W + 'shot-dpi10.png').convert('L')
print('captures:', base.size, 'at 96 dpi,', crisp.size, 'at 1.5')
if crisp.size != (1920, 1200):
    sys.exit(f'FAIL  the 1.5x frame is {crisp.size}, not (1920, 1200): the program was not told it is on a 144 dpi display')
if base.size != (1280, 800):
    sys.exit(f'FAIL  the 96 dpi frame is {base.size}, not (1280, 800)')
blur = base.resize(crisp.size, Image.BILINEAR)     # what a compositor's upscale does
def lapvar(im):
    a = np.asarray(im, dtype=np.float32)
    lap = 4*a[1:-1,1:-1] - a[:-2,1:-1] - a[2:,1:-1] - a[1:-1,:-2] - a[1:-1,2:]
    return float(lap.var())
c, b = lapvar(crisp), lapvar(blur)
print(f'Laplacian variance: crisp@1.5 {c:.1f}, bilinear-upscaled 96 dpi {b:.1f}  ({c / b:.2f}x)')
if c < 3 * b:
    sys.exit(f'FAIL  the 1.5x frame is only {c / b:.2f}x sharper than an upscale: it is itself upscaled')
print(f'ok    a 1920x1200 frame whose glyphs are {c / b:.2f}x sharper than the same program upscaled')
PY
