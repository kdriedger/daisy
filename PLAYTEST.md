# PLAYTEST: the Win32 GUI ladder on a real desktop

The machine-judged path is `bash tests/linux/gui/run.sh` (headless, e1-e5, all green). This page is
for watching it happen: real windows, real keys, real sound. Everything below runs from the repo
root, `cd ~/src/daisy-linux`.

Nothing here needs Windows, Wine, an emulator or a cross-compiler. `tools/gui_build.sh` makes the
PEs with clang + lld-link and no mingw headers; `tools/gui_run.sh` turns a PE into a native ELF and
runs it; `tools/linux_run.sh` picks the console or GUI runtime by reading the PE's subsystem field.

## Build the four test programs (once)

```sh
tools/gui_build.sh tests/linux/gui/e1_window.c build/win/e1.exe
tools/gui_build.sh tests/linux/gui/e2_input.c  build/win/e2.exe
tools/gui_build.sh tests/linux/gui/e3_audio.c  build/win/e3.exe
tools/gui_build.sh tests/linux/gui/e4_pad.c    build/win/e4.exe
```

## e1 - a window that paints

```sh
tools/linux_run.sh --windowed build/win/e1.exe
```

A 200x120 window, three bands (red, green, blue) and the word "daisy" in the top-left. Close it and
the program prints `e1 ok`. This one is verified on this laptop: opened on Wayland, painted twice,
`WM_CLOSE`, exit 0.

No display, or a different machine: `--offscreen --shot /tmp/e1.png` instead of `--windowed`, then

```sh
python3 -I tests/linux/gui/pngcheck.py /tmp/e1.png 200x120 solid:0,40,200,80,20b040
```

## e2 - keyboard and mouse

```sh
tools/linux_run.sh --windowed build/win/e2.exe
```

Click inside the window, type `a`, move the mouse, click the left button, then close. It prints what
it saw for each (`key=1 char=1 move=1 down=1 up=1`) and `e2 ok` at the end. Scripted input
(`--events`) is headless-only: with a real window SDL delivers the real devices, and the
`DAISY_EVENTS` spec is not injected - so `--windowed --events ...` shows zeros. That is expected.

## e3 - audio

```sh
tools/linux_run.sh --windowed build/win/e3.exe
```

One second of tone through the default playback device. Another device:

```sh
tools/linux_run.sh --windowed --audio-device hdmi    build/win/e3.exe
tools/linux_run.sh --windowed --audio-device usb     build/win/e3.exe
```

The name is matched case-insensitively against SDL's playback device names; a name that matches
nothing prints the list it had to choose from and falls back to the default. Verified here with
`SDL_AUDIODRIVER=dummy`: `audio: device 15 "System audio playback device" matches "system audio"`.

The `ok`/`FAIL` lines in a windowed run are not the verdict: those checks assume the deterministic
clock of `SDL_AUDIODRIVER=disk`. For the judged version:

```sh
env SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=disk \
    SDL_AUDIO_DISK_OUTPUT_FILE=$PWD/build/linux/gui/e3.raw \
    tools/gui_run.sh build/win/e3.exe          # ends with the line "device takes N ch"
python3 -I tests/linux/gui/pcmcheck.py build/linux/gui/e3.raw 2   # 2 = that N
```

## e4 - gamepad

Needs an XInput-compatible pad plugged in (Xbox, DualSense, DualShock 4, 8BitDo in XInput mode):

```sh
tools/linux_run.sh --windowed build/win/e4.exe
```

Move the sticks and triggers and press buttons; it prints the Xbox mask and the 16-bit axes and ends
with `e4 ok`. With no pad it correctly reports `ERROR_DEVICE_NOT_CONNECTED` for every slot. To watch
the mapping without hardware, describe a pad in one string - the same lane the suite uses:

```sh
env SDL_VIDEODRIVER=offscreen DAISY_XINPUT_VIRTUAL=a,b,start,du,lb,guide,lx:32000,ly:-12000,rx:-32768,lt:32767,rt:16384 \
    tools/gui_run.sh build/win/e4.exe
```

That prints `e4 lane: pad`, `e4 buttons 0x3511 leftx 32000 lefty 12000 rightx -32768 left trigger 255
right trigger 128` and `e4 ok` - note `lefty 12000`: XInput counts up and the runtime flips it, so a
pad pushed forward reads the way a Windows program expects.

## e5 - a binary this repo did not build

```sh
tools/linux_run.sh tests/linux/gui/fixtures/e5_gdi_demo.exe
```

