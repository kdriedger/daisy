#!/bin/bash
# linux_run.sh [options] <prog.exe> [args]: convert a Windows x64 program and its non-system DLLs to
# native Linux ELF, link them with the w64 runtime, and run them. No Wine, no emulator, no JIT.
# Exit code is the program's.
#
# A console program (PE subsystem 3) runs with the console runtime. A GUI program (subsystem 2) is
# routed to tools/gui_run.sh, which links the same runtime plus the Linux user32/gdi32/winmm/dsound/
# xinput layer on SDL3. Options, all optional, all before the exe:
#   --windowed              open a real window (SDL picks wayland/x11); the default when a display is
#                           reachable
#   --offscreen             SDL_VIDEODRIVER=offscreen: no window, the frame still renders
#   --shot FILE             write the last frame to FILE as a PNG (offscreen runs keep one this way)
#   --events "SPEC"         inject input, e.g. "200:keydown:0x41 300:move:100,90 400:close"
#   --audio-device NAME     DAISY_AUDIO_DEVICE: play through the SDL playback device whose name
#                           contains NAME (case-insensitive); default device when unset or no match
#   --gui | --console       force the subsystem instead of reading it from the PE header
#   --events/--shot/--audio-device also apply to a GUI run started from an existing environment.
# Env kept as-is: SDL_VIDEODRIVER, SDL_AUDIODRIVER, SDL_AUDIO_DISK_OUTPUT_FILE, DAISY_* .
#   W64_ROOT=dir   chdir there before the program starts (w64_prepare), like the Mac runner
set -u
# no core dumps: a crashing fixture is a normal part of these tests and must not turn into a
# crash notice on the desktop
ulimit -c 0 2>/dev/null || true
cd "$(dirname "$0")/.." || exit 1

mode=""; shot=""; events=""; adev=""; force=""
while [ $# -gt 0 ]; do
  case $1 in
    --windowed)  mode=windowed; shift;;
    --offscreen) mode=offscreen; shift;;
    --shot)      [ $# -ge 2 ] || { echo "--shot needs a file"; exit 2; }; shot=$2; shift 2;;
    --events)    [ $# -ge 2 ] || { echo "--events needs a spec"; exit 2; }; events=$2; shift 2;;
    --audio-device) [ $# -ge 2 ] || { echo "--audio-device needs a name"; exit 2; }; adev=$2; shift 2;;
    --gui)       force=gui; shift;;
    --console)   force=console; shift;;
    --)          shift; break;;
    -h|--help)   sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'; exit 0;;
    -*)          echo "unknown option: $1"; exit 2;;
    *)           break;;
  esac
done
exe=${1:-}; [ -n "$exe" ] || { echo "usage: $0 [options] <prog.exe> [args]"; exit 2; }
shift || true
[ -f "$exe" ] || { echo "no such program: $exe"; exit 2; }
exe=$(readlink -f "$exe"); name=$(basename "$exe"); name=${name%.*}

# GUI or console? The PE optional header says so: subsystem 2 is WINDOWS, 3 is CONSOLE.
sub=3
if [ -z "$force" ]; then
  sub=$(python3 -I - "$exe" <<'PY'
import struct, sys
d = open(sys.argv[1], 'rb').read()
try:
    pe = struct.unpack('<I', d[0x3c:0x40])[0]
    print(struct.unpack('<H', d[pe + 0x5c:pe + 0x5e])[0] if d[pe:pe + 4] == b'PE\0\0' else 3)
except Exception:
    print(3)
PY
)
elif [ "$force" = gui ]; then sub=2; fi

if [ "$sub" = 2 ]; then
  if [ -z "$mode" ]; then
    if [ -n "${WAYLAND_DISPLAY:-}${DISPLAY:-}" ]; then mode=windowed; else mode=offscreen; fi
  fi
  if [ "$mode" = offscreen ]; then
    export SDL_VIDEODRIVER=offscreen
    shot=${shot:-build/linux/gui/$(basename "$exe").png}
    echo "linux_run: GUI program, offscreen (no window), frame -> $shot"
  else
    echo "linux_run: GUI program, windowed on ${WAYLAND_DISPLAY:+wayland $WAYLAND_DISPLAY}${WAYLAND_DISPLAY:-${DISPLAY:+x11 $DISPLAY}}"
  fi
  [ -n "$shot" ]   && export DAISY_SHOT="$shot"
  [ -n "$events" ] && export DAISY_EVENTS="$events"
  [ -n "$adev" ]   && export DAISY_AUDIO_DEVICE="$adev"
  exec tools/gui_run.sh "$exe" "$@"
