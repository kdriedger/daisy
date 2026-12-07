# e5/e6 fixtures: Win32 GUI programs this repo did not build

`e5_gdi_demo.exe` and `e6_hello_win.exe` are 64-bit Windows GUI programs compiled by a
**third-party toolchain** (zig 0.17.1, mingw-w64 headers and CRT), not by
`tools/gui_build.sh` and not against `tests/linux/gui/win32mini.h`. That is the whole point of the
milestone: e1-e4 prove the Linux user32/gdi32/winmm/dsound/xinput layer against programs written
inside this repo, and e5/e6 prove it against binaries whose headers, C runtime, entry point and
import table came from somewhere else.

- Source: `e5_gdi_demo.c` (this directory), written for the test and released to the public domain
  under CC0-1.0 — see `LICENSE`.
- Toolchain: [zig](https://ziglang.org) 0.17.1, which ships its own clang and mingw-w64 headers,
  CRT and import libraries.
- Target: `x86_64-windows-gnu`, **GUI-subsystem PE32+** (`subsystem 2`), `WinMainCRTStartup` as the
  entry, imports from `KERNEL32`, `USER32`, `GDI32` and the `api-ms-win-crt-*` (UCRT) family.

The executable is committed so the test runs on a box with no Windows toolchain, and does not need
network access. The sha256 is the identity of the binary:

```
dc56f457bc508238c8a1f481c4e7ce33e6878e2d47d626a28f50c2dd8d60e0a7  e5_gdi_demo.exe
```

## Rebuilding it

zig is not part of this repo and is not installed system-wide; unpack it anywhere and point at it:

```sh
ZIGDIR=~/.cache/zig
[ -x "$ZIGDIR/zig" ] || {
  mkdir -p "$ZIGDIR" && curl -sSL https://ziglang.org/download/0.17.1/zig-x86_64-linux-0.17.1.tar.xz \
    -o /tmp/zig.tar.xz && tar -xf /tmp/zig.tar.xz -C "$ZIGDIR" --strip-components=1
}
ZIG="$ZIGDIR/zig"

cd ~/src/daisy-linux
"$ZIG" cc -target x86_64-windows-gnu -O1 -Wl,--subsystem,windows \
    -o tests/linux/gui/fixtures/e5_gdi_demo.exe \
    tests/linux/gui/fixtures/e5_gdi_demo.c -lgdi32 -luser32
"$ZIG" cc -target x86_64-windows-gnu -Wl,--subsystem,windows \
    -o tests/linux/gui/fixtures/e6_hello_win.exe \
    tests/linux/gui/fixtures/e6_hello_win.c -luser32 -lgdi32
sha256sum tests/linux/gui/fixtures/e5_gdi_demo.exe tests/linux/gui/fixtures/e6_hello_win.exe
```

Two details worth knowing, both of which cost time the first run:

- `-luser32 -lgdi32` are not implicit under `zig cc` when the target is windows-gnu; without them
  the link stops at `undefined symbol: MoveToEx`.
- Do not use `-mwindows`: `zig cc` accepts it as an unused argument and still emits a
  console-subsystem image (subsystem 3), which `tools/linux_run.sh` would then route to the console
  runtime where user32/gdi32 are not linked. `-Wl,--subsystem,windows` is what sets subsystem 2, and
  lld then picks `WinMainCRTStartup` as the entry from the subsystem.
- Both subsystem values run here — the Linux runtime enters a PE at its own entry point and does not
  consult the subsystem field — but only subsystem 2 makes `tools/linux_run.sh` choose the GUI path
  by itself, which is what e5 is testing.

## What it exercises

`CreateWindowEx` + a message loop, `WM_PAINT` with three `FillRect` bands, a framed `Rectangle`, a
filled `Ellipse`, a 3-pixel `LineTo`, `TextOutA`, `WM_CLOSE`. `tests/linux/gui/run.sh e5` runs it
headless and judges the painted frame with `pngcheck.py`.

Two real bugs in the Linux layer came out of this binary, both of which e1-e4 were blind to:

1. **COLORREF order.** Windows packs `RGB(r,g,b)` as `0x00BBGGRR`; the layer was handing that value
   straight to 0x00RRGGBB pixels, so every colour a Windows program asked for came out with red and
   blue swapped. The swap now happens once, in `g32.c`, at the Win32 boundary.
2. **Wide pens were not selectable.** Brush and pen handles are tagged values and the tag shared a
   byte with a pen's width, so `CreatePen(PS_SOLID, 3, ...)` produced a handle `SelectObject`
   rejected — the 3-pixel line was drawn with whatever pen was already there (black). The tag is a
   nibble now.

## e6: `e6_hello_win`

Kevin wrote `e6_hello_win.c` by hand and built it with the command above (no `-O1`, no repo test
headers), then ran it through `tools/linux_run.sh` on a Hyprland desktop: **the window opened and
stayed black**. The headless run of the same binary had been painting the right frame all along, so
the binary was never the problem:

```sh
0b7f7af353aa4e3b4d8e513044fd6eb9b57320b17c64f89d7e54ef9acd45317a  e6_hello_win.exe
```

`WM_PAINT` draws a `RGB(30,60,140)` client area, a `RGB(250,210,40)` box at 40,40-200,140 and one
`TextOutA` line, after `ShowWindow(...,nCmdShow)` and `UpdateWindow` from `WinMain` — Petzold's
smallest program, and the shape almost every Win32 GUI program starts with.

It found the layer's one presentation bug: a client surface is `0x00RRGGBB` (the top byte is 0, it
is padding), and `plat.c` was uploading it as `SDL_PIXELFORMAT_ARGB8888`, i.e. as fully transparent
pixels. The compositor got a correct, invisible frame, which is a black window. `DAISY_SHOT` could
not see it because `write_png()` stamps alpha 255 into the file — so an offscreen lane is not
evidence about presentation, only about painting. `plat.c` now asks SDL for `XRGB8888`; the same
binary paints blue on Wayland and on XWayland (verified with `grim` against the real window).