No `--windowed` needed: the file is a GUI-subsystem PE, so `linux_run.sh` routes it to the GUI
runtime by itself. 240x160 window: three bands, a black framed rectangle, an orange ellipse, a
magenta 3-pixel line and `e5 gdi demo` in the corner. It was compiled by zig 0.17.1 against
mingw-w64's own `<windows.h>` and CRT - see `tests/linux/gui/fixtures/README.md` for the exact
command and the sha256.

Headless with a picture:

```sh
tools/linux_run.sh --offscreen --events "600:close" --shot /tmp/e5.png \
    tests/linux/gui/fixtures/e5_gdi_demo.exe
python3 -I tests/linux/gui/pngcheck.py /tmp/e5.png 240x160 solid:120,0,240,30,c81e28 \
    count:20,93,220,98,ff00ff,300
```

## e6 - a hello-world with a WinMain, and the black window

```sh
tools/linux_run.sh tests/linux/gui/fixtures/e6_hello_win.exe
```

640x360: a blue client area (`RGB(30,60,140)`), a yellow box at 40,40-200,140, and one `TextOutA`
line at y=170. Built by hand with `zig cc -target x86_64-windows-gnu -Wl,--subsystem,windows
-luser32 -lgdi32`; the exe and its sha256 are in `tests/linux/gui/fixtures/`.

This one is here because the window opened **black**: 0x00RRGGBB surfaces were uploaded to SDL as
`SDL_PIXELFORMAT_ARGB8888`, and the top byte of a GDI surface is 0, so every frame arrived at the
compositor fully transparent. The offscreen frame was correct the whole time, because `DAISY_SHOT`
writes alpha 255 into the PNG. If a window is ever black again while `pngcheck.py` is happy, the
painting is fine and the presentation is not — take the picture the compositor actually has and
count the blue in it (Hyprland tiles the window, so its size is whatever the layout gave it):

```sh
tools/linux_run.sh --windowed tests/linux/gui/fixtures/e6_hello_win.exe &
geo=$(hyprctl activewindow -j | python3 -c 'import json,sys;c=json.load(sys.stdin);x,y=c["at"];w,h=c["size"];print(f"{x},{y} {w}x{h}")')
sleep 2 && grim -g "$geo" /tmp/win.png
magick /tmp/win.png -fuzz 1% -transparent '#1e3c8c' -format 'blue pixels: %[fx:int((1-mean.a)*w*h)]\n' info:
```

That last line is ImageMagick's syntax for "how much of the window is the client colour"; on a
working desktop it is most of the window (511x1030 gave 896924 pixels of `1e3c8c` on Wayland and
916922 on XWayland), on the black window it was 0.

Headless, judged:

```sh
tools/linux_run.sh --offscreen --events "600:close" --shot /tmp/e6.png \
    tests/linux/gui/fixtures/e6_hello_win.exe
python3 -I tests/linux/gui/pngcheck.py /tmp/e6.png 640x360 solid:40,40,200,140,fad228
```

## f1 - a Direct3D 9 device

The first rung of phase 5 (see `docs/PHASE5.md`). `tests/linux/d3d9/f1_clear.c` is a PE32+ Windows
program: `Direct3DCreate9`, `CreateDevice` on a 240x160 window, `Clear` to `103050` and present,
`Clear` to `2060c0` and present, release, `f1 ok`.

```sh
tools/gui_build.sh tests/linux/d3d9/f1_clear.c build/win/f1.exe
tools/gui_run.sh --windowed build/win/f1.exe
```

On a desktop the window shows a flat `#2060c0` for as long as the program takes to reach
`DestroyWindow` - one frame or two, so it is a flash rather than something to watch. The interesting
run is the headless one, because it can be judged:

```sh
bash tests/linux/d3d9/run.sh f1
DAISY_D3D_TRACE=1 bash tests/linux/d3d9/run.sh f1     # plus the device's own trace on stderr
```

The frame a desktop would have shown is the frame `pngcheck.py` reads, because `Present` is a readback
of the Vulkan image into the phase-4 window's pixels - there is no separate test-only capture path.
The lane prints `ok f1: Clear reached the window through a Vulkan image and a readback`.

The device wants Vulkan 1.3 (dynamic rendering); on a machine without one it says so and
`Direct3DCreate9` returns null rather than pretending.

## f2 - the triangle

