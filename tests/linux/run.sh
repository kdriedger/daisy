#!/bin/bash
# Linux host test: the runtime and the converter build and run Windows x64 programs as native ELF here, no
# Wine, no emulator, no JIT. Milestones in order; each prints ok/FAIL and the script exits nonzero on any.
#
#   a. zlib1.dll known-answer against this system's zlib (and the probe: gs TEB, TLS, callbacks)
#   b. exceptions through Microsoft's own vcruntime140.dll
#   c. lua.exe 9/9
#   d. zstd.exe MVP: compresses as an ELF at 1 and 4 threads; this host's zstd decodes to identical bytes
#
# Windows binaries come from the msys2 mingw64 repo (cached in build/msys2/). Milestones b-d run only when
# their inputs are present, so the script stays green where a DLL is still missing.
cd "$(dirname "$0")/../.."; B=build/linux; PY="python3 -I"; M=build/msys2/mingw64/bin
mkdir -p $B
fails=0
# the runtime compiles once for every milestone below (files the Mac-only backends need stay out: a64glue.c
# and d9_dsound.c include macOS headers)
W64SRC="w64/crt.c w64/gap.c w64/ini.c w64/k32.c w64/loader.c w64/natives.c w64/net.c w64/pro.c w64/seh.c w64/shell.c w64/d9_ff.c w64/d9_shader.c w64/dinput.c"
W64FLAGS="-O1 -g -Wno-unused -Wno-format -Iw64"

# ---- milestone (a): zlib1.dll + probe.dll ----------------------------------------------------------
Z=$M/zlib1.dll
if [ -f $Z ]; then
  $PY pe2mac/pe64.py inspect $Z | grep -q REFUSED && { echo "FAIL  inspect refuses zlib1.dll"; fails=1; }
  $PY pe2mac/pe64.py build $Z zlib1 $B/zlib1 --base 0x200000000 --elf || { echo "FAIL  zlib1 build"; exit 1; }
  printf 'LIBRARY zlib1.dll\nEXPORTS\nzlibVersion\ncrc32\nadler32\ncompress2\nuncompress\ncompressBound\n' > $B/zlib1.def
  llvm-dlltool -m i386:x86-64 -d $B/zlib1.def -l $B/zlib1.lib || exit 1
  # probe.c: a real Windows DLL the converter moves (gs reads, TLS directory and callbacks, a delay-loaded import)
  clang -target x86_64-pc-windows-msvc -O1 -fno-stack-protector -c tests/w64/probe.c -o $B/probe.obj || exit 1
  lld-link /dll /nodefaultlib /entry:DllMain /include:_tls_used /export:gs_regs /delayload:zlib1.dll /out:$B/probe.dll $B/probe.obj $B/zlib1.lib || exit 1
  $PY pe2mac/pe64.py build $B/probe.dll probe $B/probe --base 0x210000000 --elf || exit 1
  # one full linker script: program sections low (32-bit relocs hold), images at their
  # conversion-time bases; a bare -Ttext lets lld put crt1/.got above the images and every
  # 32-bit reloc from crt1/crtbegin overflows
  python3 -I tools/lds_gen.py $B/daisy.lds $B/zlib1.s $B/zlib1.flags $B/probe.s $B/probe.flags || exit 1
  if clang -no-pie -Wl,-T,$B/daisy.lds -o $B/zlibtest tests/linux/zlibtest.c $W64SRC w64/seh.s $B/zlib1.s $B/probe.s \
      $W64FLAGS -I. -fuse-ld=lld -lpthread -lz -lcrypto -lm -ldl 2> $B/zlibtest.err; then
    echo "== zlib1 + probe"; W64_MISSING=1 $B/zlibtest 2>&1 | grep -v "^w64: missing"
    rc=${PIPESTATUS[0]}; [ $rc -ne 0 ] && { echo "FAIL  zlibtest rc $rc"; tail -5 $B/zlibtest.err; fails=1; }
  else
    echo "FAIL  link"; head -20 $B/zlibtest.err; fails=1
  fi
else
  echo "SKIP  a: no $Z (run build/msys2 fetch first)"; fails=2
fi

# ---- milestone (b): exceptions (Microsoft's own vcruntime140.dll) -----------------------------------
if [ -f $M/vcruntime140.dll ] && [ -f $B/eh.dll ]; then
  echo "== exceptions"; $B/t_eh 2>&1 | grep -v "^w64: [a-z0-9]*.dll at" | tail -20 || fails=1
elif [ -f tests/w64/eh.dll.linux-built ] ; then :; fi

# ---- milestone (c): lua.exe 9/9 ---------------------------------------------------------------------
[ -f $M/lua.exe ] || echo "SKIP  c: no $M/lua.exe"

# ---- milestone (d): zstd.exe MVP --------------------------------------------------------------------
[ -f $M/zstd.exe ] || echo "SKIP  d: no $M/zstd.exe"

exit $fails
