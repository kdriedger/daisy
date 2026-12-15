#!/bin/bash
# gui_run.sh <prog.exe> [args]: run a Windows GUI program as native Linux ELF on SDL3.
# Same conversion path as linux_run.sh, plus the Linux user32/gdi32/platform layer and SDL3.
# Env: SDL_VIDEODRIVER=offscreen for headless runs, DAISY_SHOT=frame.png to capture the client
# area, DAISY_EVENTS="100:keydown:0x41 200:keyup:0x41 300:close" to inject input.
set -u
cd "$(dirname "$0")/.." || exit 1
exe=$1; shift || true
[ -f "$exe" ] || { echo "no such program: $exe"; exit 2; }
exe=$(readlink -f "$exe"); name=$(basename "$exe"); name=${name%.*}; name=gui-$name
B=build/linux/gui/$name; PY="python3 -I"
W64SRC="w64/crt.c w64/gap.c w64/ini.c w64/k32.c w64/loader.c w64/natives.c w64/net.c w64/pro.c w64/seh.c w64/shell.c w64/d9_ff.c w64/d9_shader.c w64/dinput.c w64/linux/plat.c w64/linux/u32.c w64/linux/g32.c w64/linux/theme.c w64/linux/audio.c w64/linux/a32.c w64/linux/dsnd.c w64/linux/xinput.c w64/linux/d9v_core.c w64/linux/d9v_api.c w64/linux/d9v_dispatch.c w64/linux/d9v_state.c w64/linux/d9v_dev.c w64/linux/d9v_draw.c w64/linux/d9v_shader.c w64/linux/d9v_thunks.c w64/linux/d11v_api.c w64/linux/d11v_pipe.c w64/linux/d11v_thunks.c w64/linux/d12v.c w64/linux/d12v_pipe.c w64/linux/d12v_thunks.c"
W64FLAGS="-O1 -g -Wno-unused -Wno-format -Wno-empty-body -Iw64 -I. -Ithird_party/vulkan/include -fuse-ld=lld -Wl,-z,now -lpthread -lz -lcrypto -lm -ldl -lvulkan $(pkg-config --cflags --libs sdl3 freetype2 fontconfig)"
mkdir -p "$B" || exit 1

# A program whose preferred base is low (0x400000 is the ordinary Windows default) would land on
# the native runtime's own text, which is linked non-PIE at 0x400000. DAISY_PE_BASE rebases it;
# the PE's relocations are applied at build time, so nothing moves while it runs.
$PY pe2mac/pe64.py build "$exe" prog "$B/prog" --elf ${DAISY_PE_BASE:+--base "$DAISY_PE_BASE"} || exit 1

mods=(); k=0; base=0x200000000
imps=$($PY tools/pe_imports.py "$exe" | awk '{for(i=3;i<=NF;i++) print $i}' | sed 's/:.*//')
for dll in $imps; do
  case $dll in
    KERNEL32.dll|KERNELBASE.dll|ntdll.dll|msvcrt.dll|ucrtbase.dll|api-ms-win-crt-*|USER32.dll|user32.dll|GDI32.dll|gdi32.dll|SHELL32.dll|ADVAPI32.dll|ole32.dll|oleaut32.dll|shlwapi.dll|version.dll|winmm.dll|psapi.dll|iphlpapi.dll|bcrypt.dll|ws2_32.dll|wsock32.dll|comdlg32.dll|COMDLG32.dll|dsound.dll|DSOUND.dll|xinput1_4.dll|XINPUT1_4.dll) continue;;
  esac
  f=$(dirname "$exe")/$dll; [ -f "$f" ] || f=build/msys2/mingw64/bin/$dll
  if [ -f "$f" ]; then
    pfx=mod$k
    $PY pe2mac/pe64.py build "$f" $pfx "$B/$pfx" --base $(printf '0x%x' $((base + k * 0x10000000))) --elf || exit 1
    mods+=("$pfx"); k=$((k + 1))
  else
    echo "note: $dll not found; its functions stay missing stubs"
  fi
done

# DAISY_DLLS="a.dll b.dll": libraries the program opens with LoadLibrary at run time instead of
# importing.  They are converted and linked like an imported one, but the loader starts them
# lazily, so LoadLibrary finds them by name when the program asks.
for dll in ${DAISY_DLLS:-}; do
  f=$(dirname "$exe")/$dll; [ -f "$f" ] || f=build/msys2/mingw64/bin/$dll
  [ -f "$f" ] || { echo "note: $dll not found; it stays missing at run time"; continue; }
  pfx=mod$k
  $PY pe2mac/pe64.py build "$f" $pfx "$B/$pfx" --base $(printf '0x%x' $((base + k * 0x10000000))) --elf || exit 1
  mods+=("$pfx"); k=$((k + 1))
done

{  echo '#include "w64/w64.h"'
  echo 'void w64_prepare(const w64_mod *, int, char **);'
  echo 'extern const w64_mod prog_mod;'
  for m in "${mods[@]}"; do echo "extern const w64_mod ${m}_mod;"; done
  echo 'const w64_mod *const app_mods[] = {'
  for m in "${mods[@]}"; do echo "  &${m}_mod,"; done
  echo '  &prog_mod, 0};'
  echo 'int main(int argc, char **argv) {'
  echo '  w64_init(); w64_prepare(&prog_mod, argc, argv);'
  for m in "${mods[@]}"; do echo "  if (w64_load(&${m}_mod)) return 1;"; done
  echo '  int r = w64_run(&prog_mod, argc, argv); fflush(0); return r; }'
} > "$B/main.c"

imgs=""; for m in "${mods[@]}"; do imgs="$imgs $B/$m.s"; done
$PY tools/lds_gen.py "$B/daisy.lds" $B/*.s $B/*.flags 2>/dev/null || $PY tools/lds_gen.py "$B/daisy.lds" $B/*.s || exit 1
if ! clang -no-pie -Wl,-T,"$B/daisy.lds" -o "$B/$name" "$B/main.c" $W64SRC w64/seh.s \
    "$B/prog.s" $imgs $W64FLAGS 2> "$B/link.err"; then
  echo "FAIL  link"; grep -E "error|undefined" "$B/link.err" | head -12; exit 1
fi
[ -n "${W64_ROOT:-}" ] && export W64_ROOT
# DAISY_BUILD_ONLY=1 stops after the link: a run of the program is a separate, time-bounded thing
# (tests/linux/gui/run.sh and the g1 gate run it themselves), and a build that also executes the
# program cannot be timed or cancelled by whoever called it.
[ -n "${DAISY_BUILD_ONLY:-}" ] && exit 0
exec "$B/$name" "$@"
