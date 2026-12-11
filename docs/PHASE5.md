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


## PHASE 5b, rung h4: Dear ImGui's DX11 example

g1 was the DX9 example and needed no shader compiler: its back end ships pre-transformed vertices
through the fixed-function pipeline. `example_win32_directx11` is the same program on the other API,
and it is the first specimen on this ladder whose shaders exist as **HLSL text**: `imgui_impl_dx11.cpp`
holds two string literals and calls `D3DCompile` on them every time the device objects are created.
Nothing here may compile a shader while a program runs, so that call was the rung. It was also the
first specimen whose Win32 back end asks the operating system for things no fixture had asked for -
the clipboard, the keyboard layout, whether a window is Unicode, and the shell.

It passes, and the gate is g1/g2's four lanes on the dx11 build:

```
== h4 dear imgui dx11 example
ok   h4: the Dear ImGui dx11 example's own shaders, clicked and dragged
```

The first frame is two windows on the example's clear colour, and the hello window's glyphs are
`grey:` inside a 150-luma window - the font atlas arriving with all three of its colour channels,
not a single-channel R8 texture sampled as `(r, 0, 0, 1)`. A click at 76,113 in the client area, the
demo window's checkbox, removes the demo window from the right and leaves the hello window where it
was. A title-bar drag from 200,88 to 600,400 moves the window by the pointer's own delta, so
`h4_drag1.png` is judged against `h4_drag0.png` rather than against a rectangle somebody typed.
`DAISY_WIN_ORIGIN=140,70` puts the compositor somewhere other than where the program asked, so the
pointer verbs are SDL's client-space ones and a click mapped one window origin away cannot pass.

A green frame from the wrong shaders would not be this rung, so the trace is checked before any pixel
is. These are the lines the gate demands, and they are one run of the example's first frame:

```
d3d11: D3DCompile main (vs_4_0) hash 5cde7f16439f2039 from the bake (im_vs.dxbc, 1080 bytes)
d3d11: CreateVertexShader: 68ad9f2337ce07bf, 996 words of SPIR-V
d3d11: D3DCompile main (ps_4_0) hash 99732bb01ae2fb94 from the bake (im_ps.dxbc, 376 bytes)
d3d11: CreatePixelShader: b38a89fc6b3750ab, 382 words of SPIR-V
d3d11: pipeline da563c1441305f10: 3 element(s), topology 4, colour 44
d3d11: DrawIndexed: vertex 0 pos 650,39 uv 0.000976562,0.00390625 colour ff262626 (stride 20)
```

### D3DCompile is answered by a bake, and the bake is the only compiler

The path is f3's, one step earlier in the pipeline. A run with `DAISY_LEARN_DIR=build/learn-dx11`
writes each call it cannot answer as `<hash>.hlsl`, with a `DAISY-HLSL 1` header naming the entry,
the target and the byte count. The hash is FNV-1a64 over `entry\0`, `target\0` and the source bytes
exactly as the program passed them; the thunk computes the same one it prints.

`w64/shaders/d3d11/hlsl.map` is the bake's index, one line per source:

```
#   <hash>  <dxbc>  <entry>  <target>
5cde7f16439f2039  im_vs.dxbc  main  vs_4_0
99732bb01ae2fb94  im_ps.dxbc  main  ps_4_0
```

Each source is transcribed once, by hand, into DXBC assembly beside it (`im_vs.asm`, `im_ps.asm`);
`tools/d11v_dxbc.py --asm` assembles the assembly and `--bake` converts it to SPIR-V in
`w64/linux/d11v_spv.inc`. `tools/d11v_hlslh.py` turns the map into `w64/linux/d11v_hlsl.inc`, and
`run.sh` refuses to run on a stale one of either: a blob whose bytes moved without its bake being
re-run is a device that cannot find its SPIR-V, which looks exactly like a program that never drew.

At run time the thunk hashes what it was handed and, on a hit, returns an `ID3DBlob` the runtime
owns - `QueryInterface` answers `E_NOINTERFACE`, `AddRef`/`Release` count, `GetBufferPointer` and
`GetBufferSize` are the bake's own DXBC - so `CreateVertexShader`'s hash of those bytes finds the
SPIR-V by construction rather than by luck. A miss is `E_FAIL`, traced with the hash a bake would
need. The alternative is what a missing stub did: answer `S_OK` with a null blob, which ImGui
accepted and then called `Release` through at `imgui-dx11.exe+0xd22f1`, `0xc0000005`. A compile
nobody can do has to be a failure the program can check.

