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
# no core dumps: a crashing fixture is a normal part of these tests and must not turn into a
# crash notice on the desktop
ulimit -c 0 2>/dev/null || true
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

# ---- milestone (a0): a plain mingw console exe (no DLLs the runtime does not carry) ------------------
if [ -f $M/pkgconf.exe ]; then
  echo "== a0 pkgconf"; out=$(tools/linux_run.sh $M/pkgconf.exe --version 2>&1); rc=$?
  last=$(printf '%s\n' "$out" | tail -1)
  if [ $rc -eq 0 ] && [ "$last" = "3.0.11" ]; then echo "ok   pkgconf.exe runs as ELF and prints its version"; else
    echo "FAIL  a0: rc $rc, last line: $last"; printf '%s\n' "$out" | tail -5; fails=1; fi
else
  echo "SKIP  a0: no $M/pkgconf.exe"
fi

# ---- milestone (b): exceptions (Microsoft's own vcruntime140.dll) -----------------------------------
if [ -f $M/vcruntime140.dll ]; then
  # a real 64-bit Windows DLL for the MSVC C++ ABI: exceptions go through Microsoft's own runtime
  printf 'LIBRARY vcruntime140.dll\nEXPORTS\n_CxxThrowException\n__CxxFrameHandler3\n__C_specific_handler\n' > $B/vc.def
  printf 'LIBRARY kernel32.dll\nEXPORTS\nRaiseException\n' > $B/k.def
  printf '.section .data\n.globl "??_7type_info@@6B@"\n"??_7type_info@@6B@":\n.quad 0,0\n' > $B/ti.s
  llvm-lib /machine:x64 /def:$B/vc.def /out:$B/vc.lib >/dev/null && llvm-lib /machine:x64 /def:$B/k.def /out:$B/k.lib >/dev/null || exit 1
  clang -target x86_64-pc-windows-msvc -c $B/ti.s -o $B/ti.obj || exit 1
  clang++ -target x86_64-pc-windows-msvc -O1 -fno-stack-protector -fexceptions -fcxx-exceptions -fno-rtti-data \
    -c tests/w64/eh.cpp -o $B/eh.obj 2>$B/cc.log \
    || { echo "FAIL  eh.cpp compile"; head -10 $B/cc.log; exit 1; }
  lld-link /dll /nodefaultlib /entry:DllMain /out:$B/eh.dll $B/eh.obj $B/ti.obj $B/vc.lib $B/k.lib || exit 1
  $PY pe2mac/pe64.py build $M/vcruntime140.dll vcrt $B/vcrt --base 0x200000000 --elf || { echo "FAIL  vcrt build"; exit 1; }
  $PY pe2mac/pe64.py build $B/eh.dll eh $B/eh --base 0x210000000 --elf || { echo "FAIL  eh build"; exit 1; }
  $PY tools/lds_gen.py $B/eh.lds $B/vcrt.s $B/vcrt.flags $B/eh.s $B/eh.flags || exit 1
  if clang -no-pie -Wl,-T,$B/eh.lds -o $B/t_eh tests/w64/eh_test.c $W64SRC w64/seh.s $B/vcrt.s $B/eh.s \
      $W64FLAGS -I. -fuse-ld=lld -lpthread -lz -lcrypto -lm -ldl \
      $(cat $B/vcrt.flags $B/eh.flags) 2> $B/t_eh.err; then
    echo "== exceptions"; W64_MISSING=1 $B/t_eh 2>&1 | grep -v "^w64: [a-z0-9]*.dll at"
    rc=${PIPESTATUS[0]}; [ $rc -ne 0 ] && { echo "FAIL  t_eh rc $rc"; fails=1; }
    W64_MISSING=1 $B/t_eh x > $B/t_eh_uncaught.out 2>&1; rc=$?
    if [ $rc -eq 0 ] || grep -q "FAIL returned from an uncaught throw" $B/t_eh_uncaught.out; then
      echo "FAIL  an uncaught throw returned (rc $rc)"; fails=1
    else echo "ok   uncaught throw dies in the runtime (rc $rc)"; fi
  else
    echo "FAIL  t_eh link"; grep -E "error" $B/t_eh.err | head -5; fails=1
  fi
else
  echo "SKIP  b: no $M/vcruntime140.dll"
fi