fi

# A console-subsystem image that still imports user32/gdi32 was built without the GUI subsystem bit;
# the console runtime does not link the SDL platform layer, so its window calls would all be stubs.
imp=$(python3 -I tools/pe_imports.py "$exe" 2>/dev/null | awk '{for(i=3;i<=NF;i++) print tolower($i)}')
case "$imp" in
  *user32*|*gdi32*) echo "note: console-subsystem image that imports user32/gdi32 - add --gui to run it on the GUI runtime" ;;
esac

B=build/linux/run/$name; PY="python3 -I"
W64SRC="w64/crt.c w64/gap.c w64/ini.c w64/k32.c w64/loader.c w64/natives.c w64/net.c w64/pro.c w64/seh.c w64/shell.c w64/d9_ff.c w64/d9_shader.c w64/dinput.c"
W64FLAGS="-O1 -g -Wno-unused -Wno-format -Iw64 -I. -fuse-ld=lld -Wl,-z,now -lpthread -lz -lcrypto -lm -ldl"
mkdir -p $B || exit 1

# 1. the program keeps its preferred base; every converted DLL gets its own high base
$PY pe2mac/pe64.py build "$exe" prog $B/prog --elf || exit 1

# 2. DLLs it imports that the runtime does not carry natively: convert each one found next
#    to the program or in the msys2 cache; anything not found stays a missing stub
mods=(); smods=(); k=0; base=0x200000000
imps=$($PY tools/pe_imports.py "$exe" | awk '{for(i=3;i<=NF;i++) print $i}' | sed 's/:.*//')
for dll in $imps; do
  case $dll in
    KERNEL32.dll|KERNELBASE.dll|ntdll.dll|msvcrt.dll|ucrtbase.dll|api-ms-win-crt-*|USER32.dll|user32.dll|GDI32.dll|gdi32.dll|SHELL32.dll|ADVAPI32.dll|ole32.dll|oleaut32.dll|shlwapi.dll|version.dll|winmm.dll|psapi.dll|iphlpapi.dll|bcrypt.dll|ws2_32.dll|wsock32.dll|comdlg32.dll|COMDLG32.dll) continue;;
  esac
  f=$(dirname "$exe")/$dll; [ -f "$f" ] || f=build/msys2/mingw64/bin/$dll
  if [ -f "$f" ]; then
    pfx=mod$k
    $PY pe2mac/pe64.py build "$f" $pfx $B/$pfx --base $(printf '0x%x' $((base + k * 0x10000000))) --elf || exit 1
    mods+=("$pfx"); k=$((k + 1))
  else
    echo "note: $dll not found; its functions stay missing stubs"
  fi
done

# 3. the host main: the module table (loader.c defers what the program does not import) and
#    a plain console entry - program last, like exe_main.c on the Mac
{  echo '#include "w64/w64.h"'
  echo 'void w64_prepare(const w64_mod *, int, char **);   /* w64.h does not declare it */'
  echo 'extern const w64_mod prog_mod;'
  for m in "${mods[@]}"; do echo "extern const w64_mod ${m}_mod;"; done
  echo 'const w64_mod *const app_mods[] = {'
  for m in "${mods[@]}"; do echo "  &${m}_mod,"; done
  echo '  &prog_mod, 0};'
  echo 'int main(int argc, char **argv) {'
  echo '  w64_init(); w64_prepare(&prog_mod, argc, argv);'
  for m in "${mods[@]}"; do echo "  if (w64_load(&${m}_mod)) return 1;"; done
  echo '  int r = w64_run(&prog_mod, argc, argv); fflush(0); return r; }'
} > $B/main.c

# 4. one linker script over every converted image, then the link
imgs=""; for m in "${mods[@]}"; do imgs="$imgs $B/$m.s"; done
$PY tools/lds_gen.py $B/daisy.lds $B/*.s $B/*.flags || exit 1
if ! clang -no-pie -Wl,-T,$B/daisy.lds -o $B/$name $B/main.c $W64SRC w64/seh.s \
    $B/prog.s $imgs $W64FLAGS 2> $B/link.err; then
  echo "FAIL  link"; grep -E "error" $B/link.err | head -5; exit 1
fi
[ -n "${W64_ROOT:-}" ] && export W64_ROOT
$B/$name "$@"
