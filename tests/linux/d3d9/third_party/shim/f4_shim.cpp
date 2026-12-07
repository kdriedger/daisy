/* The two things the demo expects from its host that are not Direct3D.
 *
 * emscripten_set_main_loop: the browser's frame loop. Here it runs the demo's loop body F4_FRAMES
 * times (default 1) and returns, so the program exits with a frame this test can name.
 *
 * LoadTextureFromFile: a helper the demo declares as coming from its own d3d9.cpp (the WebGL build's
 * PNG loader). "test.png" does not exist here, and the demo's documented answer to that is its own
 * procedural checker - so this returns null and lets the program draw with the texture it creates
 * itself. That fallback is the demo's code and it prints that it took it.
 */
#include "d3d9.h"
#include <emscripten.h>
#include <cstdio>      /* the frame count the test greps for */
#include <cstdlib>     /* getenv/atoi: the shim's own knobs, not the demo's */

extern "C" void emscripten_set_main_loop(void (*fn)(void), int fps, int simulate_infinite_loop) {
    (void)fps;
    (void)simulate_infinite_loop;
    int n = 1;
    char *e = getenv("F4_FRAMES");
    if (e) {
        int v = atoi(e);
        if (v > 0) n = v;
    }
    for (int i = 0; i < n; i++) fn();
    printf("f4: ran %d frame(s)\n", n);
}

/* Hosting: a Windows program's entry is mainCRTStartup, which the CRT would have supplied. The demo
 * has a plain `int main()` - it was built by a compiler for a platform that called it directly - so
 * the shim is its CRT: call main, exit with what it returned. _fltused is the flag the MSVC runtime
 * uses to know the program touched floating point; the C fixtures define it for the same reason. */
extern "C" int _fltused = 0;
extern "C" int main(void);
extern "C" void __stdcall ExitProcess(unsigned int code);
extern "C" void mainCRTStartup(void) { int r = main(); ExitProcess((unsigned int)r); }

IDirect3DTexture9 *LoadTextureFromFile(IDirect3DDevice9 *device, const char *filename) {
    (void)device;
    (void)filename;
    return 0;
}
