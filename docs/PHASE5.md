# PHASE 5: Direct3D 9 on Vulkan

Phase 4 put real Win32 windows on an SDL3 surface; a program that draws with GDI now paints. Most of
the programs this project exists for do not draw with GDI - they create a `Direct3DCreate9`
device and talk to a swap chain. Phase 5 is that device.

## What is not used, and why that is the point

No Wine, no DXVK, no vkd3d, no emulator, no JIT. Those are the programs that already solve this
problem, so importing one would prove nothing about DAISY: the interesting question is not whether
a D3D9 program can reach a Vulkan driver, it is whether a *converted Windows binary* can, with the
runtime this repo already has. The D3D9 API surface is answered by `w64/linux/d9v_*.c`, in the same
process, through the same COM vtables the program was compiled against.

## The shape: a back buffer, not a swapchain

`d9v_core.c` opens one Vulkan 1.3 instance, one device and one command buffer per frame. There is no
`VkSurfaceKHR` and no `VkSwapchainKHR`: a D3D9 back buffer is an image this layer owns, and `Present`
copies it into a host-visible buffer, then hands those pixels to phase 4's window
(`lp_frame_argb`). That is the same path a GDI `WM_PAINT` takes to the screen, which is why one PNG
check judges a GDI fixture and a D3D9 fixture alike.

Two consequences worth stating:

- **A frame a desktop sees is a frame the test can read.** The readback is not a debug hook bolted on
  for tests; it is how Present works, so `pngcheck.py` measures the artefact the compositor got.
- **Correct before fast.** One command buffer, submitted and waited on at Present. A demo at 20 fps
  does not need frames in flight, and `vkQueueWaitIdle` is the difference between a race that shows
  up once a week and no race at all.

Dynamic rendering (`VkPhysicalDeviceVulkan13Features.dynamicRendering`) is what the frames are built
on, so the device selection asks for Vulkan 1.3 and says so when it cannot find one:
`no Vulkan 1.3 device: dynamic rendering is what Present is built on`.

## Shaders arrive as SPIR-V, from a build-time tool

Nothing compiles or translates a shader while a program runs. A learn run records the bytecode a
program hands to `CreateVertexShader` / `CreatePixelShader` into `W64_LEARN_DIR`; a build-time tool
turns the recorded bytecode into SPIR-V; the device only ever sees those blobs. A program whose
shaders were never recorded gets a traced `not implemented` line and a stubbed draw, not a silent
translation - the same contract the rest of the Windows modules live under.

f1 needs no shader at all: it calls `Clear` twice and `Present`s each frame.

## The ladder

| rung | what it proves | judged by |
|---|---|---|
| **f1** | the object model and present path: `Direct3DCreate9`, `CreateDevice`, `Clear`, `Present` twice | exit 0, `f1 ok`, `f1 client 240 x 160`, PNG solid `2060c0` |
| f2 | geometry: `DrawPrimitive`/`DrawIndexedPrimitiveUP`, vertex/index buffers, FVF and vertex declarations, the triangle | PNG geometry checks |
| f3 | shaders: SM2/SM3 recorded by a learn run, SPIR-V at build time, a textured spinning cube | PNG pixels at known frames |
| f4 | a small real third-party D3D9 demo, end to end, nothing stubbed that its frame needs | its own screen, read back |

Every rung is headless. `tests/linux/d3d9/run.sh` clears `DISPLAY` and `WAYLAND_DISPLAY`, runs with
`SDL_VIDEODRIVER=offscreen`, and captures through `DAISY_SHOT`; nothing in the lane may open a window
on the desktop it is running on.

## f1: green

```
== f1 device and clear
f1 device 240x160
f1 ok
shot build/linux/d3d9/f1.png 240x160 (last frame)
ok    solid:0,0,240,160,2060c0                    38400/38400 pixels are 2060c0
ok   f1: Clear reached the window through a Vulkan image and a readback
```

`tests/linux/d3d9/f1_clear.c` is a PE32+ Windows program built by `tools/gui_build.sh` and run as a
native ELF by `tools/gui_run.sh`, like every fixture since e1. It clears frame 1 to `103050`, clears
frame 2 to `2060c0` and presents each: the frame the test reads must be frame 2, so a device that
never transitions out of the first clear fails the pixel check rather than passing on a stale image.

The struct layout is asserted by the fixture, not trusted: `sizeof(D3DPRESENT_PARAMETERS) == 64`,
`hwnd` at 32, `AutoDepthStencilFormat` at 44, and the `Clear` slot 8 bytes wide - a mismatch there
would corrupt memory before any pixel was written.

## Three defects f1 found on the way, all in code older than phase 5

- **`tools/lds_gen.py` put the PLT's lazy-binding slots under `RELRO`.** The `.got` rule's
  `*(.got.*)` wildcard swallowed lld's synthetic `.got.plt`, and both were tagged `:relro`, so the
  loader's first lazy bind wrote to a page it had already made read-only - SIGSEGV inside `ld.so`,
  before `main`. `.got.plt` is now its own page, outside the RELRO range. `-Wl,-z,now` is also in
  both run scripts: nothing in this runtime wants a lazy bind.
- **`w64/w64.h` declared `arc4random_buf`/`arc4random_uniform` as static inline.** glibc 2.36+ has
  both in `<stdlib.h>`, and a translation unit that includes Vulkan's headers pulls `<stdlib.h>` in
  first, so the declarations collided. glibc 2.36+ now uses libc's pair; older glibc and macOS keep
  the `getrandom` implementation.
- **The generated vtbl thunks left `this` out of their argument array.** `d9v_api.c` and
  `d9v_dispatch.c` index from `a[0] == this`, but the thunk filled `a[]` with the ten register
  arguments only, so every parameter was read one slot early: `CreateDevice` read the hwnd as
  `BehaviorFlags`, `Clear` read `Count` as its flags. `tools/gen_d9v_vtbl.py` emits `this` as `a[0]`
  now and both tables are regenerated from `tools/d9v_ifaces.txt`.

## Running it

```sh
bash tests/linux/d3d9/run.sh f1          # build the PE, convert, run headless, judge the PNG
DAISY_D3D_TRACE=1 bash tests/linux/d3d9/run.sh f1   # plus the device's own trace on stderr
```

A rung can also be run by hand, which is what to do when the lane says something surprising:

```sh
tools/gui_build.sh tests/linux/d3d9/f1_clear.c build/win/f1.exe
env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen \
  DAISY_SHOT=/tmp/f1.png tools/gui_run.sh --windowed build/win/f1.exe
python3 -I tests/linux/gui/pngcheck.py /tmp/f1.png 240x160 solid:0,0,240,160,2060c0
```
