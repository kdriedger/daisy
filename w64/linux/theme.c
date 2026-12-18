/* Look-and-feel selector + Omarchy theme -> Win32 GetSysColor table.
 *
 * Users select the look and feel with DAISY_LOOK:
 *   DAISY_LOOK=native   (default) Classic Windows look and feel: Win32 palette, 3D bevels,
 *                       decorated windows, Liberation Sans, classic padding, no overlay scrollbars.
 *   DAISY_LOOK=omarchy  Omarchy (Hyprland) look and feel: colors.toml mapped onto GetSysColor,
 *                       flat 1px borders, borderless windows for Hyprland, fontconfig monospace
 *                       with grayscale AA, 8px overlay scrollbars, 8px UI padding.
 *
 * If DAISY_LOOK is unset and DAISY_THEME is explicitly set, Omarchy mode is enabled automatically.
 *
 * COLORREF is 0x00BBGGRR (the RGB() macro).  Pixels in this layer are 0x00RRGGBB.  lg_syscolor
 * answers the Win32 contract; lg_syscolor_rgb / lg_cref_rgb are the same bits swapped for
 * lg_fill_rect.  tests/linux/gui/omarchy_theme.py keeps the same map so a PNG assertion can name
 * the colour the theme file wrote.
 */
#include "linux/lgui.h"
#include <sys/stat.h>
#include <time.h>
#include <ctype.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

enum {
    C_SCROLLBAR = 0, C_BACKGROUND = 1, C_ACTIVECAPTION = 2, C_INACTIVECAPTION = 3,
    C_MENU = 4, C_WINDOW = 5, C_WINDOWFRAME = 6, C_MENUTEXT = 7, C_WINDOWTEXT = 8,
    C_CAPTIONTEXT = 9, C_ACTIVEBORDER = 10, C_INACTIVEBORDER = 11, C_APPWORKSPACE = 12,
    C_HIGHLIGHT = 13, C_HIGHLIGHTTEXT = 14, C_BTNFACE = 15, C_BTNSHADOW = 16,
    C_GRAYTEXT = 17, C_BTNTEXT = 18, C_INACTIVECAPTIONTEXT = 19, C_BTNHIGHLIGHT = 20,
    C_3DDKSHADOW = 21, C_3DLIGHT = 22, C_INFOTEXT = 23, C_INFOBK = 24, C_HOTLIGHT = 26,
    C_GRADIENTACTIVECAPTION = 27, C_GRADIENTINACTIVECAPTION = 28, C_MENUHILIGHT = 29,
    C_MENUBAR = 30
};

/* Classic Win32 table, COLORREF, what this layer shipped before a theme was found.  Greys are
 * palindromes so a missed swap was invisible; the blue highlight 0xd77800 is BGR of RGB(0,120,215). */
static const uint32_t k_classic[31] = {
    0xc8c8c8, 0, 0xd1b499, 0xdbcdbf, 0xf0f0f0, 0xffffff, 0x646464, 0, 0, 0,
    0xb4b4b4, 0xfcf7f4, 0xababab, 0xd77800, 0xffffff, 0xf0f0f0, 0xa0a0a0, 0x6d6d6d, 0, 0,
    0xffffff, 0x696969, 0xe3e3e3, 0, 0xe1ffff, 0, 0xcc6600, 0xead1b9, 0xf2e4d7, 0xd77800, 0xf0f0f0
};

static int g_look = -1;
static uint32_t g_sysc[31];
static int g_loaded;
static int g_from_file;
static time_t g_mtime;
static char g_path[1024];

static int ascii_ieq(const char *a, const char *b) {
    for (; *a || *b; a++, b++) {
        unsigned ca = (unsigned char)*a, cb = (unsigned char)*b;
        if (ca >= 'A' && ca <= 'Z') ca += 32;
        if (cb >= 'A' && cb <= 'Z') cb += 32;
        if (ca != cb) return 0;
    }
    return 1;
}

int lg_look_omarchy(void) {
    if (g_look >= 0) return g_look;
    const char *env = getenv("DAISY_LOOK");
    if (env && *env) {
        if (ascii_ieq(env, "omarchy") || !strcmp(env, "1")) g_look = 1;
        else if (ascii_ieq(env, "native") || ascii_ieq(env, "windows") ||
                 ascii_ieq(env, "classic") || ascii_ieq(env, "win32") || !strcmp(env, "0")) g_look = 0;
        else g_look = 0;
    } else {
        const char *th = getenv("DAISY_THEME");
        g_look = (th && *th) ? 1 : 0;
    }
    return g_look;
}

