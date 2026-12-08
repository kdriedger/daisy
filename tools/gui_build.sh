#!/bin/bash
# gui_build.sh <src...> <out.exe>: build a Windows x64 test program with clang + lld-link, using
# only the imports its sources declare through win32mini.h (DECL lines). No mingw headers, no
# mingw CRT: mainCRTStartup is the entry and the w64 runtime provides every import at run time.
#
# More than one source is allowed because a real program is more than one file: the f4 demo rung
# links a third party's C++ with the shim that stands in for the browser it was written for. The
# last argument is always the exe.
set -eu
cd "$(dirname "$0")/.." || exit 1
out=${!#}
srcs=("${@:1:$#-1}")
B=build/win; mkdir -p "$B/lib"
hdr=tests/linux/gui/win32mini.h
for s in "${srcs[@]}"; do [ -f "$s" ] || { echo "no such source: $s"; exit 2; }; done

# One pass over every DECL the sources and the header declare: a .def per DLL, and the list of DLLs
# to link. The .def is only rewritten when its content changed, and a .def that changed deletes its
# .lib so the import library is rebuilt below. The old rule - build the .lib only when the file is
# absent - meant a new DECL in win32mini.h linked against an import library that had never heard of
# it, and lld said "unresolved externals" (or worse, resolved it to a stale ordinal).
dlls=$(python3 -I - "${srcs[@]}" "$hdr" "$B/lib" <<'PY'
import re, sys, os
srcs, hdr, lib = sys.argv[1:-2], sys.argv[-2], sys.argv[-1]
text = ''.join(open(s).read() for s in srcs) + open(hdr).read()
dlls = {}
for m in re.finditer(r'DECL\(\s*(\w+)\s*,\s*[^,]+,\s*(\w+)\s*,', text):
    d, f = m.group(1), m.group(2)
    dlls.setdefault(d, [])
    if f not in dlls[d]:
        dlls[d].append(f)
for d, fs in dlls.items():
    body = 'LIBRARY %s.dll\nEXPORTS\n' % d + ''.join('  %s\n' % f for f in fs)
    defp = os.path.join(lib, d + '.def')
    old = open(defp).read() if os.path.exists(defp) else None
    if old != body:
        with open(defp, 'w') as fh:
            fh.write(body)
        try:
            os.unlink(os.path.join(lib, d + '.lib'))
        except OSError:
            pass
print(' '.join(sorted(dlls)))
PY
)
libs=()
for d in $dlls; do
  libs+=("$B/lib/$d.lib")
  [ -f "$B/lib/$d.lib" ] || llvm-dlltool -m i386:x86-64 -d "$B/lib/$d.def" -l "$B/lib/$d.lib"
done
name=$(basename "$out" .exe)
objs=()
i=0
for s in "${srcs[@]}"; do
  i=$((i + 1))
  # clang picks C or C++ from the extension, and -std=c++17 is only legal on the C++ half: handed a
  # .c file it is a hard error, so the dialect flags follow the extension too. A C++ file needs
  # -fno-exceptions/-fno-rtti because this target has no C++ runtime to unwind through or to
  # type-check against.
  cxx=()
  case "$s" in *.cpp | *.cc | *.cxx) cxx=(-std=c++17 -fno-exceptions -fno-rtti);; esac
  clang -target x86_64-pc-windows-msvc -fdeclspec -fms-extensions -O1 -ffreestanding -fno-stack-protector \
        -Wno-unused-command-line-argument "${cxx[@]}" \
        -I tests/linux/gui -I tests/linux/d3d9 -I tests/linux/d3d9/third_party/shim -I tests/linux/d3d11 -I tests/linux/d3d12 \
        -c "$s" -o "$B/$name-$i.obj"
  objs+=("$B/$name-$i.obj")
done
# subsystem 2 (WINDOWS): these are GUI programs, and the subsystem field is how tools/linux_run.sh
# decides which runtime layer to link them against. The entry stays mainCRTStartup, which the
# /entry: below pins, so nothing about startup changes.
lld-link /nologo /nodefaultlib /entry:mainCRTStartup /subsystem:windows /out:"$out" "${objs[@]}" "${libs[@]}" /force:multiple
echo "built $out"
