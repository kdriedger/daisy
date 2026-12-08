#!/bin/bash
# imgui_build_nice.sh [out.exe]: Dear ImGui's DX9 example, with a real font instead of the 13 px
# bitmap one it selects when nothing is loaded.
#
# imgui-dx9.exe stays exactly as imgui_build.sh makes it - upstream source, unmodified - because
# that is what rung g1 is for: a third party's bytes, not ours. This is the other rung: the same
# program with the one change a user would make first, a TrueType face at the size the display is
# actually drawing. Two lines differ from upstream main.cpp and they are the two below the marker:
#
#   * io.Fonts->AddFontFromMemoryCompressedTTF(roboto, ..., 16.0f * main_scale) replaces the
#     commented-out AddFontFromFileTTF, so the face is embedded and the program still opens no file;
#   * the same base size is handed to the style, so metrics and glyphs agree.
#
# It also carries a manifest (tools/imgui-nice.manifest, compiled to a resource object by llvm-rc)
# declaring dpiAwareness PerMonitorV2. That is the other half of the fix: without a declaration the
# process is DPI-unaware, main_scale is 1.0 on a 1.5x screen, the 16 px font is drawn at 16 px and
# the compositor stretches those pixels across 24 - blur. With it, GetDpiForMonitor answers 144,
# the window is 1.5x in real pixels, the font is baked at 24 px, and the glyphs land 1:1. imgui-dx9.exe
# keeps no manifest on purpose: it is the third party's bytes, which is what rung g1 judges.
# tools/imgui-dpi-verify.sh renders both and measures the difference (Laplacian variance, >= 3x).
#
# Roboto-Medium.ttf rides along in Dear ImGui's own tree (misc/fonts), compressed by Dear ImGui's
# own binary_to_compressed_c, so the atlas the runtime has to upload is the same shape as the one
# the stock example builds - only bigger and with curves that need the texture, not a bitmap blit.
set -eu
cd "$(dirname "$0")/.." || exit 1
I=${DAISY_IMGUI_DIR:-$HOME/src/daisy-targets/imgui}
out=${1:-build/win/imgui-dx9-nice.exe}
W=build/imgui-nice
[ -f "$I/imgui.cpp" ] || { echo "no Dear ImGui checkout at $I (set DAISY_IMGUI_DIR)"; exit 2; }
[ -f "$I/misc/fonts/Roboto-Medium.ttf" ] || { echo "no Roboto-Medium.ttf under $I/misc/fonts"; exit 2; }
mkdir -p "$W" "$(dirname "$out")"

# the compressed face, by Dear ImGui's own tool (host build, never part of the PE)
if [ ! -f "$W/roboto_medium.h" ] || [ "$I/misc/fonts/Roboto-Medium.ttf" -nt "$W/roboto_medium.h" ]; then
    g++ -O1 -o "$W/binary_to_compressed_c" "$I/misc/fonts/binary_to_compressed_c.cpp"
    "$W/binary_to_compressed_c" "$I/misc/fonts/Roboto-Medium.ttf" roboto_medium > "$W/roboto_medium.h"
    echo "embedded $(stat -c %s "$I/misc/fonts/Roboto-Medium.ttf") bytes of Roboto-Medium"
fi

# the one patched translation unit: upstream main.cpp with the font section filled in
python3 - "$I/examples/example_win32_directx9/main.cpp" "$W/main_nice.cpp" <<'PY'
import sys
src, dst = sys.argv[1], sys.argv[2]
s = open(src).read()
old = '''    //io.Fonts->AddFontFromFileTTF("../../misc/fonts/Roboto-Medium.ttf");'''
assert s.count(old) == 1, "font section of upstream main.cpp moved"
new = '''    io.Fonts->AddFontFromMemoryCompressedTTF(roboto_medium_compressed_data,
        roboto_medium_compressed_size, IMGUI_FONT_SIZE * main_scale);   /* nice: embedded Roboto */'''
s = s.replace(old, new)
anchor = '#include "imgui.h"'
assert s.count(anchor) == 1, "include block moved"
s = s.replace(anchor, '#include "roboto_medium.h"                 /* nice: the compressed face */\n'
                      '#define IMGUI_FONT_SIZE 16.0f   /* base size at 96 dpi; main_scale carries the display */\n'
                      + anchor)
open(dst, 'w').write(s)
PY

# the manifest, compiled to a resource object: ID 1 / RT_MANIFEST is what Windows reads before
# main() and what w64/linux/plat.c's lp_dpi_manifest() reads out of the mapped image. llvm-rc makes
# the .res (a resource script is not a PE object), llvm-cvtres turns it into the COFF the MinGW
# linker below takes. /usr/bin/llvm-rc is the same resource compiler MSVC's rc.exe stands in for.
if [ ! -f "$W/imgui-nice.obj" ] || [ tools/imgui-nice.manifest -nt "$W/imgui-nice.obj" ] \
   || [ tools/imgui-nice.rc -nt "$W/imgui-nice.obj" ]; then
    /usr/bin/llvm-rc /fo "$W/imgui-nice.res" /I tools tools/imgui-nice.rc
    llvm-cvtres /out:"$W/imgui-nice.obj" "$W/imgui-nice.res"
    echo "manifest: dpiAwareness PerMonitorV2 + dpiAware true/pm -> $W/imgui-nice.obj"
fi

zig cc -target x86_64-windows-gnu -O1 -fno-exceptions -fno-rtti -Wl,--subsystem,windows \
  -o "$out" tools/imgui_cxxsup.cpp \
  "$W/main_nice.cpp" "$W/imgui-nice.obj" \
  "$I/imgui.cpp" "$I/imgui_draw.cpp" "$I/imgui_tables.cpp" "$I/imgui_widgets.cpp" "$I/imgui_demo.cpp" \
  "$I/backends/imgui_impl_win32.cpp" "$I/backends/imgui_impl_dx9.cpp" \
  -I"$W" -I"$I" -I"$I/backends" -I"$I/examples/example_win32_directx9" \
  -ld3d9 -ldxguid -luser32 -lgdi32 -ldwmapi -limm32
rev=$(git -C "$I" describe --tags --always 2>/dev/null || echo unknown)
echo "built $out from Dear ImGui $rev with embedded Roboto-Medium (one patched TU, main_nice.cpp)"