# ---- milestone (c): lua.exe 9/9 ---------------------------------------------------------------------
if [ -f $M/lua.exe ] && [ -f $M/lua55.dll ]; then
  $PY pe2mac/pe64.py build $M/lua55.dll llua $B/llua --base 0x230000000 --elf || { echo "FAIL  llua build"; exit 1; }
  $PY pe2mac/pe64.py build $M/lua.exe lua $B/lua --elf || { echo "FAIL  lua build"; exit 1; }
  { echo '#include "w64/w64.h"'
    echo 'void w64_prepare(const w64_mod *, int, char **);'
    echo 'extern const w64_mod lua_mod, llua_mod;'
    echo 'const w64_mod *const app_mods[] = { &llua_mod, &lua_mod, 0};'
    echo 'int main(int argc, char **argv) {'
    echo '  w64_init(); w64_prepare(&lua_mod, argc, argv);'
    echo '  if (w64_load(&llua_mod)) return 1;'
    echo '  int r = w64_run(&lua_mod, argc, argv); fflush(0); return r; }'
  } > $B/lua_main.c
  $PY tools/lds_gen.py $B/lua.lds $B/llua.s $B/llua.flags $B/lua.s $B/lua.flags || exit 1
  if clang -no-pie -Wl,-T,$B/lua.lds -o $B/lua_l $B/lua_main.c $W64SRC w64/seh.s $B/llua.s $B/lua.s \
      $W64FLAGS -I. -fuse-ld=lld -lpthread -lz -lcrypto -lm -ldl \
      $(cat $B/llua.flags $B/lua.flags) 2> $B/lua_l.err; then
    echo "== lua.exe"; (cd $B && W64_MISSING=1 ./lua_l ../../tests/w64/t.lua 2>&1 | grep -v "^w64: missing")
    rc=${PIPESTATUS[0]}
    oks=$(cd $B && W64_MISSING=1 ./lua_l ../../tests/w64/t.lua 2>/dev/null | grep -c '^ok')
    if [ $rc -eq 0 ] && [ "$oks" -eq 9 ]; then echo "ok   lua.exe passes 9/9"; else echo "FAIL  lua: rc $rc, $oks/9 checks"; fails=1; fi
  else
    echo "FAIL  lua link"; grep -E "error" $B/lua_l.err | head -5; fails=1
  fi
else
  echo "SKIP  c: no $M/lua.exe (+lua55.dll)"
fi

# ---- milestone (d): zstd.exe MVP: 1 and 4 threads, byte-identical round trip with Linux zstd ---------
if [ -f $M/zstd.exe ] && [ -f $M/libzstd.dll ]; then
  $PY pe2mac/pe64.py build $M/libzstd.dll lzstd $B/lzstd --base 0x220000000 --elf || { echo "FAIL  lzstd build"; exit 1; }
  $PY pe2mac/pe64.py build $M/zstd.exe zstd $B/zstd --elf || { echo "FAIL  zstd build"; exit 1; }
  { echo '#include "w64/w64.h"'
    echo 'void w64_prepare(const w64_mod *, int, char **);'
    echo 'extern const w64_mod zstd_mod, lzstd_mod;'
    echo 'const w64_mod *const app_mods[] = { &lzstd_mod, &zstd_mod, 0};'
    echo 'int main(int argc, char **argv) {'
    echo '  w64_init(); w64_prepare(&zstd_mod, argc, argv);'
    echo '  if (w64_load(&lzstd_mod)) return 1;'
    echo '  int r = w64_run(&zstd_mod, argc, argv); fflush(0); return r; }'
  } > $B/zstd_main.c
  $PY tools/lds_gen.py $B/zstd.lds $B/lzstd.s $B/lzstd.flags $B/zstd.s $B/zstd.flags || exit 1
  if clang -no-pie -Wl,-T,$B/zstd.lds -o $B/zstd_l $B/zstd_main.c $W64SRC w64/seh.s $B/lzstd.s $B/zstd.s \
      $W64FLAGS -I. -fuse-ld=lld -lpthread -lz -lcrypto -lm -ldl \
      $(cat $B/lzstd.flags $B/zstd.flags) 2> $B/zstd_l.err; then
    echo "== zstd.exe"; [ -f /usr/share/dict/words ] && head -c 9000000 /usr/share/dict/words > $B/in || \
      python3 -I -c "open('$B/in','w').write(''.join('the quick brown fox jumps over the lazy dog %d\n' % i for i in range(225000)))"
    for T in 1 4; do
      (cd $B && W64_MISSING=1 ./zstd_l -q -f -T$T -9 in -o in$T.zst 2>&1 | grep -v "^w64: missing"); rc=${PIPESTATUS[0]}
      (cd $B && W64_MISSING=1 ./zstd_l -q -d -f in$T.zst -o out$T 2>&1 | grep -v "^w64: missing"); rc2=${PIPESTATUS[0]}
      if [ $rc -eq 0 ] && [ $rc2 -eq 0 ] && cmp -s $B/in $B/out$T; then
        # the foreign judge: this host's zstd decodes the Windows zstd's output to identical bytes
        if zstd -dc $B/in$T.zst 2>/dev/null | cmp -s - $B/in; then
          echo "ok   zstd.exe -T$T: round trip identical, Linux zstd agrees ($(stat -c%s $B/in$T.zst) bytes compressed)"
        else echo "FAIL  zstd -T$T: Linux zstd does not decode it"; fails=1; fi
      else echo "FAIL  zstd -T$T: rc $rc/$rc2 or round trip differs"; fails=1; fi
    done
  else
    echo "FAIL  zstd link"; grep -E "error" $B/zstd_l.err | head -5; fails=1
  fi
else
  echo "SKIP  d: no $M/zstd.exe (+libzstd.dll)"
fi

exit $fails
