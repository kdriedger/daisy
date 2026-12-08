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
program hands to `CreateVertexShader` / `CreatePixelShader` into `DAISY_LEARN_DIR`; `tools/d9v_bake.py`
turns each recording into SPIR-V, keyed by a hash of that bytecode, and writes the table the build
compiles in (`w64/linux/d9v_bake.inc`); the device only ever sees those blobs. A program whose
shaders were never recorded gets a traced `not implemented` line and a stubbed draw, not a silent
translation - the same contract the rest of the Windows modules live under.

f1 needs no shader at all: it calls `Clear` twice and `Present`s each frame.

## The ladder

| rung | what it proves | judged by |
|---|---|---|
| **f1** | the object model and present path: `Direct3DCreate9`, `CreateDevice`, `Clear`, `Present` twice | exit 0, `f1 ok`, `f1 client 240 x 160`, PNG solid `2060c0` |
| **f2** | geometry: `DrawPrimitiveUP`, `DrawPrimitive` from a locked vertex buffer, `DrawIndexedPrimitive` from a locked index buffer, FVF, the triangle | exit 0, `f2 ok`, four fills at four exact places, one interpolated colour |
| **f3** | shaders: SM2/SM3 recorded by a learn run, SPIR-V at build time, a textured spinning cube | PNG pixels at two known yaws |
| **f4** | a small real third-party D3D9 demo, end to end, nothing stubbed that its frame needs | exit 0, `f4: ran 1 frame(s)`, the cube at x 235..559 y 138..482, both checker colours present, Clear's navy everywhere outside |
| **g1** | Dear ImGui v1.93.1's own `example_win32_directx9`, upstream source unmodified: state block per draw list, pre-transformed vertices, an A8B8G8R8 atlas, a 64-bit C++ build | exit 0 after the window closes by itself, the demo window in the first frame and gone after a click, its text neutral rather than red |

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

## f2: green

```
== f2 triangle
f2 drew 4 fills, 2 through UP, 1 locked VB, 1 locked index buffer
f2 ok
shot build/linux/d3d9/f2.png 240x160 (last frame)
ok    solid:4,4,116,44,c81e28                    4480/4480 pixels are c81e28
ok    solid:124,4,236,44,1e9e4a                  4480/4480 pixels are 1e9e4a
ok    sample:119,20,c81e28,0                     is c81e28, c81e28 off by 0 (tolerance 0)
ok    sample:120,20,1e9e4a,0                     is 1e9e4a, 1e9e4a off by 0 (tolerance 0)
ok    sample:12,50,c81e28,30                     is c81e28, bb2431 off by 13 (tolerance 30)
ok    sample:228,50,1e9e4a,30                    is 1e9e4a, 229750 off by 7 (tolerance 30)
ok    sample:120,94,2050c8,30                    is 2050c8, 2251c4 off by 4 (tolerance 30)
ok    solid:4,102,236,156,2050c8                 12528/12528 pixels are 2050c8
ok   f2: 4 fills landed - UP, a locked vertex buffer, a gradient, and a locked index buffer
```

`tests/linux/d3d9/f2_triangle.c` draws three bands, each by a different path, so a failure names
itself: the top band's left half through `DrawPrimitiveUP`, its right half through a vertex buffer
that was `Lock`ed, written and `Unlock`ed and then bound with `SetStreamSource`, and the bottom band
through an index buffer bound with `SetIndices` and `DrawIndexedPrimitive`. The pixels either side of
x=120 are checked with zero tolerance, so both of the top draws are proven to have landed in their own
half and nowhere else.

Every fill uses one vertex colour for all its vertices, which makes a band's interior one exact value
the check can demand rather than a tolerance. The middle band is the exception on purpose: it is a
single triangle with red, green and blue corners, drawn from the stack, and its three corners are
checked with `sample:` - a new predicate that allows a per-channel tolerance at one pixel, because an
interpolated corner is the driver's arithmetic over a barycentric weight of ~0.96, not a value the
program chose.

## f3: green