The second rung: geometry through every path a D3D9 program has for handing vertices to a device.
`tests/linux/d3d9/f2_triangle.c` fills three bands on a 240x160 device - a red left half and a green
right half along the top, a red-green-blue gradient triangle in the middle, a blue bottom band - and
each band arrives by a different route: `DrawPrimitiveUP` from the stack, a vertex buffer that is
`Lock`ed, written, `Unlock`ed and bound as a stream source, and an index buffer bound with
`SetIndices` for `DrawIndexedPrimitive`.

```sh
tools/gui_build.sh tests/linux/d3d9/f2_triangle.c build/win/f2.exe
tools/gui_run.sh --windowed build/win/f2.exe
bash tests/linux/d3d9/run.sh f2
```

The top band is the useful part: its two draws meet at x=120 and the check reads the pixel either
side of the seam with zero tolerance, so a device that put either fill in the wrong place, at the
wrong scale, or not at all cannot pass by having the other one right. The gradient's corners are read
with `sample:X,Y,RRGGBB,TOL`, which allows a tolerance on one interpolated pixel - the value there is
the rasteriser's barycentric arithmetic, not a colour the program chose.

Under the trace, each draw prints its vertex and index counts and its FVF, which is how the worst bug
of this rung was found: four draws, one staging buffer, and every one of them reading the last upload
because the command buffer is only executed at `Present`.

## f3 - the textured cube

The third rung: the program's own shaders. `tests/linux/d3d9/f3_cube.c` hands two blocks of shader
bytecode to `CreateVertexShader` and `CreatePixelShader` the way any D3D9 program does, sets a vertex
declaration, a vertex and an index buffer, a 64x64 checker texture sampled through the pixel shader,
and a world-view-projection matrix in `c0`. It draws twice: yaw 0, then 45 degrees.

```sh
bash tests/linux/d3d9/run.sh f3
```

This rung is two passes, and the first one is not a test of the frame:

1. **learn.** With `DAISY_LEARN_DIR=build/linux/d3d9/learn`, the run records the bytecode the program
   shipped. No SPIR-V exists yet, so nothing draws - and that is fine, nothing is being judged.
2. **bake and check.** `tools/d9v_bake.py <learn-dir> -o w64/linux/d9v_bake.inc --check` must
   reproduce the committed table byte for byte, and `tools/d9v_asm.py --check` must reproduce the
   `.inc` from the `.asm` under `tests/linux/d3d9/shaders/`.

Only then are the two frames judged, and they are judged exactly: at yaw 0 the front face fills
x=45..194, y=30..129 and every one of those pixels is one of the two checker colours; at yaw 45 the
silhouette is x=14..225. So the pixels that frame 1 calls clear colour are cube in frame 2 - the
matrix arrived, and the texture and the sampler and the pixel shader's constant with it.

When the lane fails, the useful next step is to run the passes by hand and look at what each wrote:

```sh
tools/gui_build.sh tests/linux/d3d9/f3_cube.c build/win/f3.exe
rm -rf /tmp/learn && mkdir -p /tmp/learn
env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen \
    DAISY_LEARN_DIR=/tmp/learn tools/gui_run.sh build/win/f3.exe     # records, draws nothing
python3 -I tools/d9v_bake.py /tmp/learn -o /tmp/bake.inc                # one ok line per shader
F3_FRAMES=1 DAISY_SHOT=/tmp/f3a.png tools/gui_run.sh build/win/f3.exe # yaw 0
```

`F3_FRAMES` is a fixture knob, not a runtime one: the runtime keeps every `DAISY_*` name out of the
environment a Windows program sees (`w64/crt.c`, `env_mac`), so a fixture cannot read its settings.

## f4 - a third-party demo

The fourth rung: a program nobody here wrote. `tests/linux/d3d9/third_party/rotating-cube/main.cpp`
is LostMyCode's **d3d9-webgl** sample, unmodified, MIT notice beside it: `Direct3DCreate9`, a device
created with no window at all, `SetTransform` for world, view and projection, `SetFVF`, a 64x64
checker texture it creates and fills itself, a managed vertex and index buffer,
`DrawIndexedPrimitive`, `Present` at 800x600. The only code this repo adds is the shim that stands in
for the browser it was written for (`emscripten_set_main_loop`, and a `LoadTextureFromFile` that
returns null so the demo takes its own documented checker fallback - it prints
`Failed to load test.png. Fallback to procedural texture.` and the lane greps for that line).

Judged:

```sh
bash tests/linux/d3d9/run.sh f4 && xdg-open build/linux/d3d9/f4.png
```

