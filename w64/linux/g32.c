/* gdi32 on the Linux platform layer: device contexts that draw straight into a window's RGBA
 * surface (the same trick the Mac runtime uses in draw.h), brushes, pens, bitmaps, blits, and
 * text from FreeType instead of Core Text. 0x00RRGGBB is the colour everywhere: a 32-bit surface
 * is BGRX in memory, and the top byte is padding, not alpha - plat.c uploads it as XRGB8888. Left
 * as alpha it makes every window transparent, which is a real desktop's black window and nothing a
 * DAISY_SHOT PNG can show.
 */
#include "w64.h"
#include "linux/lgui.h"
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_TRUETYPE_TABLES_H
#include <fontconfig/fontconfig.h>
#include <math.h>
#include <pthread.h>

void *w64_native_fn(const char *, const char *);   /* another DLL's export by name, bridged by the loader */

#define GK_BMP 1
#define GK_BRUSH 2
#define GK_PEN 3
#define GK_FONT 4
#define GK_RGN 5
typedef struct gobj { int kind, w, h, bpp, stride; uint32_t *px; uint32_t color; int used; uint32_t pal[256]; int npal; uint16_t face[32]; struct gobj *next; int sel; } gobj;

typedef struct lgd {
    int magic;
    lgwin *w;                 /* drawing on a window */
    gobj *bmp;                /* drawing on a bitmap */
    uint32_t *px; int W, H, stride;
    int ox, oy;               /* window origin of the client area */
    uint32_t text, bk; int bkmode, align;   /* bkmode 2 = opaque, 1 = transparent */
    gobj *font, *br, *pen;
    int dirty, x, y;          /* x,y: the pen position */
    int full;                 /* a DC on the whole window, non-client included */
    struct lgd *next;         /* live DCs, so a window resize can refresh their surface */
} gdc;
#define DCM 0x44433121u

/* ---- handles: brushes and pens are values, fonts are objects ---- */
static gobj **g_objs; static int g_nobj;
static gobj *obj_new(int kind) { gobj *o = calloc(1, sizeof *o); o->kind = kind; g_objs = realloc(g_objs, sizeof(void *) * (g_nobj + 1)); g_objs[g_nobj++] = o; return o; }
static gobj *obj_of(void *h) {
    uintptr_t v = (uintptr_t)h;
    if (!v || (!(v >> 32) && ((v & 0xf0000000u) == 0x10000000u || (v & 0xf0000000u) == 0x20000000u))) return 0;
    for (int i = 0; i < g_nobj; i++) if (g_objs[i] == (gobj *)h) return g_objs[i];
    return 0;
}
static void obj_del(gobj *o) {
    if (o->used == 1) return;   /* a stock object (the default bitmap) is never deleted */
    for (int i = 0; i < g_nobj; i++) if (g_objs[i] == o) { g_objs[i] = g_objs[--g_nobj]; free(o->px); free(o); return; }
}
/* COLORREF is 0x00BBGGRR - the RGB() macro puts red in the low byte - while a client pixel here is
 * 0x00RRGGBB. Every Win32 call that takes a colour takes a COLORREF, so the swap belongs here, once,
 * at the boundary: a program that paints RGB(0xc8,0x1e,0x28) must come out red, not blue. */
static uint32_t ref_rgb(uint32_t cref) { return ((cref & 0xff) << 16) | (cref & 0xff00) | ((cref >> 16) & 0xff); }
/* brush and pen handles are tagged values, not allocations: the top nibble says which, a pen keeps
 * its width in the byte below it, and the colour is in the low 24 bits. The tag has to live in the
 * nibble and not in the byte, or a 3-pixel pen (width in bits 24-27) reads as neither brush nor pen
 * and SelectObject quietly keeps the old one - which is how a thick line came out black. */
void *lg_brush(uint32_t color) { return (void *)(uintptr_t)(0x10000000u | ref_rgb(color & 0xffffff)); }
uint32_t lg_color(void *b) { uintptr_t v = (uintptr_t)b; return !(v >> 32) && (v & 0xf0000000u) == 0x10000000u ? (uint32_t)(v & 0xffffff) : 0xffffffffu; }
void *lg_pen(uint32_t color, int width) { return (void *)(uintptr_t)(0x20000000u | ref_rgb(color & 0xffffff) | ((uint32_t)(width > 0 && width < 16 ? width : 1) << 24)); }
static uint32_t pen_color(void *p) { return (uint32_t)((uintptr_t)p & 0xffffff); }
static int pen_width(void *p) { int w = (int)(((uintptr_t)p >> 24) & 0xf); return w ? w : 1; }

/* ---- pixels ---- */
static int in_box(gdc *d, int x, int y) { return x >= 0 && y >= 0 && x < d->W && y < d->H; }
static void blend(uint32_t *p, uint32_t c, int a) {
    if (a <= 0) return;
    if (a >= 255) { *p = c; return; }
    uint32_t dc = *p;
    uint32_t r = (((c >> 16) & 255) * a + ((dc >> 16) & 255) * (255 - a)) / 255;
    uint32_t g = (((c >> 8) & 255) * a + ((dc >> 8) & 255) * (255 - a)) / 255;
    uint32_t b = ((c & 255) * a + (dc & 255) * (255 - a)) / 255;
    *p = (r << 16) | (g << 8) | b;
}
static void setp(gdc *d, int x, int y, uint32_t c) { if (in_box(d, x, y)) d->px[(size_t)y * d->W + x] = c; }
static void mark_win_dirty(gdc *d);
static void blendp(gdc *d, int x, int y, uint32_t c, int a) { if (in_box(d, x, y)) blend(&d->px[(size_t)y * d->W + x], c, a); }

int lg_fill_rect(void *dc, int x, int y, int w, int h, uint32_t color) {
    gdc *d = dc;
    if (!d || d->magic != DCM || !d->px) return 0;
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > d->W ? d->W : x + w, y1 = y + h > d->H ? d->H : y + h;
    for (int j = y0; j < y1; j++) { uint32_t *p = d->px + (size_t)j * d->W; for (int i = x0; i < x1; i++) p[i] = color; }
    d->dirty = 1; return 1;
}