```
== shaders: learn and bake
ok   f3: both shaders recorded from the bytecode the program shipped
ok   f3: f3_shaders.inc is what the .asm assembles to
ok   f3: w64/linux/d9v_bake.inc is what these shaders bake to
== f3 textured cube
f3 drew 2 frames of a textured cube, 2 shaders from the bake table
f3 ok
ok    solid:0,0,14,160,101820                    2240/2240 pixels are 101820
ok    solid:226,0,240,160,101820                 2240/2240 pixels are 101820
ok    sample:20,80,e04020,0                      is e04020, e04020 off by 0 (tolerance 0)
ok    sample:220,80,2040e0,0                     is 2040e0, 2040e0 off by 0 (tolerance 0)
ok    count:0,0,240,160,e04020,10000             10600 pixels of e04020 (need 10000)
ok    count:0,0,240,160,2040e0,10000             10600 pixels of 2040e0 (need 10000)
ok   f3 yaw 45: the second frame is the cube turned, wider than the first by the matrix
```

`tests/linux/d3d9/f3_cube.c` ships its two shaders the way a program does - as bytecode. The `.asm`
files under `tests/linux/d3d9/shaders/` are the source a person edits; `tools/d9v_asm.py` assembles
them into `f3_shaders.inc`, and the fixture hands those words to `CreateVertexShader` /
`CreatePixelShader`. Nothing in the runtime reads assembly. The test is two passes:

1. **learn** - `DAISY_LEARN_DIR` set, no SPIR-V needed: the run records the bytecode and exits 0.
2. **bake and check** - `tools/d9v_bake.py <learn-dir> -o w64/linux/d9v_bake.inc --check` must
   reproduce the committed table exactly, and `tools/d9v_asm.py --check` must reproduce the `.inc`
   from the `.asm`. Then the frames are judged.

The camera is orthographic and the cube turns 45 degrees per frame by one fixed matrix multiplied in
(no trig, so every run is bit-identical). At yaw 0 the front face is exactly x=45..194, y=30..129 and
the checker's blocks are 7252 pixels each; at yaw 45 the silhouette is exactly x=14..225. The pixels
the first frame calls background are cube in the second, which is the transform proven to have
reached the shader rather than the clear colour.

## f4: green

```
== f4 third-party demo
Failed to load test.png. Fallback to procedural texture.
Starting render loop...
f4: ran 1 frame(s)
shot build/linux/d3d9/f4.png 800x600 (last frame)
ok    solid:0,0,235,600,000040                   141000/141000 pixels are 000040
ok    solid:560,0,800,600,000040                 144000/144000 pixels are 000040
ok    solid:0,483,800,600,000040                 93600/93600 pixels are 000040
ok    sample:400,300,800020,0                    is 800020, 800020 off by 0 (tolerance 0)
ok    count:235,138,560,483,800020,20000         38076 pixels of 800020 (need 20000)
ok    count:235,138,560,483,8080a0,20000         37992 pixels of 8080a0 (need 20000)
ok   f4: the demo's cube is where its own matrices put it, both checker colours present
```

`tests/linux/d3d9/third_party/rotating-cube/main.cpp` is not this repo's code: it is
`examples/01-rotating-cube` from LostMyCode's **d3d9-webgl**, unmodified, with its MIT notice beside
it. It was written for Emscripten, so the two things it wants from its host are supplied by
`third_party/shim/f4_shim.cpp` - `emscripten_set_main_loop` and a `LoadTextureFromFile` - and every
Direct3D call in the frame is the demo's own: `Direct3DCreate9`; a device created with no window at
all; `SetTransform` for world, view and projection; `SetFVF`; a 64x64 texture it creates, locks and
fills with its own checker; a managed vertex buffer and a managed index buffer; `SetTexture`; the
render states a fixed-function demo sets; `DrawIndexedPrimitive`; `Present`. That is the point of the
rung: code nobody here wrote, answering nothing but this runtime's `d3d9.dll`.

