#!/bin/bash
# imgui_build.sh [--dx9|--dx11|--dx12] [out.exe]: build Dear ImGui's own Win32 example as a Windows
# x64 PE, unmodified. Default is the DX9 example.
#
# The target is upstream Dear ImGui at a released tag, checked out OUTSIDE this repo (the source is
# not vendored: it is a third party's tree, and the point of the rung is that the bytes the runtime
# runs were written by someone else). Location: $DAISY_IMGUI_DIR, default ~/src/daisy-targets/imgui.
#
#   git clone https://github.com/ocornut/imgui ~/src/daisy-targets/imgui
#   git -C ~/src/daisy-targets/imgui checkout v1.93.1
#
# Nothing in that tree is edited. The only build-side additions are flags and one small file of ours
# (tools/imgui_cxxsup.cpp) for the two things a C++ program needs that this target has no C++
# runtime for: the static-initialisation guard, and nothing else. zig brings the Windows headers
# (d3d9.h / d3d11.h, tchar.h, windows.h) and links the import libraries; tools/gui_run.sh then
# converts the PE and runs it against the daisy runtime, which is where its D3D calls are answered.
#
# The DX11 example also imports D3DCompile and D3DCreateBlob from d3dcompiler_47.dll. MinGW ships no
# import library for it, so the two symbols are turned into one here with dlltool - a build-side
# artefact under build/win/lib, the same way gui_build.sh makes the ones its fixtures link against.
set -eu
cd "$(dirname "$0")/.." || exit 1
I=${DAISY_IMGUI_DIR:-$HOME/src/daisy-targets/imgui}
api=dx9
case ${1:-} in
    --dx9|--dx11|--dx12) api=${1#--}; shift ;;
esac
out=${1:-build/win/imgui-$api.exe}
[ -f "$I/imgui.cpp" ] || { echo "no Dear ImGui checkout at $I (set DAISY_IMGUI_DIR)"; exit 2; }
rev=$(git -C "$I" describe --tags --always 2>/dev/null || echo unknown)
mkdir -p "$(dirname "$out")" build/win/lib

common=("$I/imgui.cpp" "$I/imgui_draw.cpp" "$I/imgui_tables.cpp" "$I/imgui_widgets.cpp"
        "$I/imgui_demo.cpp" "$I/backends/imgui_impl_win32.cpp")

if [ "$api" = dx12 ]; then
    # The DX12 example's back end compiles its two programs from HLSL text at run time and the
    # example links D3DCompile for that, so d3dcompiler_47 is linked here exactly as it is for
    # Direct3D 11 and the daisy runtime answers the call from its bake - nothing is compiled while
    # the program runs. Everything else it needs is d3d12 itself.
    def=build/win/lib/d3dcompiler_47.def
    printf 'LIBRARY d3dcompiler_47.dll\nEXPORTS\n  D3DCompile\n  D3DCreateBlob\n' > "$def"
    [ -f build/win/lib/d3dcompiler_47.lib ] ||
        llvm-dlltool -m i386:x86-64 -d "$def" -l build/win/lib/d3dcompiler_47.lib
    backend="$I/backends/imgui_impl_dx12.cpp"; example="$I/examples/example_win32_directx12"
    libs=(-Lbuild/win/lib -ld3d12 -ldxgi -ld3dcompiler_47 -luser32 -lgdi32 -ldwmapi -limm32)
elif [ "$api" = dx11 ]; then
    def=build/win/lib/d3dcompiler_47.def
    printf 'LIBRARY d3dcompiler_47.dll\nEXPORTS\n  D3DCompile\n  D3DCreateBlob\n' > "$def"
    [ -f build/win/lib/d3dcompiler_47.lib ] ||
        llvm-dlltool -m i386:x86-64 -d "$def" -l build/win/lib/d3dcompiler_47.lib
    backend="$I/backends/imgui_impl_dx11.cpp"; example="$I/examples/example_win32_directx11"
    libs=(-Lbuild/win/lib -ld3d11 -ldxgi -ld3dcompiler_47 -luser32 -lgdi32 -ldwmapi -limm32)
else
    backend="$I/backends/imgui_impl_dx9.cpp"; example="$I/examples/example_win32_directx9"
    libs=(-ld3d9 -ldxguid -luser32 -lgdi32 -ldwmapi -limm32)
fi

zig cc -target x86_64-windows-gnu -O1 -fno-exceptions -fno-rtti -Wl,--subsystem,windows \
  -o "$out" tools/imgui_cxxsup.cpp \
  "$example/main.cpp" \
  "${common[@]}" "$backend" \
  -I"$I" -I"$I/backends" -I"$example" \
  "${libs[@]}"
echo "built $out from Dear ImGui $rev (upstream source, unmodified, $api)"