/* ---- text: FreeType ---- */
static FT_Library g_ft;
static struct { int height, weight, italic; uint16_t face[32]; FT_Face ft; } g_fonts[32]; static int g_nfont;
static const char *font_file(int weight, int italic) {
    static const int bold = 0, ita = 0; (void)bold; (void)ita;
    if (weight >= 600 && italic) return "/usr/share/fonts/liberation/LiberationSans-BoldItalic.ttf";
    if (weight >= 600) return "/usr/share/fonts/liberation/LiberationSans-Bold.ttf";
    if (italic) return "/usr/share/fonts/liberation/LiberationSans-Italic.ttf";
    return "/usr/share/fonts/liberation/LiberationSans-Regular.ttf";
}
static void g32_u16cpy(uint16_t *o, const uint16_t *s) {
    int i = 0;
    if (s) for (; s[i] && i < 31; i++) o[i] = s[i];
    o[i] = 0;
}
static void g32_u8_to_u16(uint16_t *o, const char *s) {
    int i = 0;
    if (s) for (; s[i] && i < 31; i++) o[i] = (uint8_t)s[i];
    o[i] = 0;
}
static void g32_u16_to_u8(char *o, const uint16_t *s, int n) {
    int i = 0, j = 0;
    for (; s && s[i] && j < n - 1; i++) {
        unsigned c = s[i];
        if (c < 0x80) o[j++] = (char)c;
        else if (c < 0x800 && j < n - 2) { o[j++] = (char)(0xc0 | (c >> 6)); o[j++] = (char)(0x80 | (c & 63)); }
        else if (j < n - 3) { o[j++] = (char)(0xe0 | (c >> 12)); o[j++] = (char)(0x80 | ((c >> 6) & 63)); o[j++] = (char)(0x80 | (c & 63)); }
    }
    o[j] = 0;
}
static int g32_u16eq_i(const uint16_t *a, const uint16_t *b) {
    for (int i = 0; i < 32; i++) {
        unsigned ca = a ? a[i] : 0, cb = b ? b[i] : 0;
        if (ca >= 'A' && ca <= 'Z') ca += 32;
        if (cb >= 'A' && cb <= 'Z') cb += 32;
        if (ca != cb) return 0;
        if (!ca) return 1;
    }
    return 1;
}
static int g32_ascii_ieq(const char *a, const char *b) {
    for (; *a || *b; a++, b++) {
        unsigned ca = (unsigned char)*a, cb = (unsigned char)*b;
        if (ca >= 'A' && ca <= 'Z') ca += 32;
        if (cb >= 'A' && cb <= 'Z') cb += 32;
        if (ca != cb) return 0;
    }
    return 1;
}
static int generic_win_face(const char *fam) {
    static const char *n[] = {
        "", "ms shell dlg", "ms shell dlg 2", "ms sans serif", "microsoft sans serif",
        "tahoma", "segoe ui", "segoe ui variable", "system", "default gui font",
        "arial", "helvetica", "sans-serif", "ms gothic", "courier", "courier new",
        "consolas", "lucida console", "fixedsys", "terminal", "oem", "modern",
        "monospace", 0
    };
    for (int i = 0; n[i]; i++) if (g32_ascii_ieq(fam, n[i])) return 1;
    return 0;
}
static int fc_ok(void) { static int once, ok; if (!once) { once = 1; ok = FcInit() ? 1 : 0; } return ok; }
static int fc_get(const char *query, const char *want_family, int weight, int italic, char *fam_out, int fam_n, char *file_out, int file_n) {
    if (!fc_ok() || !query || !*query) return 0;
    FcPattern *pat = FcNameParse((const FcChar8 *)query);
    if (!pat) pat = FcPatternCreate();
    if (!pat) return 0;
    if (want_family && *want_family) FcPatternAddString(pat, FC_FAMILY, (const FcChar8 *)want_family);
    FcPatternAddInteger(pat, FC_SLANT, italic ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
    FcPatternAddInteger(pat, FC_WEIGHT, weight >= 700 ? FC_WEIGHT_BOLD : weight >= 600 ? FC_WEIGHT_DEMIBOLD : FC_WEIGHT_REGULAR);
    FcPatternAddBool(pat, FC_ANTIALIAS, FcTrue);
    FcConfigSubstitute(NULL, pat, FcMatchPattern);
    FcDefaultSubstitute(pat);
    FcResult res;
    FcPattern *m = FcFontMatch(NULL, pat, &res);
    FcPatternDestroy(pat);
    if (!m) return 0;
    FcChar8 *ff = 0, *fn = 0;
    int ok = 0;
    if (FcPatternGetString(m, FC_FILE, 0, &ff) == FcResultMatch && ff) {
        if (file_out && file_n > 0) snprintf(file_out, (size_t)file_n, "%s", (const char *)ff);
        ok = 1;
    }
    if (fam_out && fam_n > 0) {
        if (FcPatternGetString(m, FC_FAMILY, 0, &fn) == FcResultMatch && fn) snprintf(fam_out, (size_t)fam_n, "%s", (const char *)fn);
        else fam_out[0] = 0;
    }
    FcPatternDestroy(m);
    return ok;
}
static int resolve_omarchy_font(const uint16_t *req_face, int weight, int italic, char *file_out, int file_n, char *fam_out, int fam_n) {
    const char *env_file = getenv("DAISY_FONT");
    const char *env_fam = getenv("DAISY_FONT_FAMILY");
    char req[128]; g32_u16_to_u8(req, req_face, sizeof req);
    if (env_file && *env_file) {
        snprintf(file_out, (size_t)file_n, "%s", env_file);
        snprintf(fam_out, (size_t)fam_n, "%s", env_fam && *env_fam ? env_fam : (req[0] ? req : "monospace"));
        return 1;
    }
    if (env_fam && *env_fam && fc_get(env_fam, env_fam, weight, italic, fam_out, fam_n, file_out, file_n))
        return 1;
    if (req[0] && !generic_win_face(req) && fc_get(req, req, weight, italic, fam_out, fam_n, file_out, file_n))
        return 1;
    if (fc_get("monospace", 0, weight, italic, fam_out, fam_n, file_out, file_n))
        return 1;
    return 0;
}
static FT_Face face_for_ex(int height, int weight, int italic, const uint16_t *face_req) {
    if (!g_ft && FT_Init_FreeType(&g_ft)) return 0;
    uint16_t key[32]; g32_u16cpy(key, face_req);
    for (int i = 0; i < g_nfont; i++)
        if (g_fonts[i].height == height && g_fonts[i].weight == weight && g_fonts[i].italic == italic &&
            (!lg_look_omarchy() || g32_u16eq_i(g_fonts[i].face, key)))
            return g_fonts[i].ft;
    if (g_nfont == 32) return g_fonts[0].ft;
    char fbuf[512] = {0}, fambuf[128] = {0};
    const char *path = font_file(weight, italic);
    if (lg_look_omarchy() && resolve_omarchy_font(key, weight, italic, fbuf, sizeof fbuf, fambuf, sizeof fambuf))
        path = fbuf;
    FT_Face f = 0;
    if (FT_New_Face(g_ft, path, 0, &f)) {
        path = "/usr/share/fonts/TTF/OpenSans-Regular.ttf";
        if (FT_New_Face(g_ft, path, 0, &f)) return 0;
    }
    g_fonts[g_nfont].height = height; g_fonts[g_nfont].weight = weight; g_fonts[g_nfont].italic = italic;
    g32_u16cpy(g_fonts[g_nfont].face, key);
    g_fonts[g_nfont].ft = f;
    return g_fonts[g_nfont++].ft;
}
static FT_Face face_for(int height, int weight, int italic) { return face_for_ex(height, weight, italic, 0); }
void *lg_font(int height, int weight, int italic, const uint16_t *face) {
    gobj *o = obj_new(GK_FONT);
    o->h = height; o->color = (uint32_t)weight; o->bpp = italic ? 1 : 0;
    if (lg_look_omarchy()) {
        if (face && face[0]) {
            g32_u16cpy(o->face, face);
        } else {
            char fbuf[512], fambuf[128];
            if (resolve_omarchy_font(0, weight, italic, fbuf, sizeof fbuf, fambuf, sizeof fambuf) && fambuf[0])
                g32_u8_to_u16(o->face, fambuf);
        }
    } else if (face && face[0]) {
        g32_u16cpy(o->face, face);
    }
    o->w = 0;
    return o;
}
static int font_px(gobj *f) {
    int h = f ? f->h : 0;
    h = h < 0 ? -h : h > 0 ? (h * 4) / 5 : 12;      /* Windows: negative height = character height */
    return h < 6 ? 6 : h > 400 ? 400 : h;
}
static const uint16_t *font_face_name(gdc *d) {
    static uint16_t def[32];
    if (d && d->font && d->font->face[0]) return d->font->face;
    if (lg_look_omarchy()) {
        char fbuf[512], fambuf[128] = {0};
        if (resolve_omarchy_font(0, 400, 0, fbuf, sizeof fbuf, fambuf, sizeof fambuf) && fambuf[0]) {
            g32_u8_to_u16(def, fambuf);
            return def;
        }
    }
    g32_u8_to_u16(def, "Liberation Sans");
    return def;
}
static FT_Face font_face(gdc *d) {
    gobj *f = d && d->font ? d->font : 0;
    int h = f ? f->h : -12, w = f ? (int)f->color : 400, it = f ? f->bpp : 0;
    FT_Face ft = face_for_ex(h, w, it, f ? f->face : 0);
    if (ft) FT_Set_Pixel_Sizes(ft, 0, (FT_UInt)font_px(f));
    return ft;
}
static uint16_t g_cp_of(const uint16_t *s, int i, int *len) {
    uint16_t c = s[i];
    if (c >= 0xd800 && c < 0xdc00 && s[i + 1] >= 0xdc00 && s[i + 1] < 0xe000) { *len = 2; return (uint16_t)(0x10000 + ((c - 0xd800) << 10) + (s[i + 1] - 0xdc00)); }
    *len = 1; return c;
}
static long glyph_advance(FT_Face ft, uint32_t cp) { if (!ft) return 0; if (FT_Load_Char(ft, cp, FT_LOAD_BITMAP_METRICS_ONLY)) return 0; return ft->glyph->advance.x >> 6; }
static FT_Face g_fb[32]; static int g_nfb, g_fb_loaded;
static void load_fallbacks(void) {
    if (g_fb_loaded) return;
    g_fb_loaded = 1;
    if (!g_ft && FT_Init_FreeType(&g_ft)) return;
    static const char *const paths[] = {
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansArabic-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansGeorgian-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansGurmukhi-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansHebrew-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansDevanagari-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansBengali-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansGujarati-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansTamil-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansTelugu-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansKannada-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansMalayalam-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansSinhala-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansThai-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansLao-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansKhmer-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansMyanmar-Regular.ttf",
        "/usr/share/fonts/noto/NotoSerifTibetan-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansArmenian-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansEthiopic-Regular.ttf",
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        0
    };
    for (int i = 0; paths[i] && g_nfb < 32; i++) {
        FT_Face f = 0;
        if (FT_New_Face(g_ft, paths[i], 0, &f) == 0 && f) g_fb[g_nfb++] = f;
    }
}
static FT_Face face_for_cp(FT_Face primary, uint32_t cp, int px) {
    if (primary && (cp < 0x80 || FT_Get_Char_Index(primary, cp) != 0)) return primary;
    load_fallbacks();
    for (int i = 0; i < g_nfb; i++) {
        if (FT_Get_Char_Index(g_fb[i], cp) != 0) {
            FT_Set_Pixel_Sizes(g_fb[i], 0, (FT_UInt)px);
            return g_fb[i];
        }
    }
    return primary;
}
static int text_out(gdc *d, int x, int y, const uint16_t *s, int n, const int32_t *clip);
int lg_text(void *dc, int x, int y, const uint16_t *s, int n) { return text_out((gdc *)dc, x, y, s, n, 0); }
int lg_text_clip(void *dc, int x, int y, const uint16_t *s, int n, const int32_t *clip) {
    return text_out((gdc *)dc, x, y, s, n, clip);
}
void lg_text_colors(void *dc, uint32_t fg, uint32_t bk) { gdc *d = dc; if (d) { d->text = fg; d->bk = bk; d->bkmode = 1; } }
void lg_dc_font(void *dc, void *f) { gdc *d = dc; if (d) d->font = f; }
static int text_out(gdc *d, int x, int y, const uint16_t *s, int n, const int32_t *clip) {
    if (!d || d->magic != DCM || !d->px || !s) return 0;
    if (n < 0) for (n = 0; s[n]; n++);        /* -1: null-terminated, as Windows' text calls take it */
    FT_Face primary = font_face(d);
    int px = font_px(d->font);
    int asc = primary && primary->size ? (int)(primary->size->metrics.ascender >> 6) : 10;
    int penx = x, basey = y + asc;
    if (d->align & 2) {                 /* TA_RIGHT */
        int w = 0; for (int i = 0; i < n; ) { int l, cp = g_cp_of(s, i, &l); w += (int)glyph_advance(face_for_cp(primary, cp, px), cp); i += l; }
        penx -= w;
    } else if (d->align & 6) {          /* TA_CENTER */
        int w = 0; for (int i = 0; i < n; ) { int l, cp = g_cp_of(s, i, &l); w += (int)glyph_advance(face_for_cp(primary, cp, px), cp); i += l; }
        penx -= w / 2;
    }
    for (int i = 0; i < n; ) {
        int l = 1; uint32_t cp = g_cp_of(s, i, &l); i += l;
        if (cp == '\r') continue;
        if (cp == '\n') { penx = x; basey += px + 2; continue; }
        FT_Face ft = face_for_cp(primary, cp, px);
        long adv = glyph_advance(ft, cp);
        if (!ft || FT_Load_Char(ft, cp, lg_look_omarchy() ? (FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL) : FT_LOAD_RENDER)) { penx += adv ? (int)adv : 6; continue; }
        FT_GlyphSlot g = ft->glyph;
        int gx = penx + g->bitmap_left, gy = basey - g->bitmap_top;
        if (d->bkmode == 2) {
            int cw = (int)adv, ch = primary && primary->size ? (int)(primary->size->metrics.height >> 6) : px;
            int y0 = y < basey - asc ? y : basey - asc;
            lg_fill_rect(d, penx, y0, cw, ch, d->bk);
        }
        for (unsigned int r = 0; r < g->bitmap.rows; r++)
            for (unsigned int c = 0; c < g->bitmap.width; c++) {
                int px_ = gx + (int)c, py_ = gy + (int)r;
                if (clip && (px_ < clip[0] || py_ < clip[1] || px_ >= clip[2] || py_ >= clip[3])) continue;
                blendp(d, px_, py_, d->text, g->bitmap.buffer[(size_t)r * g->bitmap.pitch + c]);
            }
        penx += (int)adv;
    }
    d->dirty = 1;
    return 1;
}
static int text_size(gdc *d, const uint16_t *s, int n, int32_t *o) {
    FT_Face primary = font_face(d);
    int px = font_px(d->font);
    int w = 0, mx = 0, lines = 0;
    for (int i = 0; i < n; ) {
        int l = 1; uint32_t cp = g_cp_of(s, i, &l); i += l;
        if (cp == '\n') { if (w > mx) mx = w; w = 0; lines++; continue; }
        w += (int)glyph_advance(face_for_cp(primary, cp, px), cp);
    }
    if (w > mx) mx = w;
    if (o) { o[0] = mx; o[1] = px * (lines + 1); }
    return 1;
}

/* the size of a run of text in the DC's selected font, for a caller that has to measure before it
 * draws (the menu bar lays its items out from the same metrics it renders them with) */
int lg_text_size(void *dc, const uint16_t *s, int n, int32_t *o) {
    gdc *d = dc;
    if (!d || d->magic != DCM || !s) return 0;
    if (n < 0) for (n = 0; s[n]; n++);
    return text_size(d, s, n, o);
}

/* ---- DCs ---- */
static gdc *g_dcs;
static pthread_mutex_t g_dcs_mu = PTHREAD_MUTEX_INITIALIZER;
static gdc *dc_new(void) {
    gdc *d = calloc(1, sizeof *d);
    d->magic = DCM; d->text = 0; d->bk = 0xffffff; d->bkmode = 2;
    d->br = lg_brush(0xffffff); d->pen = lg_pen(0, 1); d->align = 0;
    pthread_mutex_lock(&g_dcs_mu);
    d->next = g_dcs; g_dcs = d;
    pthread_mutex_unlock(&g_dcs_mu);
    return d;
}

gdc *lg_dc(lgwin *w, int ox, int oy) {
    gdc *d = dc_new();
    if (w) {
        /* A window's client area begins below its menu bar (w->mh), so a DC on the window is
         * addressed from there: (0,0) in a program's paint is the first client pixel, not the
         * first pixel of the bar. lg_dc's explicit origin (ox,oy) is added on top of it. */
        d->w = w; d->px = w->px + (size_t)w->mh * w->cw; d->W = w->cw; d->H = w->ch;
        d->ox = ox; d->oy = oy + w->mh;
        w->pxdirty = 1;
    }
    return d;
}
/* The whole window surface, non-client included: (0,0) is the window's top-left corner, as
 * GetWindowDC is on Windows. The client DC (lg_dc) starts below the menu bar; the bar itself is
 * painted with this one. */
gdc *lg_dc_window(lgwin *w) {
    gdc *d = dc_new();
    if (w) {
        d->w = w; d->px = w->px; d->W = w->cw; d->H = w->ch + w->mh; d->ox = 0; d->oy = 0;
        d->full = 1;
        w->pxdirty = 1;
    }
    return d;
}

static void dc_release_objs(gdc *d) {
    if (d->bmp && d->bmp->sel) d->bmp->sel--;
    if (d->font && d->font->sel) d->font->sel--;
    d->bmp = d->font = NULL;
}
void lg_dc_free(gdc *d) {
    if (!d || d->magic != DCM) return;
    dc_release_objs(d);
    if (d->w) {
        d->w->pxdirty = 1;
        { lgwin *t = d->w; while (t->parent) t = t->parent; if (t != d->w) t->pxdirty = 1; }
        lp_present(d->w);
    }
    pthread_mutex_lock(&g_dcs_mu);
    for (gdc **q = &g_dcs; *q; q = &(*q)->next)
        if (*q == d) { *q = d->next; break; }
    pthread_mutex_unlock(&g_dcs_mu);
    d->magic = 0; free(d);
}
/* A window DC caches the surface it draws on. lp_resize replaces that surface, so every live DC
 * on the window has to follow it or it keeps writing into the freed buffer. */
void lg_dc_window_resized(lgwin *w) {
    if (!w) return;
    int mh = w->mh > 0 ? w->mh : 0;
    pthread_mutex_lock(&g_dcs_mu);
    for (gdc *d = g_dcs; d; d = d->next) {
        if (d->w != w || d->bmp) continue;
        if (d->full) { d->px = w->px; d->W = w->cw; d->H = w->ch + mh; }
        else { d->px = w->px + (size_t)mh * w->cw; d->W = w->cw; d->H = w->ch; }
    }
    pthread_mutex_unlock(&g_dcs_mu);
}
void lg_flush_dc(gdc *d) { if (d && d->magic == DCM && d->w) { d->w->pxdirty = 1; lp_present(d->w); } }

static void use_bmp(gdc *d) {
    if (!d) return;
    if (d->bmp && d->bmp->kind == GK_BMP) { d->px = d->bmp->px; d->W = d->bmp->w; d->H = d->bmp->h; }
    else if (d->w) { d->px = d->w->px + (size_t)d->w->mh * d->w->cw; d->W = d->w->cw; d->H = d->w->ch; }
}

#define G(nm, ret, ...) W64(gdi32, nm, ret, __VA_ARGS__)

G(CreateSolidBrush, void *, uint32_t c) { return lg_brush(c); }
/* A pattern brush keeps its bitmap: the DIB's pixels become the brush's own tile, so a caller that
 * fills with it gets the pattern rather than a solid colour.  gobj is gdi32's object (this file's
 * own struct), so the tile lives in the brush's px/stride fields and lg_fill_rect paints it. */
G(CreatePatternBrush, void *, void *bmp) {
    gobj *b = obj_of(bmp);
    gobj *o = obj_new(GK_BRUSH);
    o->color = 0;
    if (b && b->px && b->w > 0 && b->h > 0) {
        o->w = b->w; o->h = b->h; o->stride = b->w * 4;
        o->px = malloc((size_t)o->w * o->h * 4);
        memcpy(o->px, b->px, (size_t)o->w * o->h * 4);
    }
    return o;
}
/* RT_BITMAP as an HBITMAP: user32's LoadBitmapW finds the resource and this turns the DIB into an
 * object.  Published under its own name because LoadBitmapW reaches it through w64_native_fn. */
G(CreateDIBitmapFromResource, void *, const uint8_t *bi, uint32_t n, uint32_t u) {
    if (!bi || n < 40) return 0;
    int32_t w = 0, h = 0; uint16_t bpp = 32; uint32_t clrused = 0;
    memcpy(&w, bi + 4, 4); memcpy(&h, bi + 8, 4); memcpy(&bpp, bi + 14, 2); memcpy(&clrused, bi + 32, 4);
    gobj *o = obj_new(GK_BMP); o->w = w < 0 ? -w : w; o->h = h < 0 ? -h : h; o->bpp = bpp;
    o->stride = o->w * 4;
    o->px = calloc((size_t)(o->w ? o->w : 1) * (o->h ? o->h : 1), 4);
    /* A DIB's pixel array starts after the header AND the colour table, and the table's size is
     * biClrUsed entries when the file says so - a resource may carry fewer than 1<<bpp colours.
     * Assuming 1<<bpp put the pixels 768 bytes early on an 8bpp bitmap that declared 16. */
    int npal = bpp <= 8 ? (clrused && clrused <= (1u << bpp) ? (int)clrused : 1 << bpp) : 0;
    o->npal = npal;
    for (int k = 0; k < npal; k++) {
        /* RGBQUAD is {B, G, R, 0} and a client pixel is 0x00RRGGBB, so red is the THIRD byte.
         * Reading it as e[0] << 16 swapped red and blue on every 4bpp/8bpp bitmap. */
        uint8_t e[4] = {0}; memcpy(e, bi + 40 + k * 4, 4);
        o->pal[k] = (uint32_t)e[2] << 16 | (uint32_t)e[1] << 8 | e[0];
    }
    const uint8_t *bits = bi + 40 + 4 * npal;
    /* rows are 4-byte aligned, whatever the bit depth: ((w * bpp + 31) / 32) * 4 */
    size_t rw = (size_t)(((o->w * (int)bpp + 31) / 32) * 4);
    for (int y = 0; y < o->h; y++) for (int x = 0; x < o->w; x++) {
        uint32_t v = 0;
        int row = h < 0 ? y : o->h - 1 - y;            /* a positive height is bottom-up */
        if (bpp == 32) memcpy(&v, bits + (size_t)row * rw + (size_t)x * 4, 4);
        else if (bpp == 24) { const uint8_t *q = bits + (size_t)row * rw + (size_t)x * 3; v = q[0] | q[1] << 8 | q[2] << 16; }
        else if (bpp == 8) v = bits[(size_t)row * rw + x];
        else if (bpp == 4) { uint8_t q = bits[(size_t)row * rw + x / 2]; v = (x & 1) ? q & 15 : q >> 4; }
        else if (bpp == 1) { uint8_t q = bits[(size_t)row * rw + x / 8]; v = (q >> (7 - (x & 7))) & 1; }
        if (bpp <= 8) v = o->pal[v & 0xff];
        o->px[(size_t)y * o->w + x] = v & 0xffffff;
    }
    return o;
}
G(CreateBrushIndirect, void *, const uint8_t *l) { uint32_t c = 0; if (l) memcpy(&c, l + 4, 4); return lg_brush(c); }
G(CreatePen, void *, uint32_t style, int w, uint32_t c) { return lg_pen(c, w); }
G(CreatePenIndirect, void *, const uint8_t *l) { uint32_t c = 0; int w = 1; if (l) { memcpy(&c, l + 16, 4); memcpy(&w, l + 4, 4); } return lg_pen(c, w); }
G(GetStockObject, void *, int i) {
    switch (i) {
    case 0: case 4: return lg_brush(0xffffff);
    case 1: case 3: return lg_brush(0);
    case 2: case 5: return lg_brush(0x808080);
    case 6: return lg_brush(0xffffff);
    case 7: return lg_pen(0, 1);
    case 8: return lg_pen(0xffffff, 1);
    case 9: return lg_brush(0xffffff);
    case 10: case 11: case 12: case 13: case 16: case 17: case 18: case 19: return lg_font(-12, 400, 0, 0);
    default: return lg_brush(0xffffff);
    }
}
G(DeleteObject, int, void *h) { gobj *o = obj_of(h); if (!o) return 1; if (o->sel > 0) return 0; /* still selected into a DC, as Windows refuses */ obj_del(o); return 1; }
G(CreateFontW, void *, int h, int w, int e, int o, int wt, uint32_t it, uint32_t u, uint32_t s, uint32_t cs, uint32_t op, uint32_t cp, uint32_t q, uint32_t pf, const uint16_t *f) { return lg_font(h, wt, it != 0, f); }
G(CreateFontA, void *, int h, int w, int e, int o, int wt, uint32_t it, uint32_t u, uint32_t s, uint32_t cs, uint32_t op, uint32_t cp, uint32_t q, uint32_t pf, const char *f) { return lg_font(h, wt, it != 0, 0); }
G(CreateFontIndirectW, void *, const uint8_t *l) { int32_t h = -12; int32_t wt = 400; if (l) { memcpy(&h, l, 4); memcpy(&wt, l + 16, 4); } return lg_font(h, wt, l ? l[20] : 0, l ? (const uint16_t *)(l + 28) : 0); }
G(CreateFontIndirectA, void *, const uint8_t *l) { int32_t h = -12, wt = 400; if (l) { memcpy(&h, l, 4); memcpy(&wt, l + 16, 4); } return lg_font(h, wt, l ? l[20] : 0, 0); }
G(AddFontMemResourceEx, void *, const void *p, uint32_t n, void *r, uint32_t *count) { if (count) *count = 0; return (void *)0x4600; }
G(RemoveFontMemResourceEx, int, void *h) { return 1; }
G(CreateCompatibleDC, void *, gdc *s) { gdc *d = dc_new(); if (s && s->font) d->font = s->font; return d; }
G(CreateDCW, void *, void *a, void *b, void *c, void *e) { return dc_new(); }
G(CreateDCA, void *, void *a, void *b, void *c, void *e) { return dc_new(); }
G(CreateICW, void *, void *a, void *b, void *c, void *e) { return dc_new(); }
G(DeleteDC, int, gdc *d) {
    if (d && d->magic == DCM) {
        dc_release_objs(d);
        pthread_mutex_lock(&g_dcs_mu);
        for (gdc **q = &g_dcs; *q; q = &(*q)->next)
            if (*q == d) { *q = d->next; break; }
        pthread_mutex_unlock(&g_dcs_mu);
        d->magic = 0;
        free(d);
    }
    return 1;
}
G(SaveDC, int, gdc *d) { return 1; }
G(RestoreDC, int, gdc *d, int n) { return 1; }
G(GetDeviceCaps, int, gdc *d, int i) {
    switch (i) {
    case 88: case 90:                          /* LOGPIXELSX/Y: the ruler the process was measured in */
        return d && d->w ? lp_dpi_of(d->w) : lp_dpi();
    case 12: return 32;                        /* BITSPIXEL */
    case 14: return 1;                         /* PLANES */
    case 8: case 118: return d && d->w ? d->w->cw : 1920;
    case 10: case 117: return d && d->w ? d->w->ch : 1080;
    case 4: return 500; case 6: return 300;
    case 24: return -1; case 38: return 0x7e99;
    default: return 0;
    }
}
G(SelectObject, void *, gdc *d, void *h) {
    if (!d || d->magic != DCM) return 0;
    if (!((uintptr_t)h >> 32) && ((uintptr_t)h & 0xf0000000u)) {
        if (((uintptr_t)h & 0xf0000000u) == 0x10000000u) { void *o = d->br; d->br = h; return o ? o : lg_brush(0xffffff); }
        if (((uintptr_t)h & 0xf0000000u) == 0x20000000u) { void *o = d->pen; d->pen = h; return o ? o : lg_pen(0, 1); }
    }
    gobj *o = obj_of(h); if (!o) return 0;
    switch (o->kind) {
    /* A DC is created holding a 1x1 monochrome bitmap, so selecting one into a fresh memory DC
     * hands back that default - never 0, which a caller reads as SelectObject having failed and
     * 7zFM does.  The default is only the answer, not the DC's surface: the caller's bitmap is
     * what the DC draws into. */
    case GK_BMP: { gobj *p = d->bmp; if (p && p->sel) p->sel--; o->sel++; d->bmp = o; use_bmp(d);
        if (!p) { static gobj *def; if (!def) { def = obj_new(GK_BMP); def->w = def->h = 1; def->bpp = 1; def->stride = 4; def->px = calloc(1, 4); def->used = 1; } return def; }
        return p; }
    case GK_FONT: { gobj *p = d->font; if (p && p->sel) p->sel--; o->sel++; d->font = o; return p; }
    default: return 0;
    }
}
G(SelectClipRgn, int, gdc *d, void *r) { return 1; }
G(IntersectClipRect, int, gdc *d, int a, int b, int c, int e) { return 1; }
G(ExcludeClipRect, int, gdc *d, int a, int b, int c, int e) { return 1; }
G(OffsetViewportOrgEx, int, gdc *d, int x, int y, int32_t *o) { if (d) { if (o) { o[0] = d->ox; o[1] = d->oy; } d->ox += x; d->oy += y; } return 1; }
G(SetViewportOrgEx, int, gdc *d, int x, int y, int32_t *o) { if (d) { if (o) { o[0] = d->ox; o[1] = d->oy; } d->ox = x; d->oy = y; } return 1; }
G(GetViewportOrgEx, int, gdc *d, int32_t *p) { if (d) { p[0] = d->ox; p[1] = d->oy; } return 1; }

G(SetBkMode, int, gdc *d, int m) { if (d) { int o = d->bkmode; d->bkmode = m; return o; } return 0; }
G(GetBkMode, int, gdc *d) { return d ? d->bkmode : 0; }
G(SetTextColor, uint32_t, gdc *d, uint32_t c) { if (!d) return 0; uint32_t o = d->text; d->text = ref_rgb(c & 0xffffff); return ref_rgb(o); }
G(GetTextColor, uint32_t, gdc *d) { return d ? ref_rgb(d->text) : 0; }
G(SetBkColor, uint32_t, gdc *d, uint32_t c) { if (!d) return 0; uint32_t o = d->bk; d->bk = ref_rgb(c & 0xffffff); return ref_rgb(o); }
G(GetBkColor, uint32_t, gdc *d) { return d ? ref_rgb(d->bk) : 0; }
G(SetTextAlign, uint32_t, gdc *d, uint32_t a) { if (!d) return 0; uint32_t o = (uint32_t)d->align; d->align = (int)a; return o; }
G(GetTextAlign, uint32_t, gdc *d) { return d ? (uint32_t)d->align : 0; }

G(TextOutW, int, gdc *d, int x, int y, const uint16_t *s, int n) { return text_out(d, x, y, s, n < 0 ? 0 : n, 0); }
G(TextOutA, int, gdc *d, int x, int y, const char *s, int n) {
    if (!s) return 0; if (n < 0) n = (int)strlen(s);
    uint16_t *w = malloc((size_t)n * 2 + 2); for (int i = 0; i < n; i++) w[i] = (uint8_t)s[i]; w[n] = 0;
    int r = text_out(d, x, y, w, n, 0); free(w); return r;
}
G(ExtTextOutW, int, gdc *d, int x, int y, uint32_t f, const int32_t *r, const uint16_t *s, uint32_t n, const int32_t *dx) {
    if (f & 2 && r) lg_fill_rect(d, r[0], r[1], r[2] - r[0], r[3] - r[1], d->bk);
    return text_out(d, x, y, s, (int)n, (f & 2) ? r : 0);
}
G(ExtTextOutA, int, gdc *d, int x, int y, uint32_t f, const int32_t *r, const char *s, uint32_t n, const int32_t *dx) {
    if (!s) return 0; uint16_t *w = malloc((size_t)n * 2 + 2); for (uint32_t i = 0; i < n; i++) w[i] = (uint8_t)s[i]; w[n] = 0;
    int ok = w_gdi32_ExtTextOutW(d, x, y, f, r, w, n, dx); free(w); return ok;
}
G(GetTextExtentPoint32W, int, gdc *d, const uint16_t *s, int n, int32_t *o) { return text_size(d, s, n, o); }
G(GetTextExtentPoint32A, int, gdc *d, const char *s, int n, int32_t *o) {
    uint16_t *w = malloc((size_t)n * 2 + 2); for (int i = 0; i < n; i++) w[i] = (uint8_t)s[i]; w[n] = 0;
    int r = text_size(d, w, n, o); free(w); return r;
}
G(GetTextExtentPointW, int, gdc *d, const uint16_t *s, int n, int32_t *o) { return text_size(d, s, n, o); }
G(GetTextExtentPointA, int, gdc *d, const char *s, int n, int32_t *o) { return w_gdi32_GetTextExtentPoint32A(d, s, n, o); }
G(GetTextMetricsW, int, gdc *d, uint8_t *tm) {
    if (!tm) return 0; memset(tm, 0, 60);
    FT_Face ft = font_face(d); int h = font_px(d->font);
    int asc = ft && ft->size ? (int)(ft->size->metrics.ascender >> 6) : h;
    int desc = ft && ft->size ? (int)(-(ft->size->metrics.descender >> 6)) : 2;
    int32_t v[10] = {h, asc, desc, 0, h + 2, 0, 0, 0, 0, 0};
    memcpy(tm, v, 40);
    memcpy(tm + 40, &(int32_t){0}, 4);
    return 1;
}
G(GetTextMetricsA, int, gdc *d, uint8_t *tm) { return w_gdi32_GetTextMetricsW(d, tm); }
/* TranslateCharsetInfo: the charset <-> code page table, as GDI publishes it.  The argument is
 * overloaded by flags: with TCI_SRCCODEPAGE (2) the input is a code page id, with TCI_SRCCHARSET
 * (1) a charset value, and with TCI_SRCFONTSIG (3) a FONTSIGNATURE.  What callers (comctl32's font
 * code is one) want back is a CHARSETINFO: ciCharset at 0, then the code page and the two
 * FONTSIGNATURE words.  ANSI_CHARSET (0) is not a real charset - it means "the system default" -
 * so it answers DEFAULT_CHARSET (1) with code page 1252, exactly as Windows does. */
G(TranslateCharsetInfo, int, uint32_t *src, uint8_t *info, uint32_t flags) {
    static const struct { int cs, cp; } map[] = {
        {0, 1252}, {1, 1252}, {2, 1252}, {77, 10000}, {128, 932}, {129, 949}, {130, 1361},
        {134, 936}, {136, 950}, {161, 1253}, {162, 1254}, {163, 1258}, {177, 1255},
        {178, 1256}, {186, 1257}, {204, 1251}, {222, 874}, {238, 1250}, {255, 437},
    };
    int cs = -1, cp = -1;
    if (!src) return 0;
    if (flags == 2) { cp = (int)*src; for (size_t k = 0; k < sizeof map / sizeof map[0]; k++) if (map[k].cp == cp) { cs = map[k].cs; break; } }
    else if (flags == 1) { cs = (int)*src; for (size_t k = 0; k < sizeof map / sizeof map[0]; k++) if (map[k].cs == cs) { cp = map[k].cp; break; } if (cs == 0) { cs = 1; cp = 1252; } if (cs == 2) { cs = 1; cp = 1252; } }
    else return 0;                                  /* TCI_SRCFONTSIG: no font carries a signature here */
    if (cp < 0) return 0;
    if (info) {
        memset(info, 0, 20);                        /* sizeof(CHARSETINFO) */
        int32_t v[3] = {cs, cp, 0};
        memcpy(info, v, 12);
        ((int32_t *)info)[3] = 0x00000001;           /* fsUsb: Unicode + ANSI */
        ((int32_t *)info)[4] = 0;
    }
    return 1;
}
G(DrawTextW, int, gdc *d, const uint16_t *s, int n, int32_t *r, uint32_t f) {
    if (!d || !s) return 0;
    if (n < 0) n = 0; if (n == 0) { int k = 0; while (s[k]) k++; n = k; }   /* -1: NUL terminated */
    int32_t sz[2] = {0, 0}; text_size(d, s, n < 0 ? 0 : n, sz);
    int x = r[0], y = r[1];
    if (f & 1) { int w = r[2] - r[0]; x = r[0] + (w - sz[0]) / 2; }        /* DT_CENTER */
    else if (f & 2) x = r[2] - sz[0];                                       /* DT_RIGHT */
    if (f & 4) y = r[1] + ((r[3] - r[1]) - sz[1]) / 2;                      /* DT_VCENTER */
    if (f & 0x20) y = r[3] - sz[1];                                         /* DT_BOTTOM */
    return text_out(d, x, y, s, n < 0 ? 0 : n, r);
}
G(DrawTextA, int, gdc *d, const char *s, int n, int32_t *r, uint32_t f) {
    if (!s) return 0; if (n < 0) n = (int)strlen(s);
    uint16_t *w = malloc((size_t)n * 2 + 2); for (int i = 0; i < n; i++) w[i] = (uint8_t)s[i]; w[n] = 0;
    int ok = w_gdi32_DrawTextW(d, w, n, r, f); free(w); return ok;
}
G(DrawTextExW, int, gdc *d, const uint16_t *s, int n, int32_t *r, uint32_t f, void *p) { return w_gdi32_DrawTextW(d, s, n, r, f); }
G(DrawTextExA, int, gdc *d, const char *s, int n, int32_t *r, uint32_t f, void *p) { return w_gdi32_DrawTextA(d, s, n, r, f); }
/* DrawText and its Ex form are USER32's exports (gdi32 has never had them), and a program that
 * imports them from there - comctl32's status bar, toolbar and rebar all do - reaches these only
 * if they are published under that name too */
W64ALIAS(gdi32, user32, DrawTextW)
W64ALIAS(gdi32, user32, DrawTextA)
W64ALIAS(gdi32, user32, DrawTextExW)
W64ALIAS(gdi32, user32, DrawTextExA)
G(SetTextCharacterExtra, int, gdc *d, int n) { return 0; }
G(GetTextFaceW, int, gdc *d, int n, uint16_t *o) {
    const uint16_t *f = font_face_name(d);
    int k = 0; while (f[k]) k++;
    if (o && n > 0) { int m = k < n - 1 ? k : n - 1; if (m > 0) memcpy(o, f, (size_t)m * 2); o[m] = 0; }
    return k + 1;
}
G(GetTextFaceA, int, gdc *d, int n, char *o) {
    const uint16_t *f = font_face_name(d);
    int k = 0; while (f[k]) k++;
    if (o && n > 0) { int m = k < n - 1 ? k : n - 1; for (int i = 0; i < m; i++) o[i] = f[i] < 128 ? (char)f[i] : '?'; o[m] = 0; }
    return k + 1;
}


G(FillRect, int, gdc *d, const int32_t *r, void *b) {
    if (!d || !r) return 0;
    int w = r[2] - r[0], h = r[3] - r[1];
    if (w <= 0 || h <= 0) return 1;
    /* a pattern brush is an object with a tile in it; every other brush is a tagged colour */
    gobj *o = obj_of(b);
    if (o && o->kind == GK_BRUSH && o->px && o->w > 0 && o->h > 0 && d->px) {
        for (int y = r[1]; y < r[3]; y++) for (int x = r[0]; x < r[2]; x++) {
            if (!in_box(d, x, y)) continue;
            int tx = ((x - r[0]) % o->w + o->w) % o->w, ty = ((y - r[1]) % o->h + o->h) % o->h;
            d->px[(size_t)y * d->W + x] = o->px[(size_t)ty * o->w + tx] & 0xffffff;
        }
        d->dirty = 1; return 1;
    }
    uint32_t c = lg_color(b); if (c == 0xffffffffu) c = 0;
    return lg_fill_rect(d, r[0], r[1], w, h, c);
}
/* Is any of r visible in d?  In a memory DC everything inside its bitmap is; in a window DC the
 * client area is the limit, and a child's is further cut by its parent's - the part that would
 * fall outside a window is exactly what Windows does not draw. */
G(RectVisible, int, gdc *d, const int32_t *r) {
    if (!d || d->magic != DCM || !r) return 0;
    if (r[2] <= r[0] || r[3] <= r[1]) return 0;
    if (!d->w || d->bmp) return 1;
    int32_t cl[4] = {0, 0, d->W, d->H};
    for (lgwin *p = d->w->parent; p; p = p->parent) {
        cl[0] = cl[0] > -p->x ? cl[0] : -p->x; cl[1] = cl[1] > -p->y ? cl[1] : -p->y;
        cl[2] = cl[2] < p->cw - p->x ? cl[2] : p->cw - p->x; cl[3] = cl[3] < p->ch - p->y ? cl[3] : p->ch - p->y;
    }
    return r[0] < cl[2] && r[2] > cl[0] && r[1] < cl[3] && r[3] > cl[1];
}
/* DrawEdge: the 3D border a button, a field or a panel is drawn with.  `edge` is the *style* - a
 * combination of BDR_RAISEDOUTER 0x1, BDR_SUNKENOUTER 0x2, BDR_RAISEDINNER 0x4, BDR_SUNKENINNER 0x8
 * (and BDR_RAISED/BDR_SUNKEN as their sums) - and `flags` says which *sides* to draw: BF_LEFT 1,
 * BF_TOP 2, BF_RIGHT 4, BF_BOTTOM 8, BF_RECT the four, BF_MIDDLE 0x800 to fill the inside with
 * COLOR_BTNFACE, BF_ADJUST 0x2000 to shrink the rectangle to what is left.  Each drawn side is two
 * one-pixel bevels: the outer line in the darker shade for a raised edge and the lighter one for a
 * sunken edge, the inner line the other way round.  A side too small for two lines gets one, and
 * the return value says whether the style was recognised at all, as on Windows. */
G(DrawEdge, int, gdc *d, int32_t *r, uint32_t edge, uint32_t flags) {
    if (!d || !r) return 0;
    int x0 = r[0], y0 = r[1], x1 = r[2], y1 = r[3];
    if (x1 <= x0 || y1 <= y0) return 0;
    /* the system colours are USER32's, and g32 is linked beside it, so ask for the export by name
     * rather than duplicating its table here.  WINAPI64 is not decoration: the callee is compiled
     * for the Microsoft ABI (argument in rcx), so a plain C pointer would hand it the wrong one */
    if (lg_look_omarchy()) {
        uint32_t border = lg_syscolor_rgb(6);      /* COLOR_WINDOWFRAME */
        uint32_t face = lg_syscolor_rgb(15);       /* COLOR_BTNFACE */
        int ok = edge & 0xf;
        if (flags & 1) lg_fill_rect(d, x0, y0, 1, y1 - y0, border);
        if (flags & 2) lg_fill_rect(d, x0, y0, x1 - x0, 1, border);
        if (flags & 4) lg_fill_rect(d, x1 - 1, y0, 1, y1 - y0, border);
        if (flags & 8) lg_fill_rect(d, x0, y1 - 1, x1 - x0, 1, border);
        if (flags & 0x800) {                       /* BF_MIDDLE */
            int l = (flags & 1) ? 1 : 0, t = (flags & 2) ? 1 : 0;
            int rr = (flags & 4) ? 1 : 0, b = (flags & 8) ? 1 : 0;
            lg_fill_rect(d, x0 + l, y0 + t, (x1 - x0) - l - rr, (y1 - y0) - t - b, face);
        }
        if (flags & 0x2000) {                      /* BF_ADJUST: 1px per side */
            if (flags & 1) r[0]++; if (flags & 4) r[2]--;
            if (flags & 2) r[1]++; if (flags & 8) r[3]--;
        }
        return ok ? 1 : 0;
    }
    uint32_t (WINAPI64 *sysc)(int) = (uint32_t (WINAPI64 *)(int))w64_native_fn("USER32.dll", "GetSysColor");
    uint32_t hi = sysc ? sysc(20) : 0xffffff;      /* COLOR_3DHILIGHT: the lit side of a raise */
    uint32_t lo = sysc ? sysc(16) : 0x808080;      /* COLOR_3DSHADOW: the dark side of a raise */
    uint32_t face = sysc ? sysc(15) : 0xc0c0c0;    /* COLOR_BTNFACE: what BF_MIDDLE fills with */
    int up_out = edge & 1, dn_out = edge & 2, up_in = edge & 4, dn_in = edge & 8;
    int ok = up_out | dn_out | up_in | dn_in;
    int two = (x1 - x0 >= 2 && y1 - y0 >= 2);      /* room for both bevels */
    /* a drawn line: the outer bevel is light on the top-left of a raise and dark on its
     * bottom-right, so the shade depends on the side as well as the style */
    for (int side = 0; side < 4; side++) {
        int f = 1 << side;                          /* BF_LEFT, BF_TOP, BF_RIGHT, BF_BOTTOM */
        if (!(flags & f)) continue;
        int tl = side == 0 || side == 1;            /* left or top: the "outside" of the corner */
        uint32_t oc = dn_out ? (tl ? lo : hi) : up_out ? (tl ? hi : lo) : face;
        uint32_t ic = dn_in ? (tl ? lo : hi) : up_in ? (tl ? hi : lo) : face;
        for (int k = 0; k < (two ? 2 : 1); k++) {
            uint32_t c = k ? ic : oc;
            int o = k;
            switch (side) {
            case 0: lg_fill_rect(d, x0 + o, y0, 1, y1 - y0, c); break;
            case 1: lg_fill_rect(d, x0, y0 + o, x1 - x0, 1, c); break;
            case 2: lg_fill_rect(d, x1 - 1 - o, y0, 1, y1 - y0, c); break;
            default: lg_fill_rect(d, x0, y1 - 1 - o, x1 - x0, 1, c); break;
            }
        }
    }
    int t = two ? 2 : 1;
    if (flags & 0x800)                              /* BF_MIDDLE: the inside, between the lines */
        lg_fill_rect(d, x0 + ((flags & 1) ? t : 0), y0 + ((flags & 2) ? t : 0),
                     (x1 - x0) - ((flags & 1) ? t : 0) - ((flags & 4) ? t : 0),
                     (y1 - y0) - ((flags & 2) ? t : 0) - ((flags & 8) ? t : 0), face);
    if (flags & 0x2000) {                           /* BF_ADJUST: hand back the inside */
        if (flags & 1) { r[0] += t; } if (flags & 4) { r[2] -= t; }
        if (flags & 2) { r[1] += t; } if (flags & 8) { r[3] -= t; }
    }
    return ok ? 1 : 0;
}
W64ALIAS(gdi32, user32, DrawEdge)
/* the same function, under the DLL a Windows program actually imports it from */
W64ALIAS(gdi32, user32, FillRect)
G(FrameRect, int, gdc *d, const int32_t *r, void *b) {
    if (!d || !r) return 0; uint32_t c = lg_color(b);
    int x0 = r[0], y0 = r[1], w = r[2] - r[0], h = r[3] - r[1];
    lg_fill_rect(d, x0, y0, w, 1, c); lg_fill_rect(d, x0, y0 + h - 1, w, 1, c);
    lg_fill_rect(d, x0, y0, 1, h, c); lg_fill_rect(d, x0 + w - 1, y0, 1, h, c);
    return 1;
}
G(InvertRect, int, gdc *d, const int32_t *r) {
    if (!d || !d->px) return 0;
    for (int y = r[1]; y < r[3]; y++) for (int x = r[0]; x < r[2]; x++) if (in_box(d, x, y)) d->px[(size_t)y * d->W + x] ^= 0xffffff;
    d->dirty = 1; return 1;
}
/* both are USER32's exports as well as gdi32's, and a control that inverts a focus rectangle
 * imports them from there */
W64ALIAS(gdi32, user32, FrameRect)
W64ALIAS(gdi32, user32, InvertRect)
static void hline(gdc *d, int x0, int x1, int y, int wid, uint32_t c) { for (int k = 0; k < wid; k++) lg_fill_rect(d, x0, y + k, x1 - x0 + 1, 1, c); }
G(Rectangle, int, gdc *d, int l, int t, int r, int b) {
    if (!d) return 0;
    uint32_t bc = lg_color(d->br), pc = pen_color(d->pen);
    if (bc != 0xffffffffu) lg_fill_rect(d, l + 1, t + 1, r - l - 1, b - t - 1, bc);
    hline(d, l, r - 1, t, pen_width(d->pen), pc); hline(d, l, r - 1, b - 1, pen_width(d->pen), pc);
    lg_fill_rect(d, l, t, 1, b - t, pc); lg_fill_rect(d, r - 1, t, 1, b - t, pc);
    return 1;
}
G(Ellipse, int, gdc *d, int l, int t, int r, int b) {
    if (!d) return 0;
    double cx = (l + r) / 2.0, cy = (t + b) / 2.0, rx = (r - l) / 2.0, ry = (b - t) / 2.0;
    uint32_t bc = lg_color(d->br), pc = pen_color(d->pen);
    for (int y = t; y < b; y++) for (int x = l; x < r; x++) {
        double dx = (x - cx) / (rx ? rx : 1), dy = (y - cy) / (ry ? ry : 1), q = dx * dx + dy * dy;
        if (q <= 1.0) setp(d, x, y, q > 0.82 ? pc : bc);
    }
    d->dirty = 1; return 1;
}
G(Polygon, int, gdc *d, const int32_t *p, int n) { return 1; }
G(MoveToEx, int, gdc *d, int x, int y, int32_t *o) { if (!d) return 0; if (o) { o[0] = d->x; o[1] = d->y; } d->x = x; d->y = y; return 1; }
G(LineTo, int, gdc *d, int x, int y) {
    if (!d) return 0; uint32_t c = pen_color(d->pen); int wd = pen_width(d->pen);
    int x0 = d->x, y0 = d->y, dx = abs(x - x0), dy = abs(y - y0), sx = x0 < x ? 1 : -1, sy = y0 < y ? 1 : -1, e = dx - dy;
    for (;;) { for (int k = 0; k < wd; k++) setp(d, x0 + k, y0 + k, c); if (x0 == x && y0 == y) break; int e2 = 2 * e; if (e2 > -dy) { e -= dy; x0 += sx; } if (e2 < dx) { e += dx; y0 += sy; } }
    d->x = x; d->y = y; d->dirty = 1; return 1;
}
G(Polyline, int, gdc *d, const int32_t *p, int n) { for (int i = 0; i + 1 < n; i++) { w_gdi32_MoveToEx(d, p[2*i], p[2*i+1], 0); w_gdi32_LineTo(d, p[2*i+2], p[2*i+3]); } return 1; }
G(SetPixel, uint32_t, gdc *d, int x, int y, uint32_t c) {
    if (!d || !in_box(d, x, y)) return 0xffffffffu;
    uint32_t i = (uint32_t)y * d->W + x, o = d->px[i];
    d->px[i] = ref_rgb(c & 0xffffff); d->dirty = 1; return ref_rgb(o);
}
G(GetPixel, uint32_t, gdc *d, int x, int y) { return d && in_box(d, x, y) ? ref_rgb(d->px[(size_t)y * d->W + x]) : 0xffffffff; }
G(PatBlt, int, gdc *d, int x, int y, int w, int h, uint32_t rop) {
    if (!d) return 0;
    uint32_t c = rop == 0xaa0029 ? lg_color(d->br) : rop == 0x005a0049 ? 0 : 0xffffff;
    if (rop == 0x00f00021) c = d->bk;                  /* PATCOPY of the brush */
    return lg_fill_rect(d, x, y, w, h, c);
}
/* A ternary raster operation, evaluated bit by bit over the source (S) and the destination (D).
 * A ROP3 code is an 8-bit truth table indexed by (P<<2)|(S<<1)|D, where P is the pattern. BitBlt
 * has no pattern, and GDI reduces the table with P = 1: that turns SRCCOPY (0xcc) into S,
 * SRCAND (0x88) into S&D and SRCPAINT (0xee) into S|D, which is exactly what the icon-mask idiom
 * (blit the mask with SRCAND, then the colour bitmap with SRCPAINT) relies on. The table is the
 * high byte of the 32-bit ROP code (0x00cc0020 carries 0xcc); the low word only describes which
 * operands are used and how the pattern is aligned, which a pixel blit does not need. The four
 * surviving functions are applied as all-ones/all-zero masks, so this is one expression per
 * pixel and correct for every ROP3, not a switch over the handful a program happens to use. */
static uint32_t rop3(uint32_t rop, uint32_t s, uint32_t d) {
    uint32_t r = (rop >> 16) & 0xff;
    uint32_t t00 = (r & 0x10) ? 0xffffffffu : 0u;   /* P=1 S=0 D=0 */
    uint32_t t01 = (r & 0x20) ? 0xffffffffu : 0u;   /* P=1 S=0 D=1 */
    uint32_t t10 = (r & 0x40) ? 0xffffffffu : 0u;   /* P=1 S=1 D=0 */
    uint32_t t11 = (r & 0x80) ? 0xffffffffu : 0u;   /* P=1 S=1 D=1 */
    return (~s & ~d & t00) | (~s & d & t01) | (s & ~d & t10) | (s & d & t11);
}
G(BitBlt, int, gdc *d, int x, int y, int w, int h, gdc *s, int sx, int sy, uint32_t rop) {
    if (!d || !s || !s->px || !d->px) return 0;
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
        int px = sx + i, py = sy + j, dx = x + i, dy = y + j;
        if (px < 0 || py < 0 || px >= s->W || py >= s->H || !in_box(d, dx, dy)) continue;
        uint32_t sv = s->px[(size_t)py * s->W + px];
        uint32_t dv = d->px[(size_t)dy * d->W + dx];
        setp(d, dx, dy, rop3(rop, sv, dv) & 0xffffff);
    }
    mark_win_dirty(d);
    return 1;
}
G(StretchBlt, int, gdc *d, int x, int y, int w, int h, gdc *s, int sx, int sy, int sw, int sh, uint32_t rop) {
    if (!d || !s || !s->px || !d->px || sw <= 0 || sh <= 0) return 0;
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
        int px = sx + (int)((int64_t)i * sw / w), py = sy + (int)((int64_t)j * sh / h);
        if (px < 0 || py < 0 || px >= s->W || py >= s->H) continue;
        setp(d, x + i, y + j, s->px[(size_t)py * s->W + px] & 0xffffff);
    }
    mark_win_dirty(d);
    return 1;
}
G(SetStretchBltMode, int, gdc *d, int m) { return 1; }
G(CreateCompatibleBitmap, void *, gdc *d, int w, int h) {
    gobj *o = obj_new(GK_BMP); o->w = w > 0 ? w : 1; o->h = h > 0 ? h : h < 0 ? -h : 1;
    o->bpp = 32; o->stride = o->w * 4; o->px = calloc((size_t)o->w * o->h, 4);
    return o;
}
G(CreateBitmap, void *, int w, int h, uint32_t planes, uint32_t bpp, const void *bits) {
    gobj *o = obj_new(GK_BMP); o->w = w > 0 ? w : 1; o->h = h < 0 ? -h : h > 0 ? h : 1; o->bpp = (int)bpp;
    o->stride = ((o->w * (int)bpp + 31) / 32) * 4; o->px = calloc((size_t)o->w * o->h, 4);
    /* the bits are the caller's, already in the bitmap's own format: rows are word aligned
     * (((w * bpp + 15) / 16) * 2 bytes) and run top-down - the opposite of a DIB, whose rows are
     * bottom-up and 4-byte aligned.  1bpp is a monochrome bitmap, where bit 0 (the high bit of
     * the first byte) is the first pixel and 1 means white in the default palette, and 8bpp is a
     * palette index this runtime has no palette for, so it is taken as grey. */
    if (bits && bpp) {
        const uint8_t *src = bits; int srcstride = (int)(((o->w * (int)bpp + 15) / 16) * 2);
        for (int y = 0; y < o->h; y++) for (int x = 0; x < o->w; x++) {
            uint32_t c = 0;
            if (bpp == 1) { const uint8_t *q = src + (size_t)y * srcstride + x / 8; c = (*q >> (7 - x % 8)) & 1 ? 0xffffff : 0; }
            else if (bpp == 8) c = (uint32_t)src[(size_t)y * srcstride + x] * 0x010101;
            else if (bpp == 24) { const uint8_t *q = src + (size_t)y * srcstride + x * 3; c = ((uint32_t)q[2] << 16) | ((uint32_t)q[1] << 8) | q[0]; }
            else if (bpp == 32) { const uint8_t *q = src + (size_t)y * srcstride + x * 4; c = ((uint32_t)q[2] << 16) | ((uint32_t)q[1] << 8) | q[0]; }
            o->px[(size_t)y * o->w + x] = c;
        }
    }
    return o;
}
/* CreateBitmapIndirect takes the same thing as a BITMAP struct, whose fields are pointers and
 * LONGs: on x64 that puts bmWidth at +4, bmHeight +8, bmPlanes +16, bmBitsPixel +18 and bmBits +24
 * (two 2-byte fields, then padding to the 8-byte pointer). */