Two things about it are the shim's, and both are visible in the log above. The texture load fails
because `test.png` is not there, and the demo's own documented fallback draws the checker it makes
itself - the lane greps for that line, so a run that took some other path fails rather than passes.
And the frame loop runs `F4_FRAMES` times (default 1) and returns, where a browser would keep it
running, so the program exits with a frame a test can name.

The device is windowless on purpose: `hDeviceWindow` is null and the demo never creates a window,
which is legal Direct3D and is why `lp_frame_snap` exists. There is no desktop in this rung, so the
frame is judged where it is: 800x600, the demo's own 45-degree perspective from eye (0,3,-5), world
rotation 0.02 on the first frame. The cube is at x 235..559, y 138..482; everything outside that is
Clear's `000040` navy, which is what pins the transform - a cube in the wrong place, or a plane
stretched over the frame, fails on that band alone. Inside, both checker colours (`800020` and
`8080a0`: the demo's red and white, each at alpha 128, src-alpha blended over that navy - its vertex
colours are all opaque white, so the pair is the texture's) are present in ~38,000 pixels each,
which is what pins the texture, the sampler and the blend state at once; a frame that lost its
texture is a flat quad of neither.

## The defect f4 found: a row-vector product written on the wrong side

Every fixed-function vertex shader in `w64/linux/shaders/` began life as `vec4(aPos, 1.0) * pc.wvp`,
with the world-view-projection matrix uploaded exactly as D3D stores it - row-major, the 16 floats in
the order `SetTransform` was handed them. A shader `mat4` reads those bytes as *columns*, so `wvp` in
the shader is the transpose of the matrix the program set, and multiplying a row vector by that
transpose computes Wᵀ·v instead of the v·W D3D defines. An identity matrix is its own transpose, which
is why this survived three rungs.

f1-f3 could not see it. f2's fixed-function draws set no transform at all, so they ran on identity
matrices. f3 draws through shaders the fixture ships, and the fixture already transposes before it
uploads, for the same reason and with a comment saying so. f4 sets all three matrices with
`SetTransform` and multiplies them in the shader, so the error finally has a number: on the cube's
first vertex the clip-space w came out 0.094 where the view says 4.476. That is why it did not look
like a transform bug - the plane of the cube stayed where it belonged and the checker smeared over
the whole frame in four blurred quadrants, which is the frame the rung was opened on.

The fix is to write the product with the matrix on the left: `pc.wvp * vec4(aPos, 1.0)`. Read the
uploaded rows as columns and the transpose cancels - the result is the components of v·W. Nothing in
C changes and nothing transposes at the call site, and the shader's header now says which product
this is and which one it is not. What named it was `DAISY_D3D_TRACE=1`: the device prints `wvp` and
the first four vertices' raw, clip-space and NDC values, so a wrong w is a number on stderr rather
than a mystery in a PNG.

Also on the way, and caught by running f1-f3 after the checkpoint: `tools/gui_build.sh` handed
`-std=c++17` to `.c` sources, which clang rejects outright. The dialect flags follow the extension
now - `-std=c++17 -fno-exceptions -fno-rtti` for a `.cpp` (this target has no C++ runtime to unwind
through), and nothing for a `.c`, where clang already picks C.

## Three defects f3 found

* **`CreateTexture` read its arguments one slot low.** Every other helper takes `a[0]` as the
  interface - the generated thunks put `this` in slot zero - but `d9v_create_texture` read `a[0]` as
  Width, so the `Usage` flag arrived as the format and every texture was refused as
  `format 0 has no Vulkan format`. The 1x1 white fallback texture had the matching bug the other way,
  which is how the two conventions could both look plausible; both are on `a[0] == this` now.
* **The header could not name a vertex declaration.** `tools/d3d9_enums.txt` had no
  `D3DDECLTYPE`/`D3DDECLUSAGE` enums and no `D3DTS_WORLD`, and its `D3DTEXTUREFILTERTYPE` was eight
  comment lines where POINT/LINEAR/ANISOTROPIC had been, so no fixture could ask for point sampling.
  The generator also emitted those placeholder lines as `//,` into the header; it now drops them.
* **Shader constants are the transpose.** `m4x4` bakes to `dot(v, c#)`, so the constant registers
  hold the matrix's *columns*, not the row-major matrix a program keeps. Uploading the row-major
  matrix turned the cube about the wrong axis - the first render was 94 pixels wide and 127 tall
  instead of 212 by 100 - and nothing in the API says so, because on Windows every program gets this
  from D3DX or from `SetTransform`. The fixture transposes, and says why in a comment for the next
  person who writes one.

## Three defects f2 found

* **One staging buffer served every draw.** Vertices were copied into a single mapped buffer as each
  draw was recorded, but the command buffer is not executed until `Present` - so all four draws read
  the last upload and the frame came back as one band, in the colour of whichever draw was recorded
  last. Upload memory is now an arena: each draw takes its own slice, and the arena is only rewound
  once the frame has been submitted and waited on. A frame that fills an arena starts another one,
  because commands already recorded still point into the old one.
* **The depth image was never transitioned.** `Clear` and the pipeline both assume
  `DEPTH_STENCIL_ATTACHMENT_OPTIMAL`; nothing moved the image out of `UNDEFINED`, so every fragment
  was depth-tested against uninitialised memory and lost. The black frame looked exactly like a
  culling bug and was not one. `frame_open` now barriers the depth image the way it already did the
  colour one.
* **The cull map was inverted.** `D3DRS_CULLMODE`'s default (`D3DCULL_CCW`) and the y flip in the
  vertex shader cancel: a triangle that looks clockwise to D3D is clockwise to the rasteriser too, so
  the front face maps straight across and only the culled side changes.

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

## g1: green

Every rung above was written here, so each of them was written by someone who knew what the runtime
does. Dear ImGui's DX9 example was not: it is v1.93.1's `examples/example_win32_directx9`, built
from the tag by `tools/imgui_build.sh` with nothing changed but the flags, and it needs four things
at once that no earlier rung asked for.

A **state block per draw list** - `CreateStateBlock` with `D3DSBT_ALL`, `Capture`, then `Apply`
before each `DrawIndexedPrimitive`, because ImGui snapshots the D3D state around its own draws and
expects the snapshot to come back - which is why the block is a whole-state copy rather than a
diff. **Pre-transformed vertices**: `D3DFVF_XYZRHW|DIFFUSE|TEX1`, stride 28, so the fixed function
pipeline gained a baked `ff_xyzrhw_diffuse_tex1` pair whose push constants are 96 bytes (wvp, then
viewport, then depth range) because the w divide has already happened and the viewport has to be
applied by hand. **An A8B8G8R8 atlas**, which is D3DFMT 32 and not D3DFMT 28. And a **message loop
that ends when its window does**.

```
d3d9: device 1280x800 format 0 (no window)
d3d9: draw: 900 verts, 177 indices, fvf 0x144, stride 28, pipeline 1
d3d9:   pre-transformed: viewport 0 0 1280 800, depth 0..1
shot build/linux/d3d9/g1_open.png 1280x800 (last frame)
```

### The defect g1 found: a quit that could never be taken

The first run drew every frame correctly and then never ended. The trace said why:

```
u32: 0x1779af410 msg 10 wp 0 lp 0        WM_CLOSE
u32: 0x1779af410 msg 2 wp 0 lp 0         WM_DESTROY, PostQuitMessage
u32: PeekMessage yields WM_QUIT 0        ... 731388 times in two seconds
```

`take_msg` handed `WM_QUIT` over on *every* `PeekMessage` call and never cleared the flag. The shape
most programs write is

```c
while (::PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
    TranslateMessage(&msg); DispatchMessage(&msg);
    if (msg.message == WM_QUIT) done = true;
}
```

and that loop only looks at `done` once `PeekMessage` reports the queue empty, which never happened:
the program set `done` 731388 times and read it none. Disassembling the PE at the call site showed
the comparison was right - `cmpl $0x12,-0x18(%rbp)` on the same `msg` the runtime had filled - so the
message loop was not misreading the message, it was never given an empty queue. `WM_QUIT` is now a
thread message that is taken once and cleared by the removal, is invisible to a `PeekMessage`
filtered by `hwnd`, and `rm` is honoured instead of forced to `PM_REMOVE`.

### The defect g1 found: a four-byte format read as one byte

With the loop fixed the frame appeared, and it was red. `A8B8G8R8` is `D3DFORMAT` 32 and had been
falling through to the same case as `A8`, which is 28: the texture was created single-channel over
four-byte pixels, so every texel sampled as `(r, 0, 0, 1)`. Nothing failed - `CheckDeviceFormat`
answered yes for 32, the CreateTexture succeeded, and the font atlas arrived as red text on windows
tinted dark red while the clear colour, which no texture touches, was correct.

That is what `pngcheck.py`'s `grey:` assertion is for. It counts pixels that are neutral and bright,
which text in a box of a known colour has and one channel of an atlas never does: the fixed frame
scores 1939 of them, the red frame 0.

## Running it

```sh
bash tests/linux/d3d9/run.sh f1          # build the PE, convert, run headless, judge the PNG
bash tests/linux/d3d9/run.sh f4          # the third party demo, and its 800x600 frame
bash tests/linux/d3d9/run.sh g1          # Dear ImGui's example, closed once and clicked once
DAISY_D3D_TRACE=1 bash tests/linux/d3d9/run.sh f1   # plus the device's own trace on stderr
```

`bash tests/linux/d3d9/run.sh` with no argument runs every rung in order; `PLAYTEST.md` carries the
hand-run commands, including how to watch the f4 demo turn and how to run Dear ImGui in a real
window.

A rung can also be run by hand, which is what to do when the lane says something surprising:

```sh
tools/gui_build.sh tests/linux/d3d9/f1_clear.c build/win/f1.exe
env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen \
  DAISY_SHOT=/tmp/f1.png tools/gui_run.sh --windowed build/win/f1.exe
python3 -I tests/linux/gui/pngcheck.py /tmp/f1.png 240x160 solid:0,0,240,160,2060c0
```


## PHASE 5b, rung h2: DXBC in, a triangle out

h1 proved the object model answers - a device, a context, a swap chain, a clear. h2 proves the part
that makes the API worth having: two shaders a program compiled itself, an input layout that maps
the program's struct onto the shader's registers, a vertex buffer, a viewport, and `Draw(3)`.

The shaders are the hard constraint. Nothing here compiles a shader while a program runs, so the
bytes the program hands `CreateVertexShader` have to have been seen before it was. `tools/d11v_dxbc.py`
reads real DXBC containers (the `SHDR` program, its `ISGN`/`OSGN` signatures), translates the subset
h2 needs - `dcl_input`, `dcl_output`, `dcl_constant_buffer`, `dcl_temps`, `mov`, `mul`, `add`, `dp4`,
`ret` - into GLSL 450, and runs that through `glslangValidator` at build time. The result is
`w64/linux/d11v_spv.inc`: SPIR-V keyed by FNV-1a64 of the blob's own bytes. The parser is not written
from memory - its opcode and operand-layout constants come from Microsoft's
`d3d11TokenizedProgramFormat.hpp`, and it has a corpus gate that walks the shader blobs out of a
Windows `d2d1.dll` - the run this rung was judged on reads `326 containers, 323 shader programs
(sm 4.0: 276, sm 5.0: 47), 13733 instructions, 0 errors` - so a change to the reader is measured
against what Microsoft's own compiler emitted rather than against a fixture that agrees with it.

At run time a shader object is a hash lookup. A blob the bake never saw still produces an object -
that is what the program tracks and releases - but it carries no `VkShaderModule`, and every draw
that would use it is traced and dropped. The API's contract here is the one phase 5's D3D9 side
keeps: refuse to guess, and say so on stderr.

Three things the D3D11 API hides and this layer cannot:

* **Vertices are staged at draw time.** D3D11 lets a program rewrite a vertex buffer and draw again
  in the same frame. The frame's command buffer is not executed until `Present`, so reading the
  program's buffer in place would give every earlier draw the last upload. Each draw copies its slice
  into one host-visible staging buffer; the arena rewinds only after the submission has been waited on.
* **The pipeline is assembled from state that arrives in pieces.** Vulkan wants it all at once, so
  the first draw that has enough of it builds a pipeline and the result is cached under the state
  that can actually change it: the two shader blobs, the input layout, the topology and the target
  formats.
* **D3D's clip space is y-up and Vulkan's is y-down.** The flip lives in the baked vertex shader (one
  negated `gl_Position.y`), which is why the fixture's apex-up triangle is a test of the bake and not
  just of the rasteriser.

The frame is the judge, and it is judged where the interpolation is. The three vertices are pure red,
green and blue at the corners of a 240x160 frame, so an interior pixel is a statement about the
vertex shader, the layout, the viewport and the rasteriser at once: at 120,20 the frame is `f60504`,
at the centroid 120,101 it is `555655`. The triangle's apex is at y 17 and its base spans x 12..227, so
the clear colour `101820` still fills the three bands outside it - that is what catches a viewport
that ignored the frame or a triangle that was drawn upside down.

### The defect h2 found: a rendering pass with no layers

The first honest h2 frame was pure black - every pixel zero, including the bands the triangle could
not reach, which is not what a wrong triangle looks like. The clear had run: `DAISY_D3D_TRACE=1`
printed `clear rtv ... to 0.0627451 0.0941176 0.12549`. What had not run, in any previous rung, was
`vkCmdBeginRendering`.

h1 only ever cleared, and `ClearRenderTargetView` is a transfer clear - it never opens a render pass.
So `d11v_scope_open` had been compiled, never executed, and its `VkRenderingInfo` never had
`layerCount` set. Zero layers is not a small pass, it is an invalid one: the driver is free to do
nothing with everything inside. Setting `ri.layerCount = 1` turned the frame from black to the
triangle in one line. The same function's colour barrier also carried `srcAccessMask = 0`, which
would have let the pass's load read memory the transfer clear had written without those writes being
made available; that changed to `VK_ACCESS_MEMORY_WRITE_BIT` at the same time. It was not the cause,
but it was the same class of bug - a state h1 never had to fill in.

Both are what a rung is for: h1 could not have found either, and neither is visible from a header.

```sh
bash tests/linux/d3d11/run.sh h2          # build the PE, convert, run headless, judge the PNG
DAISY_D3D_TRACE=1 bash tests/linux/d3d11/run.sh h2   # plus hashes and pipeline keys on stderr
```

## PHASE 5b, rung h3: a texture, constants and depth

h2 proved two shaders, a layout and a `Draw`. h3 proves the three things a program puts *between*
its shaders and its geometry, and each one is drawn so that its failure is a different picture:

```
== h3 textured cube, constants and depth
h3 depth 240 x 160 format 40
h3 shaders vs 564 bytes ps 296 bytes
h3 layout elements 2 stride 20
h3 buffer 720 bytes, 36 vertices
h3 constants 64 bytes
h3 textures 2x2 and 1x1, nearest
h3 ok
shot build/linux/d3d11/h3.png 240x160 (last frame)
ok    solid:0,0,240,40,101820                    9600/9600 pixels are 101820
ok    solid:0,0,80,160,101820                    12800/12800 pixels are 101820
ok    solid:82,42,158,56,ffffff                  1064/1064 pixels are ffffff
ok    solid:82,56,96,104,ffffff                  672/672 pixels are ffffff
ok    solid:96,56,120,80,ff0000                  576/576 pixels are ff0000
ok    solid:120,56,144,80,00ff00                 576/576 pixels are 00ff00
ok    solid:96,80,120,104,0000ff                 576/576 pixels are 0000ff
ok    solid:120,80,144,104,ffff00                576/576 pixels are ffff00
ok    absent:96,56,144,104,ffffff,0              0 pixels of ffffff, allowed 0
ok   h3: one vertex buffer, two constant-buffer matrices, four texels, and a far cube the depth buffer kept out
```

`tests/linux/d3d11/h3_cube.c` draws **one** unit cube vertex buffer twice, and the only thing that
differs between the two calls is sixty-four bytes written into constant buffer slot 0 - a row-major
matrix whose scale and z translate change. So two cubes of different size in different places is a
picture of the constant buffer arriving in the vertex shader: at scale 0.60 and z -0.20 the cube is
48x48 pixels centred at 120,80, at scale 0.95 and z +0.20 it is 76x76. Nothing in the vertex buffer
knows which cube it belongs to.

The near cube samples a 2x2 texture - red, green, blue, yellow - through a point sampler, so its face
is four exact 24x24 blocks of colour and the check can demand `solid:` rather than a tolerance. A
frame that lost its texture is grey; one that lost the sampler's addressing is smeared; one whose UVs
are wrong moves the blocks. The far cube samples a 1x1 white texture, and it is drawn **second**, which
is the whole point: on a correct depth buffer its middle is rejected where the near cube covers it and
its rim survives, so `solid:` white on the rim (82,42 to 158,56) and `absent:` white inside the near
cube's face are one statement about `VkCompareOp` and the depth clear. The picture without a depth
attachment - the probe that found this rung's defect - is 5776 white pixels and no colour at all.

### The defect h3 found: a float that was never in the integer registers

The first h3 frame with a depth target bound was pure clear colour, while the same frame with the
depth target unbound drew the far cube exactly where the matrix put it (76x76, 5776 pixels). Geometry,
rasterisation, the pass and the descriptor set were all fine; every fragment was losing a depth test it
should have won.

`ClearDepthStencilView(pDSSV, ClearFlags, float Depth, UINT8 Stencil)`. The generated thunk took
twelve `uint64_t` arguments and the runtime read `Depth` from `a[3]` - but a Windows x64 call puts a
float in `xmm0` and gives it *no* slot in the integer sequence, so `a[3]` is `Stencil`. The fixture
passes `Stencil = 0`, so the depth buffer was cleared to 0.0 and `LESS` rejected everything: a bug that
looks identical to an upside-down winding, a broken pipeline and a missing attachment.

The fix is in the thunk generator, not in one method: every thunk also takes eight doubles, `d11v_call`
receives them as bit patterns beside the integers, and `fbits32(x[0])` recovers the float. The comment
in `tools/gen_d11v_tables.py` says why, because the next floating-point argument a program passes will
otherwise be read out of the wrong register exactly the same way.

Two smaller things came with h3 and are worth naming:

* **The two constant-buffer slot spaces are separate.** `VSSetConstantBuffers(0)` and
  `PSSetConstantBuffers(0)` are different buffers in D3D11, and a shared descriptor set that put both
  at binding 0 would silently give one stage the other's constants. Vertex constants are bindings 0..3
  and pixel constants 8..11, so a program's `cb0` means the same slot in either stage.
* **A descriptor set cannot be rewritten inside a frame.** The frame's command buffer is not executed
  until `Present`, so a set rebuilt for each draw would give every earlier draw the last write. Each
  draw allocates its own set from a pool that is reset once the submission has been waited on; the
  constants are staged at draw time for the same reason the vertices already were.

`Map` also had to answer `HRESULT` rather than `void`, which is what the SDK says and what a program
checks; the runtime had been returning nothing and every fixture had ignored it.


## PHASE 5b, rung h4: Dear ImGui's DX11 example (open)

g1 was the DX9 example and needed no shader compiler: its back end ships pre-transformed vertices
through the fixed-function pipeline. `example_win32_directx11` is the same program on the other API,
and it is the first specimen on this ladder whose shaders exist as **HLSL text**: `imgui_impl_dx11.cpp`
holds two string literals and calls `D3DCompile` on them every time the device objects are created.
Nothing here may compile a shader while a program runs, so that call is the rung.

What is already proven, on this host, as of this commit:

* The example builds unmodified: `bash tools/imgui_build.sh --dx11` produces a 1.3 MB PE from Dear
  ImGui v1.93.1. MinGW ships no import library for `d3dcompiler_47.dll`, so the script makes one with
  `llvm-dlltool` for the two symbols the example imports. `--dx9` with no argument still builds the
  g1 program, and g1 is green again on the rebuilt binary.
* `tools/gui_run.sh` converts it and links it: `w64: imgui-dx11.exe at 0x140000000, 123 imports
  (9 missing), DllMain ok`.
* It then dies at `imgui-dx11.exe+0xd22f1` with `0xc0000005`, and the last line before it is
  `d3d11: ID3D11Device.QueryInterface: no IDXGIDevice`. `ImGui_ImplDX11_Init` walks
  `device -> IDXGIDevice -> IDXGIAdapter -> IDXGIFactory` to log the adapter, and v1.93.1 keeps its
  own `pd3dDevice` assignment *inside* that walk: with no `IDXGIDevice` the pointer stays null and
  the back end's next `AddRef` is a call through nothing. The three DXGI interfaces are part of the
  rung, not an option.

The nine missing imports, with `W64_MISSING=1`:

```
D3DCOMPILER_47.dll!D3DCompile    USER32.dll!OpenClipboard     USER32.dll!EmptyClipboard
USER32.dll!CloseClipboard        USER32.dll!GetClipboardData  USER32.dll!SetClipboardData
USER32.dll!IsWindowUnicode       USER32.dll!GetKeyboardLayout SHELL32.dll!ShellExecuteW
```

`d3dcompiler_47.dll` is answered now, in `w64/linux/d11v_thunks.c`. `D3DCompile` hashes the
(entry, target, source) it was handed, writes the source under `DAISY_LEARN_DIR` when that is set,
and answers **`E_FAIL`** with a trace: a compile that has no bake behind it must not answer `S_OK`,
because a program checks `FAILED(hr)`, passes, and calls `Release` through the null blob it was
given. The eight USER32/SHELL32 imports are still missing and are what the back end uses for the
clipboard, `IsWindowUnicode`, the keyboard layout id and `ShellExecuteW`.

So h4 is three pieces of work, and only the first is architectural:

1. **`D3DCompile`, answered by a bake, not by a compiler.** The plan is the one f3 and h3 already use,
   one step earlier in the pipeline: the two HLSL strings are recorded by a learn run, each is
   transcribed once into DXBC assembly beside it (`w64/shaders/d3d11/im_*.asm`, which
   `tools/d11v_dxbc.py --asm` assembles), and a table keyed by FNV-1a64 of the source bytes plus entry
   and target maps the program's own call to the blob. The runtime hashes the string it was handed,
   and refuses - traced, `E_FAIL` - for source the bake never saw. `D3DCreateBlob` returns an
   `ID3DBlob` the runtime owns: `GetBufferPointer`, `GetBufferSize`, `Release`.
2. **DXGI as ImGui reaches it**: `IDXGIDevice`, `IDXGIAdapter`, `IDXGIFactory`, each only for the
   `GetParent` walk above plus an adapter description. Without them the back end never records the
   device it was given.
3. **The API surface ImGui's DX11 back end uses that h1-h3 never touched**: `IASetIndexBuffer`,
   `DrawIndexed`, `CreateRasterizerState`/`RSSetState`, `CreateBlendState`/`OMSetBlendState` with a
   blend factor and sample mask, and `UpdateSubresource` into a **texture** (the font atlas is
   uploaded that way, and only buffers are backed today).

Then the judged frame is g1's: the demo window in the first frame, gone after a click, its text
neutral rather than one channel of an atlas, plus the drag witness g2 established. The example reads
`DAISY_EVENTS` exactly as the DX9 one does, so the same scripted clicks land on the same widgets.
