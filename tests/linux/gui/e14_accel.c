/* e14: accelerator tables and scroll bar state.
 *
 * An RT_ACCELERATOR table is an array of 8-byte entries whose LAST one is marked with FLASTKEY
 * (0x80) - there is no zero sentinel, and reading it as 6-byte entries (the size of an ACCEL as
 * CreateAcceleratorTableW takes it) walks every entry after the first out of alignment.  7zFM's
 * table is exactly two entries - F1 -> 960 and Alt+F12 -> 736 - so with the wrong stride the
 * second one is never found and "Folders History" never opens.
 *
 * The modifiers (FSHIFT 4, FCONTROL 8, FALT 16) decide whether an entry MATCHES, and a matched
 * entry is a WM_COMMAND with 1 in the high word - never a WM_SYSCOMMAND.  The scripted keys press
 * Ctrl and F1 together, which must NOT fire the table's plain-F1 entry.
 *
 * Then the scroll bar numbers: SB_HORZ and SB_VERT are per window, SCROLLINFO's fMask says which
 * fields the caller owns, SetScrollPos returns the previous position, and a position past
 * max - (page - 1) is clamped.  Nothing draws a scroll bar in this layer, but comctl32 reads these
 * back, so the arithmetic is the contract.
 */
#include "win32mini.h"

DECL(user32, void *, CreateAcceleratorTableW, const void *, int);
DECL(user32, int, DestroyAcceleratorTable, void *);
DECL(user32, int, TranslateAcceleratorW, HWND, void *, MSG *);
DECL(user32, int, CopyAcceleratorTableW, void *, void *, int);
DECL(user32, int, SetScrollInfo, HWND, int, const void *, int);
DECL(user32, int, GetScrollInfo, HWND, int, void *);
DECL(user32, int, SetScrollPos, HWND, int, int, int);
DECL(user32, int, GetScrollPos, HWND, int);
DECL(user32, int, SetScrollRange, HWND, int, int, int, int);
DECL(user32, int, GetScrollRange, HWND, int, int *, int *);
DECL(user32, int, ShowScrollBar, HWND, int, int);

#define SB_HORZ 0
#define SB_VERT 1
#define SB_BOTH 3
#define SIF_RANGE 1
#define SIF_PAGE 2
#define SIF_POS 4
#define SIF_TRACKPOS 16
#define SIF_ALL (SIF_RANGE | SIF_PAGE | SIF_POS | SIF_TRACKPOS)

#define FVIRTKEY 0x01
#define FSHIFT 0x04
#define FCONTROL 0x08
#define FALT 0x10
#define FLASTKEY 0x80

#define WM_COMMAND 0x0111
#define WM_SYSCOMMAND 0x0112
#define VK_F1 0x70
#define VK_X 0x58
#define VK_CONTROL 0x11
#define VK_SHIFT 0x10

/* ACCEL as CreateAcceleratorTableW takes it: 6 bytes, {BYTE fVirt; WORD key; WORD cmd;} */
typedef struct { u8 fVirt; u16 key, cmd; } ACCEL;
/* SCROLLINFO: {UINT cbSize, fMask; int nMin, nMax, nPage, nPos, nTrackPos;} */
typedef struct { u32 cbSize, fMask; i32 nMin, nMax, nPage, nPos, nTrackPos; } SCROLLINFO;

static const wchar16 CLASS[] = {'D','a','i','s','y','E','1','4',0};
static int g_cmd, g_cmd_id, g_cmd_notify, g_syscmd, g_bad;
static int g_ids[8], g_nids;

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    if (m == WM_COMMAND) {
        g_cmd++; g_cmd_id = (int)(wp & 0xffff); g_cmd_notify = (int)(wp >> 16);
        if (g_nids < 8) g_ids[g_nids++] = g_cmd_id;
        return 0;
    }
    if (m == WM_SYSCOMMAND) { g_syscmd++; return 0; }
    if (m == 0x000f /* WM_PAINT */) {
        struct { void *hdc, *fErase; RECT rc; u32 rest[10]; } ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r = {0, 0, 120, 60};
        FillRect(dc, &r, (void *)0);
        EndPaint(h, &ps);
        return 0;
    }
    if (m == 0x0010 /* WM_CLOSE */) { DestroyWindow(h); return 0; }
    if (m == 0x0002 /* WM_DESTROY */) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, wp, lp);
}