G(CreateBitmapIndirect, void *, const uint8_t *bm) {
    if (!bm) return 0;
    int32_t w, h; uint16_t planes, bpp; const void *bits;
    memcpy(&w, bm + 4, 4); memcpy(&h, bm + 8, 4);
    memcpy(&planes, bm + 16, 2); memcpy(&bpp, bm + 18, 2);
    memcpy(&bits, bm + 24, 8);
    return w_gdi32_CreateBitmap(w, h, planes, bpp, bits);
}
G(CreateDIBSection, void *, gdc *d, const uint8_t *bi, uint32_t u, void **bits, void *s, uint32_t off) {
    if (!bi) return 0;
    int32_t w = 0, h = 0; uint16_t bpp = 32;
    memcpy(&w, bi + 4, 4); memcpy(&h, bi + 8, 4); memcpy(&bpp, bi + 14, 2);
    gobj *o = obj_new(GK_BMP); o->w = w; o->h = h < 0 ? -h : h; o->bpp = bpp; o->stride = o->w * 4;
    o->px = calloc((size_t)o->w * (o->h ? o->h : 1), 4);
    if (bits) *bits = o->px;
    return o;
}
G(GetDIBits, int, gdc *d, void *bmp, uint32_t start, uint32_t lines, void *bits, uint8_t *bi, uint32_t usage) {
    gobj *o = obj_of(bmp); if (!o || !o->px || !bits) return 0;
    for (uint32_t y = 0; y < lines && (int)(start + y) < o->h; y++) memcpy((uint8_t *)bits + (size_t)y * o->w * 4, o->px + (size_t)(o->h - 1 - start - y) * o->w, (size_t)o->w * 4);
    return (int)lines;
}
G(GetDIBColorTable, uint32_t, gdc *d, uint32_t start, uint32_t n, void *rgb) {
    /* A bitmap this layer loaded from a resource keeps the DIB's colour table (o->pal), so the
     * entries can be handed back - as RGBQUADs, {B, G, R, 0}, which is the reverse of the swap
     * done on the way in. A bitmap that carries no table (a 24/32bpp DIB section) has 0 entries,
     * which is what Windows answers for it too. */
    gobj *o = d && d->bmp ? d->bmp : 0;
    if (!o || !o->npal || !rgb) return 0;
    if (start >= (uint32_t)o->npal) return 0;
    if (start + n > (uint32_t)o->npal) n = (uint32_t)o->npal - start;
    uint8_t *p = rgb;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t c = o->pal[start + k];
        p[k * 4 + 0] = (uint8_t)(c & 0xff); p[k * 4 + 1] = (uint8_t)((c >> 8) & 0xff);
        p[k * 4 + 2] = (uint8_t)((c >> 16) & 0xff); p[k * 4 + 3] = 0;
    }
    return (int)n;
}
G(SetDIBColorTable, uint32_t, gdc *d, uint32_t start, uint32_t n, const void *rgb) {
    gobj *o = d && d->bmp ? d->bmp : 0;
    if (!o || !o->npal || !rgb) return 0;
    if (start >= (uint32_t)o->npal) return 0;
    if (start + n > (uint32_t)o->npal) n = (uint32_t)o->npal - start;
    const uint8_t *p = rgb;
    for (uint32_t k = 0; k < n; k++)
        o->pal[start + k] = (uint32_t)p[k * 4 + 2] << 16 | (uint32_t)p[k * 4 + 1] << 8 | p[k * 4 + 0];
    return (int)n;
}
static void mark_win_dirty(gdc *d) {
    d->dirty = 1;
    if (d->w && !d->bmp) {
        d->w->pxdirty = 1;
        lgwin *t = d->w;
        while (t->parent) t = t->parent;
        t->pxdirty = 1;
    }
}
G(SetDIBitsToDevice, int, gdc *d, int x, int y, uint32_t w, uint32_t h, int sx, int sy, uint32_t start, uint32_t lines, const void *bits, const uint8_t *bi, uint32_t usage) {
    if (!d || !bits) return 0;
    const uint32_t *s = bits;
    for (uint32_t j = 0; j < h; j++) for (uint32_t i = 0; i < w; i++) setp(d, x + (int)i, y + (int)j, s[(size_t)j * w + i] & 0xffffff);
    mark_win_dirty(d); return (int)h;
}
G(StretchDIBits, int, gdc *d, int x, int y, int w, int h, int sx, int sy, int sw, int sh, const void *bits, const uint8_t *bi, uint32_t usage, uint32_t rop) {
    if (!d || !bits || sw <= 0 || sh <= 0) return 0;
    const uint32_t *s = bits;
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) setp(d, x + i, y + j, s[(size_t)(sy + j * sh / h) * sw + sx + i * sw / w] & 0xffffff);
    mark_win_dirty(d); return h;
}
/* GetObject fills the caller's structure for the object it was handed: a bitmap answers a BITMAP
 * (x64: type,width,height,stride, then the two WORDs in one slot, then the bits pointer at +24), and
 * a program reads it back to learn a bitmap's size before blitting it.  Fewer bytes than the
 * structure are written when the caller's buffer is smaller - never past its end - and the return
 * is the FULL size, as Windows reports it, so a caller can size its buffer from a zero-length ask. */
