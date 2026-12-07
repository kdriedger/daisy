#!/bin/bash
# gui_build.sh <src.c> <out.exe>: build a Windows x64 test program with clang + lld-link, using
# only the imports its source declares through win32mini.h (DECL lines). No mingw headers, no
# mingw CRT: mainCRTStartup is the entry and the w64 runtime provides every import at run time.
set -eu
cd "$(dirname "$0")/.." || exit 1
src=$1; out=$2
B=build/win; mkdir -p "$B/lib"
hdr=tests/linux/gui/win32mini.h
[ -f "$src" ] || { echo "no such source: $src"; exit 2; }

python3 -I - "$src" "$hdr" "$B/lib" <<'PY'
import re, sys, os
src, hdr, lib = sys.argv[1:4]
text = open(src).read() + open(hdr).read()
dlls = {}
for m in re.finditer(r'DECL\(\s*(\w+)\s*,\s*[^,]+,\s*(\w+)\s*,', text):
    d, f = m.group(1), m.group(2)
    dlls.setdefault(d, [])
    if f not in dlls[d]:
        dlls[d].append(f)
for d, fs in dlls.items():
    with open(os.path.join(lib, d + '.def'), 'w') as fh:
        fh.write('LIBRARY %s.dll\nEXPORTS\n' % d)
        for f in fs:
            fh.write('  %s\n' % f)
print(' '.join(sorted(dlls)))
PY
dlls=$(python3 -I - "$src" "$hdr" <<'PY'
import re, sys
dlls = set(m.group(1) for m in re.finditer(r'DECL\(\s*(\w+)\s*,', open(sys.argv[1]).read() + open(sys.argv[2]).read()))
print(' '.join(sorted(dlls)))
PY
)
libs=()
for d in $dlls; do
  libs+=("$B/lib/$d.lib")
  [ -f "$B/lib/$d.lib" ] || llvm-dlltool -m i386:x86-64 -d "$B/lib/$d.def" -l "$B/lib/$d.lib"
done
name=$(basename "$out" .exe)
clang -target x86_64-pc-windows-msvc -fdeclspec -fms-extensions -O1 -ffreestanding -fno-stack-protector \
      -Wno-unused-command-line-argument -I tests/linux/gui -I tests/linux/d3d9 -c "$src" -o "$B/$name.obj"
# subsystem 2 (WINDOWS): these are GUI programs, and the subsystem field is how tools/linux_run.sh
# decides which runtime layer to link them against. The entry stays mainCRTStartup, which the
# /entry: below pins, so nothing about startup changes.
lld-link /nologo /nodefaultlib /entry:mainCRTStartup /subsystem:windows /out:"$out" "$B/$name.obj" "${libs[@]}" /force:multiple
echo "built $out"