#define CHECK(cond, what) do { if (!(cond)) { printf("e14 FAIL %s\n", what); g_bad = 1; } } while (0)

int main(void) {
    WNDCLASSEXW wc; MSG msg;
    for (unsigned i = 0; i < sizeof wc; i++) ((u8 *)&wc)[i] = 0;
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0xffffff);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("e14 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, CLASS, 0x00cf0000 /* WS_OVERLAPPEDWINDOW */, 20, 20, 200, 120, 0, 0, 0, 0);
    if (!h) { printf("e14 FAIL CreateWindow\n"); return 1; }
    ShowWindow(h, 5);
    UpdateWindow(h);

    /* --- the accelerator table ---------------------------------------------------------------- */
    /* Two entries, the second one carrying FLASTKEY: exactly 7zFM's shape.  The first entry is
     * Ctrl+X, which a 6-byte-stride reader would make the second entry's fVirt/key/cmd read from
     * the middle of the first. */
    ACCEL acc[2];
    acc[0].fVirt = FVIRTKEY | FCONTROL; acc[0].key = VK_X; acc[0].cmd = 100;
    acc[1].fVirt = FVIRTKEY;            acc[1].key = VK_F1; acc[1].cmd = 101;
    void *hacc = CreateAcceleratorTableW(acc, 2);
    CHECK(hacc != 0, "CreateAcceleratorTableW returns a handle");
    /* CopyAcceleratorTableW is the round trip that proves the internal form: the last entry it
     * hands back must carry FLASTKEY, and the count is the number of entries, not a sentinel scan. */
    ACCEL back[4];
    for (int i = 0; i < 4; i++) { back[i].fVirt = 0xaa; back[i].key = 0xaaaa; back[i].cmd = 0xaaaa; }
    int n = CopyAcceleratorTableW(hacc, back, 4);
    printf("e14 accel copy %d: %d %d %d / %d %d %d\n", n,
           back[0].fVirt, back[0].key, back[0].cmd, back[1].fVirt, back[1].key, back[1].cmd);
    CHECK(n == 2, "CopyAcceleratorTableW reports two entries (FLASTKEY ends the table)");
    CHECK(back[0].fVirt == (FVIRTKEY | FCONTROL) && back[0].key == VK_X && back[0].cmd == 100, "entry 0 round-trips");
    CHECK((back[1].fVirt & FLASTKEY) && back[1].key == VK_F1 && back[1].cmd == 101, "entry 1 round-trips and is last");

    /* --- the scroll bar numbers --------------------------------------------------------------- */
    /* before the message loop below: its scripted close destroys the window, and a destroyed
     * HWND does not own a scroll bar any more */
    SCROLLINFO si;
    for (unsigned i = 0; i < sizeof si; i++) ((u8 *)&si)[i] = 0;
    si.cbSize = sizeof si; si.fMask = SIF_ALL;
    si.nMin = 10; si.nMax = 110; si.nPage = 20; si.nPos = 30;
    int r = SetScrollInfo(h, SB_VERT, &si, 1);
    printf("e14 scroll setinfo %d\n", r);
    CHECK(r == 30, "SetScrollInfo returns the position it stored");
    si.nMin = si.nMax = si.nPage = si.nPos = si.nTrackPos = -1;
    si.cbSize = sizeof si; si.fMask = SIF_ALL;
    CHECK(GetScrollInfo(h, SB_VERT, &si), "GetScrollInfo succeeds");
    printf("e14 scroll info %d %d %d %d %d\n", si.nMin, si.nMax, si.nPage, si.nPos, si.nTrackPos);
    CHECK(si.nMin == 10 && si.nMax == 110 && si.nPage == 20 && si.nPos == 30, "the range, page and position read back");
    /* SB_HORZ is a different bar: untouched, so its range is still the default 0..0 */
    int lo = -1, hi = -1;
    CHECK(GetScrollRange(h, SB_HORZ, &lo, &hi) && lo == 0 && hi == 0, "SB_HORZ is independent of SB_VERT");
    /* SetScrollPos answers with the PREVIOUS position and clamps to max - (page - 1) = 91 */
    CHECK(SetScrollPos(h, SB_VERT, 500, 1) == 30, "SetScrollPos returns the previous position");
    printf("e14 scroll clamped %d\n", GetScrollPos(h, SB_VERT));
    CHECK(GetScrollPos(h, SB_VERT) == 91, "a position past max - (page - 1) is clamped");
    CHECK(SetScrollPos(h, SB_VERT, -5, 1) == 91, "and the previous value is the clamped one");
    CHECK(GetScrollPos(h, SB_VERT) == 10, "a position below min clamps to min");
    CHECK(SetScrollRange(h, SB_HORZ, 0, 50, 1), "SetScrollRange succeeds");
    CHECK(GetScrollRange(h, SB_HORZ, &lo, &hi) && lo == 0 && hi == 50, "the range reads back");
    CHECK(GetScrollPos(h, SB_HORZ) == 0, "a new range leaves the position at min");
    /* fMask is a filter: asking only for the position must not overwrite the caller's range */
    si.cbSize = sizeof si; si.fMask = SIF_POS; si.nMin = 777; si.nMax = 888; si.nPos = -1;
    CHECK(GetScrollInfo(h, SB_HORZ, &si), "GetScrollInfo with SIF_POS only");
    CHECK(si.nMin == 777 && si.nMax == 888 && si.nPos == 0, "SIF_POS sets only nPos");
    /* SB_BOTH is a SetScrollInfo argument (it is not one for the getters): the same numbers land
     * on both bars, and the getters then read them one bar at a time */
    si.cbSize = sizeof si; si.fMask = SIF_RANGE; si.nMin = 5; si.nMax = 25; si.nPage = 1; si.nPos = 7;
    SetScrollInfo(h, SB_BOTH, &si, 1);
    CHECK(GetScrollRange(h, SB_HORZ, &lo, &hi) && lo == 5 && hi == 25, "SB_BOTH reaches SB_HORZ");
    CHECK(GetScrollRange(h, SB_VERT, &lo, &hi) && lo == 5 && hi == 25, "SB_BOTH reaches SB_VERT");
    CHECK(!GetScrollRange(h, SB_BOTH, &lo, &hi), "the getters reject SB_BOTH, as Windows does");
    CHECK(ShowScrollBar(h, SB_BOTH, 0) && ShowScrollBar(h, SB_BOTH, 1), "ShowScrollBar succeeds for a real window");
    CHECK(!ShowScrollBar(0, SB_VERT, 1), "ShowScrollBar on no window fails");

    /* the message loop translates before dispatching; the scripted keys are in run.sh: Ctrl
     * down, F1 down/up (a modifier MISMATCH - entry 1 is plain F1 and must not fire), Ctrl up,
     * F1 down/up (fires entry 1), then Ctrl+X (fires entry 0). */
    while (GetMessageW(&msg, 0, 0, 0)) {
        if (TranslateAcceleratorW(h, hacc, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    printf("e14 commands %d id %d notify %d syscmd %d\n", g_cmd, g_cmd_id, g_cmd_notify, g_syscmd);
    printf("e14 order %d %d\n", g_ids[0], g_ids[1]);
    CHECK(g_syscmd == 0, "a matched accelerator is never a WM_SYSCOMMAND");
    CHECK(g_cmd == 2, "both entries fired exactly once (Ctrl+X and plain F1)");
    /* the order is the proof the second entry was FOUND: Ctrl+F1 must not fire entry 1, so the
     * only way to see 101 at all is the plain F1 that follows, and 100 comes last from Ctrl+X */
    CHECK(g_nids == 2 && g_ids[0] == 101 && g_ids[1] == 100, "plain F1 fired entry 1 and Ctrl+X fired entry 0 - Ctrl+F1 fired neither");
    CHECK(g_cmd_id == 100 || g_cmd_id == 101, "the command id is the table's cmd");
    CHECK(g_cmd_notify == 1, "WM_COMMAND carries the accelerator notification (1) in its high word");
    DestroyAcceleratorTable(hacc);

    if (g_bad) return 1;
    printf("e14 ok\n");
    return 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