G(GetObjectW, int, void *h, int n, void *o) {
    gobj *b = obj_of(h);
    if (!b) return 0;
    if (o && n > 0) memset(o, 0, (size_t)n);
    /* A font answers a LOGFONTW, which is what a program that saves and restores the DC's font
     * reads back: lfHeight at 0, lfWeight at 16, lfItalic at 20, the face name at 28. */
    if (b->kind == GK_FONT) {
        uint8_t *p = o;
        if (p && n >= 4) { int32_t hh = b->h; memcpy(p + 0, &hh, 4); }
        if (p && n >= 20) { int32_t wt = (int32_t)b->color; memcpy(p + 16, &wt, 4); }
        if (p && n >= 24) p[20] = (uint8_t)(b->bpp ? 1 : 0);
        if (p && n > 28) {
            int nb = n - 28; if (nb > 64) nb = 64;
            memcpy(p + 28, b->face, (size_t)nb);
        }
        return 92;
    }
    if (b->kind != GK_BMP) return 0;
    uint8_t *p = o;
    if (p && n >= 16) { int32_t t = 0, w = b->w, hh = b->h, st = b->stride; uint16_t pl = 1, bp = (uint16_t)b->bpp;
        memcpy(p + 0, &t, 4); memcpy(p + 4, &w, 4); memcpy(p + 8, &hh, 4); memcpy(p + 12, &st, 4);
        memcpy(p + 16, &pl, 2); memcpy(p + 18, &bp, 2); }
    if (p && n >= 32) { void *bits = b->px; memcpy(p + 24, &bits, 8); }
    return 32;
}
G(GetObjectA, int, void *h, int n, void *o) { return w_gdi32_GetObjectW(h, n, o); }
/* A region is a gobj of its own kind carrying one rectangle: w/h are its top-left and
 * stride/color its bottom-right. That is enough for skins2, whose regions are window shapes. */
