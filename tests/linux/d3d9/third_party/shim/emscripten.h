/* The rotating-cube demo was written for the browser, and its frame loop is
 * emscripten_set_main_loop. That is not a Direct3D call and this runtime has no browser to host it,
 * so the rung provides the function: the demo's own loop body runs F4_FRAMES times (default 1) and
 * the program then exits normally. That count is what makes a headless run land on a frame the test
 * can name instead of on "whenever the process was stopped". Nothing in here touches Direct3D.
 */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
void emscripten_set_main_loop(void (*fn)(void), int fps, int simulate_infinite_loop);
#ifdef __cplusplus
}
#endif