### The defect h4 found: a cbuffer matrix read down the columns

HLSL's `mul(M, v)` on a cbuffer matrix reads register `cb0[j]` as **column** j, because that is how
D3D packs one: `out.i = dot(v, (cb0[0].i, cb0[1].i, cb0[2].i, cb0[3].i))`. ImGui fills its own
`float[4][4]` row by row - an ortho projection for the 1280x800 client, with the translation in the
fourth row - and hands those sixteen floats over unmodified, so the registers hold the *transpose* of
what the HLSL names.

The first transcription of `im_vs.asm` dotted the vertex against the four registers as rows, the
shape h3's fixture uses. That computes `out.x/y/z` almost correctly and `out.w` as
`vx*tx + vy*ty + 1`: a clip-space w that is not 1, so every vertex divides by a number the layout
never asked for and the geometry lands nowhere. h3 could not have shown it - its cube is drawn with
`mul(v, M)`, one register per row, which is the other, self-consistent shape.

The fix lives in the bake, not the runtime: `im_vs.asm` transposes as it reads, four moves to gather
`(cb0[0].i, cb0[1].i, cb0[2].i, cb0[3].i)` into `r2` then one `dp4` per clip-space component, and its
header now says which product this is - `im_vs.dxbc` grew 712 to 1080 bytes. Nothing in C moves: the
constant buffer is still uploaded as the program wrote it, because that is what D3D gives a program.
Both shapes now exist in the bake, h3's rows and h4's columns, so a third program with either is
answered; a shader that is neither is a new defect, not a new constant.

### The defect h4 found: a scissor rectangle that was left,top,right,bottom

`D3D11_RECT` is `{left, top, right, bottom}`; `VkRect2D` is an offset and an *extent*. ImGui sets a
scissor rect for every draw command - it clips each window to itself - and the runtime read elements
2 and 3 as width and height. A command clipped to (800,120)-(1200,300) became a 1200x300 rect
anchored at 800,120: four times too wide, clamped to the frame, and never the rectangle that was
asked for. Every window's background would then paint across everything to its right - which is
exactly the neighbour the click lane needs to still be there after the demo window is gone.

`draw_body` now clamps the right and bottom edges to the frame, orders each pair, and sets the extent
to `right - left` and `bottom - top`, so an offset and an extent that both survive the clamp are
derived from one rectangle instead of two conventions. The trace names the draw that lands nowhere
too: the first vertex's position, uv and packed colour, as the program wrote them, before the state
that will consume them.

### The eight imports, answered

`tools/gui_run.sh` used to report `123 imports (9 missing)` for the example; the ninth was
`D3DCompile`, and the other eight were what `imgui_impl_win32.cpp` reaches for:

| import | answer |
| --- | --- |
| `USER32!OpenClipboard`, `CloseClipboard` | 1: one client, so the lock is a formality |
| `USER32!EmptyClipboard` | clears the handle table, and empties SDL's clipboard with it |
| `USER32!SetClipboardData` | stores the HGLOBAL and publishes `CF_UNICODETEXT`/`CF_TEXT` through SDL |
| `USER32!GetClipboardData` | answers from the table, else synthesises a handle from `SDL_GetClipboardText` |
| `USER32!IsWindowUnicode` | 1 for a live window, 0 for a handle that is not one |
| `USER32!GetKeyboardLayout` | `0x04090409`, the en-US layout `GetKeyboardLayoutNameW` already spells |
| `SHELL32!ShellExecuteW` | traced, `E_FAIL` sign-extended so `INT_PTR <= 32` reads as the failure it is |

The clipboard is the only one with something to get wrong: Windows moves text as an HGLOBAL and a
format number, SDL as UTF-8 and nothing else, so the join is a table plus a UTF-16/UTF-8 pair in both
directions. `tests/linux/gui/clip_probe.c` calls all eight and says so:

```
w64: clip_probe.exe at 0x140000000, 17 imports (0 missing), DllMain ok
probe IsWindowUnicode 1 (window) 0 (null)
probe GetKeyboardLayout 0000000004090409
probe IsClipboardFormatAvailable 13=1 1=1 8=0
probe GetClipboardData 13 -> the same text 8 code units
probe GetClipboardData 1 -> "daisy " and then the UTF-8 bytes of é and 中
probe GetClipboardData 8 -> 0000000000000000
probe ShellExecuteW -> -2147467259 (a failure code)
probe ok
```

`é` and `中` are the two cases a byte-for-byte copy gets wrong: one code unit that is two bytes in
UTF-8, one code unit that is three, and a program that asked for `CF_TEXT` gets the bytes SDL holds
because this host has no ANSI code page to convert from. A format nothing ever set is 0, not a stub
that a caller would mistake for a handle. And `imgui-dx11.exe` now links `123 imports (0 missing)`.

What the trace still says `not implemented` on the example's run is the state *getters* -
`GetShader`, `GetViewports`, `GetRenderTargets`, `GetBlendState`, one round per frame as the back end
saves and restores what it touched - plus `GSSetShader`, which clears a geometry stage nothing on
this ladder has. None of them is on the path to the frame the gate judges, and each announces itself
by name when a program does reach one.

`tests/linux/d3d11/run.sh h4` re-runs all four lanes; the other three rungs and the d3d9/gui gates
are unchanged.

## PHASE 5c, rung i4: Dear ImGui's DX12 example

i1-i3 are fixtures written here. i4 is the specimen: Dear ImGui v1.93.1's own
`examples/example_win32_directx12`, built straight from the tag by
`tools/imgui_build.sh --dx12` and run headless, with nothing in that tree edited. Its DX12 back end
is a program that assumes a real device: it records a root signature whose parameter 0 is sixteen
32-bit constants (the projection matrix, pushed with `SetGraphicsRoot32BitConstants`), a descriptor
table for the font atlas, and a static sampler; it takes CPU descriptor handles as pointers into a
heap and adds increments to them; it waits on a fence event after the texture upload; and it
releases its vertex, index and upload buffers when it shuts down. The example compiles its two
shaders from HLSL text at run time, and `D3DCompile` is answered from the bake, so nothing is
compiled while the program runs.

The gate is `tests/linux/d3d12/run.sh i4_imgui`. The judged frame is the one the window closes on,
after two seconds of frames:

```
d3d12: D3DCompile hash a87bcf2e70e114d6 from the bake (im_vs.dxil, 2584 bytes)
d3d12: D3DCompile hash b99b32ae77ee2729 from the bake (im_ps.dxil, 2484 bytes)
d3d12: pipeline state: 3 element(s), 1 target(s), topology type 3
d3d12: present 1280x800 buffer 1 frame 2 readback ff738c99
d3d12: draw indexed 177 index(es), 1 instance(s), start 0, base 0
d3d12: draw indexed 102 index(es), 1 instance(s), start 177, base 0
d3d12: draw indexed 1416 index(es), 1 instance(s), start 279, base 0
```

Exit 0 is the message loop ending by itself *and* the shutdown finishing; the PNG must be 1280x800,
more than 100000 pixels must differ from the clear colour `738c99`, the glyphs at 68,64-386,230
must be neutral grey (all three channels of the atlas, not one channel read as red), and the bottom
strip must still be clear. The strongest check is not in the script: the content's bounding box of
the DX12 frame is (60,20)-(1198,698), exactly the DX9 frame's in g1, because it is the same Dear
ImGui version drawing the same two windows - a projection matrix that never reached the vertex
shader could not land there.

### The defect i4 found: a resource freed twice

`obj_destroy` called `res_free()` for a `D12_RES`, and `res_free()` already frees the object (the
swap chain's back buffers call it directly), but the switch then fell through to `free(o)` at the
bottom of `obj_destroy` - the same chunk freed twice. Nothing on i1-i3 released a resource before
`ExitProcess`, so the second free was never reached. Dear ImGui releases its buffers at shutdown,
and glibc said so:

```
d3d12: destroy res 0x172d5f110 ref 0 buf 0x1734de960 bsize 262144 va 100000000 host 0x7fc625bc0000
double free or corruption (!prev)
```

That abort also blocked the `DAISY_SHOT` capture, which is why the frame looked like nothing but
the clear colour for a while: the interesting pixels were being thrown away by the crash on the way
out, not never drawn. The `D12_RES` case now returns after `res_free()`, and the example exits 0
with its frame captured.