static gobj *rgn_of(void *h) { gobj *o = obj_of(h); return o && o->kind == GK_RGN ? o : 0; }
G(CreateRectRgn, void *, int a, int b, int c, int e) { gobj *o = obj_new(GK_RGN); o->w = a; o->h = b; o->stride = c; o->color = (uint32_t)e; return o; }
G(CreateRectRgnIndirect, void *, const int32_t *r) { return r ? w_gdi32_CreateRectRgn(r[0], r[1], r[2], r[3]) : 0; }
G(OffsetRgn, int, void *h, int x, int y) { gobj *o = rgn_of(h); if (!o) return 0; o->w += x; o->stride += x; o->h += y; o->color = (uint32_t)((int)o->color + y); return 2; }
G(PtInRegion, int, void *h, int x, int y) { gobj *o = rgn_of(h); return o && x >= o->w && x < o->stride && y >= o->h && y < (int)o->color; }
G(CombineRgn, int, void *dh, void *ah, void *bh, int m) {
    gobj *d = rgn_of(dh), *a = rgn_of(ah), *b = rgn_of(bh);
    if (!d || !a) return 0;
    int l = a->w, t = a->h, r = a->stride, bt = (int)a->color;
    if (m != 5) {
        if (!b) return 0;
        if (m == 1) { if (b->w > l) l = b->w; if (b->h > t) t = b->h; if (b->stride < r) r = b->stride; if ((int)b->color < bt) bt = (int)b->color; }
        else if (m == 2 || m == 3) { if (b->w < l) l = b->w; if (b->h < t) t = b->h; if (b->stride > r) r = b->stride; if ((int)b->color > bt) bt = (int)b->color; }
        else if (m != 4) return 0;
    }
    d->w = l; d->h = t; d->stride = r; d->color = (uint32_t)bt; return 2;
}
G(DeleteRgn, int, void *r) { gobj *o = rgn_of(r); if (o) obj_del(o); return 1; }
G(SetWindowOrgEx, int, gdc *d, int x, int y, int32_t *o) { if (d) { if (o) { o[0] = d->ox; o[1] = d->oy; } d->ox = x; d->oy = y; } return 1; }
G(OffsetWindowOrgEx, int, gdc *d, int x, int y, int32_t *o) { if (d) { if (o) { o[0] = d->ox; o[1] = d->oy; } d->ox += x; d->oy += y; } return 1; }
G(GetNearestColor, uint32_t, gdc *d, uint32_t c) { return c & 0xffffff; }
G(RealizePalette, uint32_t, gdc *d) { return 0; }
G(SelectPalette, void *, gdc *d, void *p, int b) { return 0; }
G(CreatePalette, void *, const void *l) { return 0; }
G(GdiFlush, void, void) {}
G(GdiSetBatchLimit, uint32_t, uint32_t n) { return 0; }
G(GetStockObject_, void *, int i) { return w_gdi32_GetStockObject(i); }
G(GetCurrentObject, void *, gdc *d, uint32_t type) {
    if (!d) return 0;
    switch (type) {
    case 0x7: return d->pen;                  /* OBJ_PEN */
    case 0x8: return d->br;                   /* OBJ_BRUSH */
    case 0xa: return d->font;                 /* OBJ_FONT */
    case 0x9: return d->bmp;                  /* OBJ_BITMAP */
    default: return 0;
    }
}
/* GetClipBox: the DC's clip is the window's client rect (IntersectClipRect narrows it, but no
 * caller here has asked for that yet), so the answer is the surface the DC draws into.  The
 * return value is the region complexity: SIMPLEREGION (2) for a plain rectangle. */
