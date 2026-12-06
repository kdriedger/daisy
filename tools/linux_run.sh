#!/bin/bash
# linux_run.sh <prog.exe> [args]: convert a Windows x64 console program and its non-system
# DLLs to native Linux ELF, link them with the w64 runtime, and run them. No Wine, no
# emulator, no JIT. Exit code is the program's.
#   W64_ROOT=dir   chdir there before the program starts (w64_prepare), like the Mac runner
set -u
cd "$(dirname "$0")/.." || exit 1
exe=$1; shift || true
[ -f "$exe" ] || { echo "no such program: $exe"; exit 2; }
exe=$(readlink -f "$exe"); name=$(basename "$exe"); name=${name%.*}
B=build/linux/run/$name; PY="python3 -I"
W64SRC="w64/crt.c w64/gap.c w64/ini.c w64/k32.c w64/loader.c w64/natives.c w64/net.c w64/pro.c w64/seh.c w64/shell.c w64/d9_ff.c w64/d9_shader.c w64/dinput.c"
W64FLAGS="-O1 -g -Wno-unused -Wno-format -Iw64 -I. -fuse-ld=lld -lpthread -lz -lcrypto -lm -ldl"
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