A navy `#000040` frame with the cube dead centre (x 235..559, y 138..482) in red-and-white checker,
seen from slightly above. Everything outside the cube is Clear's colour and everything inside is one
of the two checker colours: those two facts together are what say the program's own matrices, its
texture and its blend state all arrived.

**It makes no window**, so there is nothing live to look at. The demo passes a null `hDeviceWindow`
to `CreateDevice` and never calls `CreateWindowExW` - legal Direct3D, and the reason `lp_frame_snap`
exists - so a `--windowed` run of it is a windowless run that draws and exits. To watch it turn,
take a frame every few of its frames and join them; the demo adds 0.02 rad per frame, so frame
9n+1 is about n*10.3 degrees and 36 runs cover a full turn:

```sh
tools/gui_build.sh tests/linux/d3d9/third_party/rotating-cube/main.cpp \
                   tests/linux/d3d9/third_party/shim/f4_shim.cpp build/win/f4.exe
env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen F4_FRAMES=1 \
    DAISY_SHOT=/tmp/f4.png tools/gui_run.sh build/win/f4.exe   # builds build/linux/gui/gui-f4/gui-f4
rm -rf /tmp/spin && mkdir -p /tmp/spin
i=0; for k in $(seq 1 9 316); do
  env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen F4_FRAMES=$k \
      DAISY_SHOT=/tmp/spin/$(printf '%03d' $i).png \
      build/linux/gui/gui-f4/gui-f4 > /dev/null 2>&1
  i=$((i + 1))
done
ffmpeg -y -loglevel error -framerate 12 -i /tmp/spin/%03d.png -pix_fmt yuv420p /tmp/f4-spin.mp4
mpv --loop=inf /tmp/f4-spin.mp4
```

That is 36 offscreen runs and one three-second loop of the demo's own rotation. Nothing is drawn on
the desktop at any point, and `F4_FRAMES` is the shim's knob (it is the Emscripten frame loop), not
a runtime one - the runtime keeps every `DAISY_*` name out of the environment a Windows program sees.

When the picture is wrong, the trace is the first place to look: it prints the device, the FVF, the
wvp the program's matrices produced and the first four vertices' raw and clip-space values.

```sh
env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen DAISY_D3D_TRACE=1 F4_FRAMES=1 \
    DAISY_SHOT=/tmp/f4.png build/linux/gui/gui-f4/gui-f4
```

```
d3d9: device 800x600 format 0x16 (no window)
d3d9: draw: 24 verts, 36 indices, fvf 0x142, stride 24, pipeline 1
d3d9:   v0 raw -1 1 -1 | clip -1.84651 0.853157 4.38066 4.47628 -> ndc -0.412509 0.190595
```

That `4.47628` is the number the rung was opened for: with the matrix product written the wrong way
round it read `0.094`, and the cube's checker smeared across the frame in four blurred quadrants.

## The whole ladder, judged

```sh
bash tests/linux/gui/run.sh            # e1 e2 e3 e4 e5 e6
bash tests/linux/gui/run.sh e6         # just one lane
bash tests/linux/d3d9/run.sh           # f1, f2, f3, f4 - every rung phase 5 has
```

Each lane builds its PE, runs it offscreen with `DAISY_EVENTS`/`DAISY_SHOT`, and judges the captured
PNG (or the raw PCM) with `pngcheck.py`/`pcmcheck.py`. Exit 0 means every milestone passed; the log
of each run is left in `build/linux/gui/`.

## g1 - Dear ImGui, watched rather than judged

Every program above was written here, so every one of them knows what this runtime does. This one
does not: it is Dear ImGui v1.93.1's own `examples/example_win32_directx9`, built from the tag with
nothing changed. It puts a state block, pre-transformed vertices, an A8B8G8R8 font atlas and a
64-bit C++ build in front of the runtime all at once, and the frame it draws is the closest thing to
"a real program" this ladder has.

```sh
bash tools/imgui_build.sh                      # 6 s, upstream source, unmodified
tools/gui_run.sh build/win/imgui-dx9.exe       # a real window, on your desktop
```

There is no `DAISY_SHOT` here and no `SDL_VIDEODRIVER=offscreen`: this is the run you watch. Close
the window and the program must end by itself - that is the whole point of the quit path, and the
reason the rung exists. If it keeps spinning after the window is gone, the message loop is being
handed a `WM_QUIT` it can never take.

Worth doing in the window: drag the *Hello, world!* window by its title bar, collapse it, click the
*Button* (the counter goes up), untick *Demo Window* (the demo closes), tick *Another Window*, and
scroll the demo's long lists. Text that renders red instead of grey is a font atlas that arrived as
one channel; text that renders as boxes is a glyph quads bug; a demo window that will not resize is
the state block.