G(GetClipBox, int, gdc *d, int32_t *r) {
    if (!d || !r) return 0;
    r[0] = 0; r[1] = 0; r[2] = d->W; r[3] = d->H;
    return 2;
}
G(SetPixelV, int, gdc *d, int x, int y, uint32_t c) { if (!d || !in_box(d, x, y)) return 0; setp(d, x, y, ref_rgb(c)); d->dirty = 1; return 1; }
/* GetBitmapBits / SetDIBits work on a bitmap object, not a DC, and the bits they move are the
 * DIB's: bottom-up rows of the bitmap's own pixel size, packed to 4-byte rows.  This runtime
 * keeps every bitmap as 32bpp 0x00RRGGBB pixels, so a 32bpp request is a row-reversed copy and
 * anything else is converted through that. */
G(GetBitmapBits, int32_t, void *bmp, int32_t n, void *out) {
    gobj *o = obj_of(bmp);
    if (!o || o->kind != GK_BMP || !out || n < 0) return 0;
    size_t rw = (size_t)(((o->w * (o->bpp ? o->bpp : 32) + 31) / 32) * 4);
    int rows = (int)((size_t)n / (rw ? rw : 1));
    if (rows > o->h) rows = o->h;
    uint8_t *p = out;
    memset(p, 0, (size_t)n);
    for (int y = 0; y < rows; y++) for (int x = 0; x < o->w; x++) {
        uint32_t c = o->px[(size_t)(o->h - 1 - y) * o->w + x];
        if (o->bpp == 32) memcpy(p + (size_t)y * rw + (size_t)x * 4, &c, 4);
        else if (o->bpp == 24) { p[(size_t)y * rw + x * 3] = (uint8_t)(c & 0xff); p[(size_t)y * rw + x * 3 + 1] = (uint8_t)((c >> 8) & 0xff); p[(size_t)y * rw + x * 3 + 2] = (uint8_t)((c >> 16) & 0xff); }
        else if (o->bpp == 8) p[(size_t)y * rw + x] = (uint8_t)((c & 0xff) * 77 + ((c >> 8) & 0xff) * 150 + ((c >> 16) & 0xff) * 29 >> 8);
        else if (o->bpp == 1) { uint32_t q = (c & 0xff) * 77 + ((c >> 8) & 0xff) * 150 + ((c >> 16) & 0xff) * 29; if (q >> 8 >= 128) p[(size_t)y * rw + x / 8] |= (uint8_t)(0x80 >> (x & 7)); }
    }
    return (int32_t)((size_t)rows * rw);
}
/* SetDIBits: a DIB's bits into a bitmap.  BITMAPINFOHEADER + optional colour table + rows, and the
 * rows may come from a bottom-up (positive height) or top-down DIB.  The count of lines set is
 * the answer, and the bitmap keeps the DIB's pixel format only as far as o->bpp records it. */
