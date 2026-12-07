/* What a C++ runtime normally supplies, for a target this project has none for.
 *
 * Dear ImGui's function-local statics are guarded by __cxa_guard_acquire/release (the Itanium ABI,
 * which mingw's compiler emits here): without them the link fails, and with them the program has the
 * same one-time initialisation any other C++ build has. Nothing else of libstdc++ is used - the
 * example is compiled with -fno-exceptions -fno-rtti and does not include a header that needs the
 * runtime beyond these three.
 *
 * This file is ours; the upstream imgui sources next to it are not modified. */
extern "C" {
int  __cxa_guard_acquire(long long *g) { (void)g; return 1; }
void __cxa_guard_release(long long *g) { (void)g; }
void __cxa_guard_abort(long long *g)   { (void)g; }
}