int lg_pad_ui(void) {
    return lg_look_omarchy() ? 8 : 4;
}

uint32_t lg_cref_rgb(uint32_t c) {
    return ((c & 0xffu) << 16) | (c & 0xff00u) | ((c >> 16) & 0xffu);
}

static uint32_t hex6(const char *s) {
    uint32_t v = 0;
    for (int i = 0; i < 6; i++) {
        char c = s[i];
        int n = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
              : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (n < 0) return 0;
        v = (v << 4) | (uint32_t)n;
    }
    return v;
}

static int toml_rgb(const char *buf, const char *key, uint32_t *out) {
    /* key = "#rrggbb"  (quotes optional, leading # required) */
    const char *p = buf;
    size_t kn = strlen(key);
    while (p && *p) {
        const char *hit = strstr(p, key);
        if (!hit) return 0;
        if (hit != buf && (isalnum((unsigned char)hit[-1]) || hit[-1] == '_')) { p = hit + kn; continue; }
        const char *q = hit + kn;
        while (*q == ' ' || *q == '\t') q++;
        if (*q != '=') { p = hit + kn; continue; }
        q++;
        while (*q == ' ' || *q == '\t' || *q == '"') q++;
        if (*q == '#') q++;
        if (strlen(q) < 6) return 0;
        *out = hex6(q);
        return 1;
    }
    return 0;
}

static void apply_classic(void) {
    memcpy(g_sysc, k_classic, sizeof g_sysc);
    g_from_file = 0;
}

static void apply_rgb_map(uint32_t bg, uint32_t dark_bg, uint32_t lighter, uint32_t fg,
                          uint32_t dark_fg, uint32_t bright_fg, uint32_t accent, uint32_t muted) {
    /* framebuffer RGB in, COLORREF out */
    uint32_t cbg = lg_cref_rgb(bg), cdark = lg_cref_rgb(dark_bg), clight = lg_cref_rgb(lighter);
    uint32_t cfg = lg_cref_rgb(fg), cdim = lg_cref_rgb(dark_fg), cbr = lg_cref_rgb(bright_fg);
    uint32_t cacc = lg_cref_rgb(accent), cmut = lg_cref_rgb(muted);
    apply_classic();
    g_sysc[C_SCROLLBAR] = cmut;
    g_sysc[C_BACKGROUND] = cbg;
    g_sysc[C_ACTIVECAPTION] = cacc;
    g_sysc[C_INACTIVECAPTION] = cmut;
    g_sysc[C_MENU] = clight;
    g_sysc[C_WINDOW] = cbg;
    g_sysc[C_WINDOWFRAME] = cmut;
    g_sysc[C_MENUTEXT] = cfg;
    g_sysc[C_WINDOWTEXT] = cfg;
    g_sysc[C_CAPTIONTEXT] = cbr;
    g_sysc[C_ACTIVEBORDER] = cacc;
    g_sysc[C_INACTIVEBORDER] = cmut;
    g_sysc[C_APPWORKSPACE] = cdark;
    /* Highlight is the accent, text on it is the window background: the same pairing Omarchy's
     * Qt palette uses (selected text sits on accent).  Terminal `selection` is a low-contrast
     * band and would make a list-view row disappear. */
    g_sysc[C_HIGHLIGHT] = cacc;
    g_sysc[C_HIGHLIGHTTEXT] = cbg;
    g_sysc[C_BTNFACE] = clight;
    g_sysc[C_BTNSHADOW] = cmut;          /* flat: same as the 1px border, not a 3D shade */
    g_sysc[C_GRAYTEXT] = cdim;
    g_sysc[C_BTNTEXT] = cfg;
    g_sysc[C_INACTIVECAPTIONTEXT] = cdim;
    g_sysc[C_BTNHIGHLIGHT] = cmut;       /* flat: no lit bevel */
    g_sysc[C_3DDKSHADOW] = cmut;
    g_sysc[C_3DLIGHT] = cmut;
    g_sysc[C_INFOTEXT] = cfg;
    g_sysc[C_INFOBK] = clight;
    g_sysc[C_HOTLIGHT] = cacc;
    g_sysc[C_GRADIENTACTIVECAPTION] = cacc;
    g_sysc[C_GRADIENTINACTIVECAPTION] = cmut;
    g_sysc[C_MENUHILIGHT] = cacc;
    g_sysc[C_MENUBAR] = clight;
}