G(SetDIBits, int, gdc *d, void *bmp, uint32_t start, uint32_t lines, const void *bits, const uint8_t *bi, uint32_t usage) {
    gobj *o = obj_of(bmp);
    if (!o || o->kind != GK_BMP || !bits || !bi || !lines) return 0;
    int32_t w = 0, h = 0; uint16_t bpp = 32; uint32_t clrused = 0;
    memcpy(&w, bi + 4, 4); memcpy(&h, bi + 8, 4); memcpy(&bpp, bi + 14, 2); memcpy(&clrused, bi + 32, 4);
    int npal = bpp <= 8 ? (clrused && clrused <= (1u << bpp) ? (int)clrused : 1 << bpp) : 0;
    const uint8_t *pix = (const uint8_t *)bits;
    size_t rw = (size_t)(((w * (int)bpp + 31) / 32) * 4);
    uint32_t pal[256] = {0};
    for (int k = 0; k < npal; k++) { uint8_t e[4] = {0}; memcpy(e, bi + 40 + k * 4, 4); pal[k] = (uint32_t)e[2] << 16 | (uint32_t)e[1] << 8 | e[0]; }
    uint32_t done = 0;
    for (uint32_t j = 0; j < lines; j++) {
        int y = (int)start + (int)j;
        if (y >= o->h || y < 0) break;
        int row = h < 0 ? (int)j : (int)(lines - 1 - j);       /* a positive height is bottom-up */
        for (int x = 0; x < o->w && x < w; x++) {
            uint32_t v = 0;
            if (bpp == 32) memcpy(&v, pix + (size_t)row * rw + (size_t)x * 4, 4);
            else if (bpp == 24) { const uint8_t *q = pix + (size_t)row * rw + (size_t)x * 3; v = q[0] | q[1] << 8 | q[2] << 16; }
            else if (bpp == 8) v = pal[pix[(size_t)row * rw + x]];
            else if (bpp == 4) { uint8_t q = pix[(size_t)row * rw + x / 2]; v = pal[(x & 1) ? q & 15 : q >> 4]; }
            else if (bpp == 1) { uint8_t q = pix[(size_t)row * rw + x / 8]; v = pal[(q >> (7 - (x & 7))) & 1]; }
            o->px[(size_t)y * o->w + x] = v & 0xffffff;
        }
        done++;
    }
    return (int)done;
}
G(AlphaBlend, int, gdc *d, int x, int y, int w, int h, gdc *s, int sx, int sy, int sw, int sh, uint8_t *f) { return w_gdi32_StretchBlt(d, x, y, w, h, s, sx, sy, sw, sh, 0xcc0020); }
W64ALIAS(gdi32, msimg32, AlphaBlend)

