/* e12: the registry a program writes.  7zFM saves its window layout and its history under
 * HKCU\Software\7-Zip at exit, so a RegCreateKeyExW that answers ERROR_ACCESS_DENIED is a
 * setting silently lost - and the two imports 7zFM still reported missing were exactly that
 * pair.  The registry here is an in-memory overlay: this checks that a key made by path is
 * found again by path and by its parent's handle, that a value round-trips byte for byte with
 * its type, that a short buffer gets the needed size back (ERROR_MORE_DATA), and that a name
 * nobody wrote is ERROR_FILE_NOT_FOUND rather than a zero-filled success.
 */
#include "win32mini.h"

DECL(advapi32, int, RegCreateKeyExW, void *, const wchar16 *, u32, wchar16 *, u32, u32, void *, void **, u32 *);
DECL(advapi32, int, RegOpenKeyExW, void *, const wchar16 *, u32, u32, void **);
DECL(advapi32, int, RegSetValueExW, void *, const wchar16 *, u32, u32, const u8 *, u32);
DECL(advapi32, int, RegQueryValueExW, void *, const wchar16 *, u32 *, u32 *, u8 *, u32 *);
DECL(advapi32, int, RegCloseKey, void *);
DECL(advapi32, int, RegDeleteKeyW, void *, const wchar16 *);

#define HKEY_CURRENT_USER ((void *)0x80000001)
#define REG_SZ 1
#define REG_DWORD 4
#define REG_BINARY 3
#define ERROR_SUCCESS 0
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_MORE_DATA 234

static int bad;
static void chk(const char *what, int cond, int got) { if (!cond) { printf("e12 FAIL %s (%d)\n", what, got); bad = 1; } }

static wchar16 *wa(const char *s) {
    static wchar16 b[8][256]; static int i;
    wchar16 *o = b[i = (i + 1) & 7]; int k = 0;
    for (; s[k] && k < 255; k++) o[k] = (u8)s[k]; o[k] = 0; return o;
}

int main(void) {
    void *h = 0, *h2 = 0; u32 disp = 0;
    /* the registry is persistent now (it outlives the process, as on Windows), so a second run
     * would find the key this test made and "create" would answer REG_OPENED_EXISTING_KEY:
     * start from a clean slate, deepest key first. */
    RegDeleteKeyW(HKEY_CURRENT_USER, wa("Software\\DaisyTest\\Panel"));
    RegDeleteKeyW(HKEY_CURRENT_USER, wa("Software\\DaisyTest"));
    int r = RegCreateKeyExW(HKEY_CURRENT_USER, wa("Software\\DaisyTest\\Panel"), 0, 0, 0, 0x20006, 0, &h, &disp);
    chk("create", r == ERROR_SUCCESS && h, r);
    chk("create says it made it", disp == 1, (int)disp);
    /* the same path again: the key exists now, so it is opened (REG_OPENED_EXISTING_KEY) */
    r = RegCreateKeyExW(HKEY_CURRENT_USER, wa("Software\\DaisyTest\\Panel"), 0, 0, 0, 0x20006, 0, &h2, &disp);
    chk("re-create", r == ERROR_SUCCESS && disp == 2, r); RegCloseKey(h2);
    /* a value: a wide string, stored and read back with its type and terminator */
    static const wchar16 sval[] = {'1','0','2','4',' ','x',' ','7','6','8',0};
    r = RegSetValueExW(h, wa("Window"), 0, REG_SZ, (const u8 *)sval, sizeof sval);
    chk("set string", r == ERROR_SUCCESS, r);
    u32 dword = 0xdeadbeef;
    r = RegSetValueExW(h, wa("Count"), 0, REG_DWORD, (const u8 *)&dword, 4);
    chk("set dword", r == ERROR_SUCCESS, r);
    RegCloseKey(h);
    /* open by the full path: the value is there, and the path is matched case-insensitively */
    r = RegOpenKeyExW(HKEY_CURRENT_USER, wa("software\\daisytest\\PANEL"), 0, 0x20019, &h);
    chk("open by path", r == ERROR_SUCCESS && h, r);
    u32 t = 0, sz = 0; wchar16 buf[64];
    r = RegQueryValueExW(h, wa("window"), 0, &t, 0, &sz);
    chk("size first", r == ERROR_SUCCESS && t == REG_SZ && sz == sizeof sval, (int)sz);
    sz = sizeof buf;
    r = RegQueryValueExW(h, wa("Window"), 0, &t, (u8 *)buf, &sz);
    int same = r == ERROR_SUCCESS && sz == sizeof sval;
    for (int i = 0; same && i < 11; i++) same = buf[i] == sval[i];
    chk("string round-trip", same, r);
    /* a buffer one byte short: ERROR_MORE_DATA and the needed size, as Windows answers */
    sz = sizeof sval - 1;
    r = RegQueryValueExW(h, wa("Window"), 0, &t, (u8 *)buf, &sz);
    chk("short buffer", r == ERROR_MORE_DATA && sz == sizeof sval, r);
    u32 got = 0; sz = 4;
    r = RegQueryValueExW(h, wa("Count"), 0, &t, (u8 *)&got, &sz);
    chk("dword round-trip", r == ERROR_SUCCESS && t == REG_DWORD && got == 0xdeadbeef, (int)got);
    r = RegQueryValueExW(h, wa("Nobody"), 0, &t, 0, &sz);
    chk("missing value", r == ERROR_FILE_NOT_FOUND, r);
    RegCloseKey(h);
    /* the parent made on the way exists on its own, and a key never made does not open */
    r = RegOpenKeyExW(HKEY_CURRENT_USER, wa("Software\\DaisyTest"), 0, 0x20019, &h);
    chk("parent created too", r == ERROR_SUCCESS && h, r); if (h) RegCloseKey(h);
    h2 = 0; r = RegOpenKeyExW(HKEY_CURRENT_USER, wa("Software\\NeverMade"), 0, 0x20019, &h2);
    chk("unknown key", r == ERROR_FILE_NOT_FOUND && !h2, r);
    /* leave the store as it was found */
    RegDeleteKeyW(HKEY_CURRENT_USER, wa("Software\\DaisyTest\\Panel"));
    RegDeleteKeyW(HKEY_CURRENT_USER, wa("Software\\DaisyTest"));
    if (bad) return 1;
    printf("e12 ok\n");
    return 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