static int pick_path(char *o, size_t n) {
    const char *env = getenv("DAISY_THEME");
    if (env && *env) { snprintf(o, n, "%s", env); return 1; }
    const char *home = getenv("HOME");
    if (!home || !*home) return 0;
    static const char *rel[] = {
        "/.local/state/omarchy/current/theme/colors.toml",
        "/.config/omarchy/current/theme/colors.toml",
        "/.config/omarchy/current/colors.toml",
        0
    };
    for (int i = 0; rel[i]; i++) {
        snprintf(o, n, "%s%s", home, rel[i]);
        struct stat st;
        if (stat(o, &st) == 0 && S_ISREG(st.st_mode)) return 1;
    }
    return 0;
}

static int load_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char buf[4096];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    uint32_t bg = 0, dark_bg = 0, lighter = 0, fg = 0, dark_fg = 0, bright_fg = 0, accent = 0, muted = 0;
    if (!toml_rgb(buf, "background", &bg) || !toml_rgb(buf, "foreground", &fg) || !toml_rgb(buf, "accent", &accent))
        return 0;
    if (!toml_rgb(buf, "dark_background", &dark_bg)) dark_bg = bg;
    if (!toml_rgb(buf, "lighter_background", &lighter)) lighter = bg;
    if (!toml_rgb(buf, "dark_foreground", &dark_fg)) dark_fg = fg;
    if (!toml_rgb(buf, "bright_foreground", &bright_fg)) bright_fg = fg;
    if (!toml_rgb(buf, "muted", &muted)) muted = fg;
    apply_rgb_map(bg, dark_bg, lighter, fg, dark_fg, bright_fg, accent, muted);
    g_from_file = 1;
    return 1;
}

static void load_now(void) {
    apply_classic();
    g_path[0] = 0;
    g_mtime = 0;
    if (lg_look_omarchy() && pick_path(g_path, sizeof g_path) && load_file(g_path)) {
        struct stat st;
        if (stat(g_path, &st) == 0) g_mtime = st.st_mtime;
    } else {
        g_path[0] = 0;
        g_from_file = 0;
    }
    g_loaded = 1;
}

static void ensure(void) { if (!g_loaded) load_now(); }

uint32_t lg_syscolor(int i) {
    ensure();
    return i >= 0 && i < 31 ? g_sysc[i] : 0;
}
uint32_t lg_syscolor_rgb(int i) { return lg_cref_rgb(lg_syscolor(i)); }
int lg_theme_loaded(void) { ensure(); return g_from_file; }

static void dirty_all(void) {
    for (lgwin *w = u_all_windows(); w; w = w->allnext) {
        if (w->dead || w->dying) continue;
        lg_invalidate(w, 0, 1);
        w->pxdirty = 1;
    }
}

void lg_theme_poll(void) {
    if (!lg_look_omarchy()) return;
    ensure();
    if (!g_path[0]) return;
    struct stat st;
    if (stat(g_path, &st) != 0 || !S_ISREG(st.st_mode)) return;
    if (st.st_mtime == g_mtime) return;
    load_now();
    dirty_all();
}

static int luma8(uint32_t rgb) {
    int r = (int)((rgb >> 16) & 255), g = (int)((rgb >> 8) & 255), b = (int)(rgb & 255);
    return (r * 77 + g * 150 + b * 29) >> 8;
}

void lg_glyph_contrast(uint32_t *px, int n, int has_alpha) {
    if (!lg_look_omarchy() || !px || n <= 0) return;
    ensure();
    uint32_t face = lg_cref_rgb(g_sysc[C_BTNFACE]);
    uint32_t text = lg_cref_rgb(g_sysc[C_BTNTEXT]);
    int fy = luma8(face), ty = luma8(text);
    for (int i = 0; i < n; i++) {
        uint32_t c = px[i], rgb = c & 0xffffff, a = c >> 24;
        if (has_alpha && !a) continue;
        if (rgb == 0xff00ff || rgb == 0x00ffff) continue;          /* ImageList mask keys */
        int r = (int)((rgb >> 16) & 255), g = (int)((rgb >> 8) & 255), b = (int)(rgb & 255);
        int mx = r > g ? r : g; if (b > mx) mx = b;
        int mn = r < g ? r : g; if (b < mn) mn = b;
        if (mx - mn > 48) continue;                                 /* keep the colourful bits */
        int y = luma8(rgb);
        if (abs(y - fy) >= abs(y - ty) - 8) continue;               /* already closer to text */
        uint32_t inv = (255u - (uint32_t)r) << 16 | (255u - (uint32_t)g) << 8 | (255u - (uint32_t)b);
        px[i] = has_alpha ? (a << 24) | inv : inv;
    }
}