```sh
bash tests/linux/d3d9/run.sh g1                # the same program, judged
```

That lane runs it twice, offscreen: once closing at 300 ms and once clicking the demo window's
checkbox first, then checks the two PNGs - the demo window is there in the first and gone in the
second, and the text is neutral rather than one channel of the atlas.

## Double-click: an `.exe` opens with DAISY

`tools/daisy-open` is the same conversion, triggered from a file manager instead of a shell. It
builds the program once, caches the native ELF, and from then on runs the ELF - never the `.exe`,
never Wine, never an emulator or a JIT.

```sh
bash tools/daisy-install-handler.sh          # user-level: no root, no binfmt_misc
bash tools/daisy-install-handler.sh --uninstall
```

That writes `~/.local/share/applications/daisy-open.desktop`, makes it the default handler for
`application/x-ms-dos-executable`, `application/x-msdownload`,
`application/vnd.microsoft.portable-executable` and `application/x-dosexec` (`update-desktop-database`
+ `xdg-mime default`), and records the checkout in `~/.config/daisy/open.conf` - a file manager
inherits no environment, so `DAISY_ROOT` has to be written down. `--root DIR` points it at a
different checkout; `--uninstall` removes the desktop entry, drops its lines from
`~/.config/mimeapps.list` and leaves `~/.cache/daisy` alone.

The cache key is the SHA-256 of the `.exe` plus the DAISY commit, so a rebuilt runtime or an edited
program both miss and a hit is exactly the ELF that pair produced. A checkout with uncommitted
changes to tracked files adds `-dirty`, so a dirty runtime is never served an ELF a clean one made.

```
~/.cache/daisy/<sha16>-<commit>/
    <name>        the native ELF the shim runs
    meta.json     exe path, sha256, commit, subsystem, build time
    build.log     what the conversion said - the first place to look when one fails
```

A GUI program (PE subsystem 2) is built with `tools/gui_run.sh` under `DAISY_BUILD_ONLY=1` and then
executed with the working directory set to the folder the `.exe` lives in, so it finds its own data
files. A console program (subsystem 3) is built with `tools/linux_run.sh` and opened in `$TERMINAL`
(then `xdg-terminal-exec`, then `alacritty`), which holds the window open with the exit status.

Two notifications bracket every first run - *Converting `<name>` with DAISY, this takes a few
minutes* and *`<name>` converted in Ns* - so a slow conversion never looks like a dead double-click.
A failure is a notification with the first error line and the path of the full log, and exit code 1.

Judged on this laptop, headless, nothing on the desktop:

```sh
# console: the msys2 zstd, converted and run, 6.6 s then 0.06 s
S=/tmp/shim && mkdir -p $S && cp build/msys2/mingw64/bin/{zstd.exe,libzstd.dll,libz-1.dll} $S/
echo "hello daisy" > $S/file.txt
DAISY_OPEN_NO_TERMINAL=1 tools/daisy-open $S/zstd.exe --version
# *** Zstandard CLI (64-bit) v1.6.0, by Yann Collet ***
DAISY_OPEN_NO_TERMINAL=1 tools/daisy-open $S/zstd.exe file.txt   # $S/file.txt.zst: cwd is the exe's folder
DAISY_OPEN_NO_TERMINAL=1 tools/daisy-open $S/zstd.exe --version  # second run: cache hit, 0.06 s

# GUI: e1 through the shim, offscreen, 10.7 s then 0.8 s
export SDL_VIDEODRIVER=offscreen DAISY_EVENTS="400:close" DAISY_SHOT=/tmp/e1-shim.png
tools/daisy-open build/win/e1.exe            # prints "e1 ok", writes /tmp/e1-shim.png
python3 -I tests/linux/gui/pngcheck.py /tmp/e1-shim.png 200x120 count:0,0,200,40,cc0000,7000
```

`DAISY_OPEN_NO_TERMINAL=1` keeps a console program in the calling shell; `DAISY_OPEN_DRYRUN=1` prints
the paths and the subsystem and converts nothing. Both exist for tests - a real double-click uses
neither. `SDL_VIDEODRIVER`, `DAISY_SHOT` and `DAISY_EVENTS` pass through untouched, which is how the
GUI line above stays off the desktop.

Invalidating: delete `~/.cache/daisy` (all programs) or one `<key>` directory. Nothing else holds
state, and the checkout is never written to - builds land in its own gitignored `build/linux/`.

