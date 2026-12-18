/* e19: the DC's default font is the Omarchy UI/monospace font, antialiased.
 * GetTextFaceW on a fresh DC (and on DEFAULT_GUI_FONT) answers the family fontconfig
 * reports for monospace.  CreateFontIndirectW round-trips the face name.  "i" and "M"
 * share a width when that family is monospaced.  WM_PAINT draws "File" in COLOR_MENUTEXT
 * on COLOR_MENUBAR so the PNG's glyph coverage and antialiased edges can be sampled.
 */
#include "win32mini.h"

DECL(user32, u32, GetSysColor, int);
DECL(user32, HBRUSH, GetSysColorBrush, int);
DECL(gdi32, HGDIOBJ, GetStockObject, int);
DECL(gdi32, int, GetTextFaceW, HDC, int, wchar16 *);
DECL(gdi32, HFONT, CreateFontIndirectW, const void *);

#define COLOR_MENUBAR 30
#define COLOR_MENUTEXT 7
#define DEFAULT_GUI_FONT 17
#define SYSTEM_FONT 13

static const wchar16 CLASS[] = {'D','a','i','s','y','E','1','9',0};
static const wchar16 FILE_[] = {'F','i','l','e',0};
static const wchar16 I_[] = {'i',0};
static const wchar16 M_[] = {'M',0};

static void face_ascii(const wchar16 *w, char *o, int n) {
    int i = 0;
    for (; w && w[i] && i < n - 1; i++) o[i] = w[i] < 128 ? (char)w[i] : '?';
    o[i] = 0;
}

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_PAINT: {
        struct { void *hdc, *fErase; RECT rc; u32 rest[10]; } ps;
        HDC dc = BeginPaint(h, &ps);
        RECT a = {0, 0, 200, 40};
        FillRect(dc, &a, GetSysColorBrush(COLOR_MENUBAR));
        SetBkMode(dc, 1);
        SetTextColor(dc, GetSysColor(COLOR_MENUTEXT));
        HGDIOBJ old = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
        TextOutW(dc, 8, 8, FILE_, 4);
        if (old) SelectObject(dc, old);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

int main(void) {
    WNDCLASSEXW wc; MSG msg;
    for (unsigned i = 0; i < sizeof wc; i++) ((u8 *)&wc)[i] = 0;
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = GetSysColorBrush(COLOR_MENUBAR);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("e19 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, CLASS, WS_OVERLAPPEDWINDOW, 40, 40, 200, 80, 0, 0, 0, 0);
    if (!h) { printf("e19 FAIL CreateWindow\n"); return 1; }

    HDC dc = GetDC(h);
    if (!dc) { printf("e19 FAIL GetDC\n"); return 1; }

    wchar16 face[32];
    char name[64];
    for (unsigned i = 0; i < sizeof face; i++) ((u8 *)face)[i] = 0;
    if (GetTextFaceW(dc, 32, face) <= 1 || !face[0]) { printf("e19 FAIL GetTextFaceW empty\n"); return 1; }
    face_ascii(face, name, sizeof name);
    printf("e19 face %s\n", name);

    HGDIOBJ stock = GetStockObject(DEFAULT_GUI_FONT);
    HGDIOBJ prev = SelectObject(dc, stock);
    for (unsigned i = 0; i < sizeof face; i++) ((u8 *)face)[i] = 0;
    GetTextFaceW(dc, 32, face);
    face_ascii(face, name, sizeof name);
    printf("e19 stock %s\n", name);

    i32 sz[2] = {0, 0};
    GetTextExtentPoint32W(dc, FILE_, 4, sz);
    printf("e19 file_w %d\n", sz[0]);
    if (sz[0] < 8 || sz[0] > 80) { printf("e19 FAIL File width %d\n", sz[0]); return 1; }
    i32 si[2] = {0, 0}, sm[2] = {0, 0};
    GetTextExtentPoint32W(dc, I_, 1, si);
    GetTextExtentPoint32W(dc, M_, 1, sm);
    printf("e19 i_w %d m_w %d\n", si[0], sm[0]);

    /* CreateFontIndirectW: lfFaceName at +28 of LOGFONTW, as the x64 layout writes it. */
    u8 lf[92];
    for (unsigned i = 0; i < sizeof lf; i++) lf[i] = 0;
    i32 hgt = -12, wt = 400;
    memcpy(lf, &hgt, 4);
    memcpy(lf + 16, &wt, 4);
    static const wchar16 TEST[] = {'D','a','i','s','y','T','e','s','t','F','a','c','e',0};
    memcpy(lf + 28, TEST, sizeof TEST);
    HFONT hf = CreateFontIndirectW(lf);
    if (!hf) { printf("e19 FAIL CreateFontIndirectW\n"); return 1; }
    SelectObject(dc, hf);
    for (unsigned i = 0; i < sizeof face; i++) ((u8 *)face)[i] = 0;
    GetTextFaceW(dc, 32, face);
    face_ascii(face, name, sizeof name);
    printf("e19 indirect %s\n", name);
    if (name[0] != 'D' || name[5] != 'T') { printf("e19 FAIL face name was not stored\n"); return 1; }
    SelectObject(dc, prev ? prev : GetStockObject(SYSTEM_FONT));
    DeleteObject(hf);
    ReleaseDC(h, dc);

    ShowWindow(h, 5); UpdateWindow(h);
    while (GetMessageW(&msg, 0, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    printf("e19 ok\n");
    return 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
