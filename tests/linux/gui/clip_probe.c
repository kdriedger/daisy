/* clip_probe: the eight USER32/SHELL32 imports a Direct3D 11 back end names, called for real.
 *
 * Dear ImGui's Win32 back end reaches four of these on a keystroke (OpenClipboard / GetClipboardData
 * for Ctrl+V, EmptyClipboard / SetClipboardData for Ctrl+C), one at init (GetKeyboardLayout), one per
 * message (IsWindowUnicode) and one when a hyperlink is clicked (ShellExecuteW).  Answering them with
 * a table entry that returns 0 is not answering: the clipboard has to make a round trip through
 * SDL, which is the only clipboard this host has.
 *
 *   tools/gui_build.sh tests/linux/gui/clip_probe.c build/win/clip_probe.exe
 *   env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEODRIVER=offscreen tools/gui_run.sh build/win/clip_probe.exe
 *
 * It is a probe, not a gate: the gated lanes are run.sh's, and this prints the eight answers so the
 * doc can quote them.
 */
#include "win32mini.h"

DECL(user32, BOOL, OpenClipboard, HWND);
DECL(user32, BOOL, EmptyClipboard, void);
DECL(user32, BOOL, CloseClipboard, void);
DECL(user32, void *, GetClipboardData, u32);
DECL(user32, void *, SetClipboardData, u32, void *);
DECL(user32, BOOL, IsClipboardFormatAvailable, u32);
DECL(user32, BOOL, IsWindowUnicode, HWND);
DECL(user32, void *, GetKeyboardLayout, u32);
DECL(shell32, void *, ShellExecuteW, HWND, const wchar16 *, const wchar16 *, const wchar16 *, const wchar16 *, int);
DECL(kernel32, void *, GlobalAlloc, u32, u64);
DECL(kernel32, void *, GlobalLock, void *);
DECL(kernel32, void *, GlobalFree, void *);

#define CF_TEXT 1
#define CF_UNICODETEXT 13

static const wchar16 CLASS[] = {'D','a','i','s','y','P','r','o','b','e',0};
static const wchar16 TITLE[] = {'p','r','o','b','e',0};
static const wchar16 WORD[] = {'d','a','i','s','y', ' ', 0x00e9, 0x4e2d, 0};   /* latin-1, CJK: two byte counts wide */
static const wchar16 OPEN[] = {'o','p','e','n',0};
static const wchar16 URL[] = {'h','t','t','p','s',':','/','/','e','x','a','m','p','l','e','.','i','n','v','a','l','i','d',0};

static i64 __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) { return DefWindowProcW(h, m, wp, lp); }

/* the string a handle holds, compared against WORD by code unit */
static int same(const wchar16 *a, const wchar16 *b) {
    for (int i = 0; ; i++) if (a[i] != b[i]) return 0; else if (!a[i]) return 1;
}

int main(void) {
    int bad = 0;
    WNDCLASSEXW wc;
    for (unsigned i = 0; i < sizeof wc; i++) ((u8 *)&wc)[i] = 0;
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("probe FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, TITLE, WS_OVERLAPPEDWINDOW, 10, 10, 200, 100, 0, 0, 0, 0);
    if (!h) { printf("probe FAIL CreateWindow\n"); return 1; }

    printf("probe IsWindowUnicode %d (window) %d (null)\n", IsWindowUnicode(h), IsWindowUnicode(0));
    if (!IsWindowUnicode(h) || IsWindowUnicode(0)) { printf("probe FAIL IsWindowUnicode\n"); bad = 1; }

    void *hkl = GetKeyboardLayout(0);
    printf("probe GetKeyboardLayout %p\n", hkl);
    if (hkl != (void *)0x04090409) { printf("probe FAIL GetKeyboardLayout\n"); bad = 1; }

    /* set CF_UNICODETEXT the way a program does: own handle, GlobalAlloc + copy, then Set */
    if (!OpenClipboard(h)) { printf("probe FAIL OpenClipboard\n"); return 1; }
    if (!EmptyClipboard()) { printf("probe FAIL EmptyClipboard\n"); bad = 1; }
    int n = 0;
    while (WORD[n]) n++;
    void *g = GlobalAlloc(0x42, 2 * (u64)n + 2);
    wchar16 *dst = GlobalLock(g);
    for (int i = 0; i <= n; i++) dst[i] = WORD[i];
    if (!SetClipboardData(CF_UNICODETEXT, g)) { printf("probe FAIL SetClipboardData\n"); bad = 1; }
    if (!CloseClipboard()) { printf("probe FAIL CloseClipboard\n"); bad = 1; }

    /* and read it back the way a paste does, both formats */
    printf("probe IsClipboardFormatAvailable 13=%d 1=%d 8=%d\n",
           IsClipboardFormatAvailable(CF_UNICODETEXT), IsClipboardFormatAvailable(CF_TEXT),
           IsClipboardFormatAvailable(8));
    OpenClipboard(h);
    const wchar16 *back = GlobalLock(GetClipboardData(CF_UNICODETEXT));
    int okw = back && same(back, WORD);
    printf("probe GetClipboardData 13 -> %s %d code units\n", okw ? "the same text" : "DIFFERENT", back ? n : 0);
    if (!okw) { printf("probe FAIL clipboard round trip\n"); bad = 1; }
    const char *ansi = GlobalLock(GetClipboardData(CF_TEXT));
    printf("probe GetClipboardData 1 -> \"%s\"\n", ansi ? ansi : "(null)");
    if (!ansi || ansi[0] != 'd') { printf("probe FAIL CF_TEXT\n"); bad = 1; }
    /* a format nothing ever set is 0, not a stub that would be mistaken for a handle */
    void *never = GetClipboardData(8);
    printf("probe GetClipboardData 8 -> %p\n", never);
    if (never) { printf("probe FAIL format 8\n"); bad = 1; }
    CloseClipboard();

    /* ShellExecuteW has no shell to reach: a value that compares as a failure, not 0x2 */
    i64 se = (i64)(u64)ShellExecuteW(h, OPEN, URL, 0, 0, 1);
    printf("probe ShellExecuteW -> %lld (%s)\n", (long long)se, se <= 32 ? "a failure code" : "NOT a failure code");
    if (se > 32) { printf("probe FAIL ShellExecuteW reads as success\n"); bad = 1; }

    DestroyWindow(h);
    if (bad) { printf("probe FAIL\n"); return 1; }
    printf("probe ok\n");
    return 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
