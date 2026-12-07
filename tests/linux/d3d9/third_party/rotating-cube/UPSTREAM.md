# Upstream

`main.cpp` is unmodified from **d3d9-webgl**, `examples/01-rotating-cube`, by LostMyCode:

    https://github.com/LostMyCode/d3d9-webgl

MIT licensed; the copyright notice is in `LICENSE` beside this file, as that licence requires.

## Why it is here

Phase 5's fourth rung is a real third-party Direct3D 9 program, end to end. This one is a
fixed-function rotating cube - `SetTransform`, `SetFVF`, a vertex and an index buffer, a texture,
`DrawIndexedPrimitive` - which is the API surface the ladder's rungs f1-f3 taught the runtime, used
by code this repo did not write and did not design for it.

## What the rung adds, and what it does not

The demo was built for Emscripten, so two things about it are the host's, not Direct3D's:

* `emscripten_set_main_loop` - the browser's frame loop. `../shim/f4_shim.cpp` runs the demo's loop
  body a fixed number of times and returns.
* `LoadTextureFromFile` - a helper the demo declares as coming from its WebGL build's loader. The
  shim returns null, which is the demo's own documented fallback: it prints
  `Failed to load test.png. Fallback to procedural texture.` and draws the checker it makes itself.

`main.cpp` itself is untouched, and every Direct3D call in the frame - device creation, matrices,
render states, the texture it creates and locks, the buffers, the draw, the present - is the demo's
own code answering to this runtime's `d3d9.dll`.

The device is created with `hDeviceWindow = nullptr` and no window is ever made, which is legal
Direct3D and the reason `lp_frame_snap` exists: Present still has to hand a windowless device's frame
to whoever is reading it.