/* --- Minimal GDI32 font/region surface for statically linked Qt5 (VLC) --- */
G(AddFontResourceExW, int, const uint16_t *name, uint32_t fl, void *res) {
    (void)name; (void)fl; (void)res; return 0;
}
G(EnumFontFamiliesExW, int, gdc *d, void *lf,
  int (*__attribute__((ms_abi)) proc)(const void *, const void *, uint32_t, intptr_t),
  intptr_t lParam, uint32_t flags) {
    (void)d; (void)lf; (void)flags;
    if (!proc) return 1;
    /* Report a basic fallback sans-serif font so Qt always finds at least one family. */
    uint8_t elf[512]; memset(elf, 0, sizeof elf);
    uint8_t ntm[512]; memset(ntm, 0, sizeof ntm);
    int32_t h = -13, wt = 400; uint8_t ch = 1, pf = 34; /* DEFAULT_CHARSET, FF_SWISS|VARIABLE_PITCH */
    memcpy(elf + 0, &h, 4); memcpy(elf + 16, &wt, 4); elf[23] = ch; elf[27] = pf;
    const char *nm = "Segoe UI";
    for (int i = 0; nm[i]; i++) { uint16_t c = (uint16_t)nm[i]; memcpy(elf + 28 + i * 2, &c, 2); }
    /* NEWTEXTMETRICW offsets: +28 tmWeight, +44 tmFirstChar, +46 tmLastChar,
     * +48 tmDefaultChar, +50 tmBreakChar, +55 tmPitchAndFamily, +56 tmCharSet. */
    int32_t tmh = 16, tma = 12, tmd = 4, tmaw = 7, tmmw = 14, tmwt = 400;
    uint16_t fc = 0x20, lc = 0xffff, dc = '?', bc = ' ';
    uint8_t ntm_pf = 0x20 | 0x04 | 0x02 | 0x01; /* FF_SWISS | TMPF_TRUETYPE | TMPF_VECTOR | TMPF_FIXED_PITCH? no, variable */
    ntm_pf = 0x20 | 0x04 | 0x02; /* FF_SWISS | TMPF_TRUETYPE | TMPF_VECTOR */
    memcpy(ntm + 0, &tmh, 4); memcpy(ntm + 4, &tma, 4); memcpy(ntm + 8, &tmd, 4);
    memcpy(ntm + 20, &tmaw, 4); memcpy(ntm + 24, &tmmw, 4); memcpy(ntm + 28, &tmwt, 4);
    memcpy(ntm + 44, &fc, 2); memcpy(ntm + 46, &lc, 2);
    memcpy(ntm + 48, &dc, 2); memcpy(ntm + 50, &bc, 2);
    ntm[55] = ntm_pf; ntm[56] = 0 /* ANSI_CHARSET */;
    return proc(elf, ntm, 4 /* TRUETYPE_FONTTYPE */, lParam);
}
G(GetCharABCWidthsW, int, gdc *d, uint32_t first, uint32_t last, int32_t *abc) {
    (void)d;
    if (!abc || last < first) return 0;
    for (uint32_t c = first; c <= last; c++) {
        uint32_t i = c - first;
        abc[i * 3 + 0] = 0;
        abc[i * 3 + 1] = 7;
        abc[i * 3 + 2] = 0;
    }
    return 1;
}
G(GetCharABCWidthsFloatW, int, gdc *d, uint32_t first, uint32_t last, float *abc) {
    (void)d;
    if (!abc || last < first) return 0;
    for (uint32_t c = first; c <= last; c++) {
        uint32_t i = c - first;
        abc[i * 3 + 0] = 0.0f;
        abc[i * 3 + 1] = 7.0f;
        abc[i * 3 + 2] = 0.0f;
    }
    return 1;
}
G(GetFontData, uint32_t, gdc *d, uint32_t table, uint32_t offset, void *buf, uint32_t len) {
    FT_Face ft = font_face(d);
    if (!ft) return 0xffffffffu;
    /* Win32 dwTable is little-endian (e.g. 'cmap' = 0x70616d63); FreeType tag is big-endian. */
    FT_ULong tag = table ? (((table & 0xffu) << 24) | ((table & 0xff00u) << 8) |
                            ((table >> 8) & 0xff00u) | ((table >> 24) & 0xffu)) : 0;
    FT_ULong sz = 0;
    if (FT_Load_Sfnt_Table(ft, tag, offset, 0, &sz)) return 0xffffffffu;
    if (!buf || !len) return (uint32_t)sz;
    FT_ULong want = len < sz ? len : sz;
    if (FT_Load_Sfnt_Table(ft, tag, offset, (FT_Byte *)buf, &want)) return 0xffffffffu;
    return (uint32_t)want;
}
G(GetGlyphOutlineW, uint32_t, gdc *d, uint32_t uChar, uint32_t format,
  uint8_t *lpgm, uint32_t cjBuffer, void *pvBuffer, const void *lpmat2) {
    (void)d; (void)uChar; (void)format; (void)lpgm; (void)cjBuffer; (void)pvBuffer; (void)lpmat2;
    return 0xffffffffu; /* GDI_ERROR */
}
G(GetOutlineTextMetricsW, uint32_t, gdc *d, uint32_t cbData, uint8_t *otm) {
    (void)d;
    uint32_t need = 232;
    if (!otm || cbData < need) return need;
    memset(otm, 0, cbData < 256 ? cbData : 256);
    memcpy(otm, &need, 4);
    int32_t tmh = 16, tma = 12, tmd = 4, tmaw = 7, tmmw = 14;
    memcpy(otm + 4, &tmh, 4); memcpy(otm + 8, &tma, 4); memcpy(otm + 12, &tmd, 4);
    memcpy(otm + 24, &tmaw, 4); memcpy(otm + 28, &tmmw, 4);
    uint32_t em = 2048;
    int32_t asc = 1536, desc = -512;
    memcpy(otm + 120, &em, 4);
    memcpy(otm + 124, &asc, 4);
    memcpy(otm + 128, &desc, 4);
    return need;
}
G(GetRegionData, uint32_t, void *rgn, uint32_t nCount, uint8_t *lpRgnData) {
    (void)rgn;
    if (!lpRgnData || nCount < 32) return 32;
    memset(lpRgnData, 0, 32);
    uint32_t hdr = 32, type = 1; /* RDH_RECTANGLES */
    memcpy(lpRgnData + 0, &hdr, 4);
    memcpy(lpRgnData + 4, &type, 4);
    return 32;
}
