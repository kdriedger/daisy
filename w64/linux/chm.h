/* Minimal self-contained CHM (ITSF + MS LZXC) extractor for hhctrl.ocx!HtmlHelpW/A. */
#pragma once
#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static uint32_t chm_u32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint64_t chm_u64(const uint8_t *p) { return (uint64_t)chm_u32(p) | ((uint64_t)chm_u32(p + 4) << 32); }

static uint64_t chm_encint(const uint8_t *b, size_t len, size_t *pos) {
    uint64_t v = 0;
    while (*pos < len) {
        uint8_t c = b[(*pos)++];
        v = (v << 7) | (c & 0x7fu);
        if (!(c & 0x80u)) break;
    }
    return v;
}

typedef struct { char *name; uint32_t sec; uint64_t off, len; } chm_ent;

typedef struct {
    const uint8_t *src;
    size_t len, pos;
    uint64_t buf;
    int bits;
} lzx_bs;

static void bs_init(lzx_bs *b, const uint8_t *s, size_t len, size_t pos) {
    b->src = s; b->len = len; b->pos = pos; b->buf = 0; b->bits = 0;
}
static void bs_ensure(lzx_bs *b, int n) {
    while (b->bits < n && b->pos + 1 < b->len) {
        uint64_t w = (uint64_t)b->src[b->pos] | ((uint64_t)b->src[b->pos + 1] << 8);
        b->pos += 2;
        b->buf |= w << (48 - b->bits);
        b->bits += 16;
    }
    if (b->bits < n && b->pos < b->len) {
        uint64_t w = (uint64_t)b->src[b->pos++];
        b->buf |= w << (48 - b->bits);
        b->bits += 16;
    }
}
static uint32_t bs_peek(lzx_bs *b, int n) {
    if (n <= 0) return 0;
    bs_ensure(b, n);
    return (uint32_t)(b->buf >> (64 - n));
}
static void bs_drop(lzx_bs *b, int n) {
    if (n <= 0) return;
    b->buf <<= n;
    b->bits -= n;
}
static uint32_t bs_read(lzx_bs *b, int n) {
    if (n <= 0) return 0;
    uint32_t v = bs_peek(b, n);
    bs_drop(b, n);
    return v;
}
static void bs_align16(lzx_bs *b) {
    int rem = b->bits & 15;
    if (rem) bs_drop(b, rem);
    while (b->bits >= 16) { b->pos -= 2; b->bits -= 16; }
    b->buf = 0; b->bits = 0;
}

#define LZX_MAIN_MAX 656
#define LZX_LEN_MAX  249
#define LZX_ALN_MAX  8
#define LZX_PRE_MAX  20
#define LZX_TBITS    12
#define LZX_TSIZE    (1 << LZX_TBITS)

/* Full canonical decoder supporting code lengths up to 16 bits without table-size overflow. */
typedef struct {
    int nsym;
    uint8_t lens[LZX_MAIN_MAX];
    uint16_t fast[LZX_TSIZE];
    uint32_t maxcode[17];
    int32_t delta[17];
    uint16_t syms[LZX_MAIN_MAX];
} lzx_tree;

static int tree_build(lzx_tree *t, int nsym) {
    t->nsym = nsym;
    memset(t->fast, 0xff, sizeof t->fast);
    int cnt[17] = {0}, next_code[17] = {0}, offs[17] = {0};
    for (int s = 0; s < nsym; s++) if (t->lens[s] > 0 && t->lens[s] <= 16) cnt[t->lens[s]]++;
    int code = 0, idx = 0;
    for (int bl = 1; bl <= 16; bl++) {
        offs[bl] = idx;
        idx += cnt[bl];
        code = (code + cnt[bl - 1]) << 1;
        next_code[bl] = code;
        t->delta[bl] = offs[bl] - code;
        t->maxcode[bl] = cnt[bl] ? (uint32_t)(code + cnt[bl] - 1) : 0xffffffffu;
    }
    for (int s = 0; s < nsym; s++) {
        int bl = t->lens[s];
        if (bl > 0 && bl <= 16) t->syms[offs[bl]++] = (uint16_t)s;
    }
    for (int bl = 1; bl <= LZX_TBITS; bl++) {
        if (!cnt[bl]) continue;
        int c = next_code[bl];
        uint32_t span = 1u << (LZX_TBITS - bl);
        for (int k = 0; k < cnt[bl]; k++) {
            uint16_t sym = t->syms[t->delta[bl] + c];
            uint32_t base = (uint32_t)c << (LZX_TBITS - bl);
            uint16_t v = (uint16_t)((sym << 5) | bl);
            for (uint32_t j = 0; j < span && base + j < LZX_TSIZE; j++) t->fast[base + j] = v;
            c++;
        }
    }
    return 1;
}

static int tree_dec(lzx_bs *b, const lzx_tree *t) {
    bs_ensure(b, 16);
    uint32_t idx = (uint32_t)(b->buf >> (64 - LZX_TBITS));
    uint16_t fv = t->fast[idx];
    if (fv != 0xffffu) {
        bs_drop(b, fv & 31);
        return fv >> 5;
    }
    for (int bl = LZX_TBITS + 1; bl <= 16; bl++) {
        uint32_t c = (uint32_t)(b->buf >> (64 - bl));
        if (t->maxcode[bl] != 0xffffffffu && c <= t->maxcode[bl]) {
            bs_drop(b, bl);
            return t->syms[t->delta[bl] + (int32_t)c];
        }
    }
    return 0;
}

static int lzx_read_lens(lzx_bs *b, uint8_t *lens, int first, int last) {
    lzx_tree pt;
    memset(&pt, 0, sizeof pt);
    for (int i = 0; i < 20; i++) pt.lens[i] = (uint8_t)bs_read(b, 4);
    tree_build(&pt, 20);
    for (int i = first; i < last; ) {
        int s = tree_dec(b, &pt);
        if (s == 17) {
            int n = 4 + (int)bs_read(b, 4);
            while (n-- > 0 && i < last) lens[i++] = 0;
        } else if (s == 18) {
            int n = 20 + (int)bs_read(b, 5);
            while (n-- > 0 && i < last) lens[i++] = 0;
        } else if (s == 19) {
            int n = 4 + (int)bs_read(b, 1);
            int s2 = tree_dec(b, &pt);
            int v = (lens[i] - s2 + 17) % 17;
            while (n-- > 0 && i < last) lens[i++] = (uint8_t)v;
        } else {
            lens[i] = (uint8_t)((lens[i] - s + 17) % 17);
            i++;
        }
    }
    return 1;
}

static void lzx_un_e8(uint8_t *buf, size_t len, size_t base_off, uint32_t filesize) {
    if (!filesize || len <= 10) return;
    size_t limit = len - 10;
    for (size_t i = 0; i < limit; ) {
        if (buf[i] != 0xe8) { i++; continue; }
        int32_t v = (int32_t)chm_u32(buf + i + 1);
        int32_t cur = (int32_t)(base_off + i);
        if (v >= -cur && v < (int32_t)filesize) {
            uint32_t r = v >= 0 ? (uint32_t)(v - cur) : (uint32_t)(v + (int32_t)filesize);
            buf[i + 1] = (uint8_t)r; buf[i + 2] = (uint8_t)(r >> 8);
            buf[i + 3] = (uint8_t)(r >> 16); buf[i + 4] = (uint8_t)(r >> 24);
        }
        i += 5;
    }
}

static uint8_t *lzx_decompress(const uint8_t *comp, size_t comp_len, uint64_t uncomp_len,
                               uint32_t win_bytes, uint32_t reset_int, const uint64_t *rt, uint32_t nrt) {
    static const uint32_t base_pos[51] = {
        0,1,2,3,4,6,8,12,16,24,32,48,64,96,128,192,256,384,512,768,1024,1536,2048,3072,4096,6144,8192,
        12288,16384,24576,32768,49152,65536,98304,131072,196608,262144,393216,524288,655360,786432,917504,
        1048576,1179648,1310720,1441792,1572864,1703936,1835008,1966080,2097152
    };
    static const uint8_t extra_bits[51] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13,14,14,15,15,16,16,
        17,17,17,17,17,17,17,17,17,17,17,17,17,17,17
    };
    if (win_bytes < 0x8000u) win_bytes = 0x8000u;
    int wbits = 15;
    while ((1u << wbits) < win_bytes && wbits < 21) wbits++;
    int nslots = wbits == 19 ? 42 : wbits == 20 ? 50 : wbits == 21 ? 50 : (wbits * 2);
    int main_syms = 256 + 8 * nslots;
    if (main_syms > LZX_MAIN_MAX) return 0;

    uint8_t *out = calloc(1, (size_t)uncomp_len + 16);
    uint8_t *win = calloc(1, win_bytes);
    if (!out || !win) { free(out); free(win); return 0; }

    lzx_tree main_t, len_t, aln_t;
    memset(&main_t, 0, sizeof main_t);
    memset(&len_t, 0, sizeof len_t);
    memset(&aln_t, 0, sizeof aln_t);
    lzx_bs bs;
    bs_init(&bs, comp, comp_len, 0);

    uint32_t R0 = 1, R1 = 1, R2 = 1;
    uint32_t win_pos = 0, frames_done = 0, btype = 0, blk_rem = 0, e8_sz = 0;
    int header_read = 0;
    size_t out_pos = 0;

    while (out_pos < uncomp_len) {
        size_t frame_end = out_pos + 0x8000u;
        if (frame_end > uncomp_len) frame_end = (size_t)uncomp_len;
        size_t frame_start = out_pos;

        if (reset_int && frames_done > 0 && (frames_done % reset_int) == 0) {
            if (rt && frames_done < nrt && rt[frames_done] < comp_len)
                bs_init(&bs, comp, comp_len, (size_t)rt[frames_done]);
            else
                bs_align16(&bs);
            R0 = R1 = R2 = 1;
            memset(main_t.lens, 0, sizeof main_t.lens);
            memset(len_t.lens, 0, sizeof len_t.lens);
            header_read = 0;
            blk_rem = 0;
        }
        if (!header_read) {
            header_read = 1;
            e8_sz = bs_read(&bs, 1) ? bs_read(&bs, 32) : 0;
        }

        while (out_pos < frame_end) {
            if (blk_rem == 0) {
                btype = bs_read(&bs, 3);
                blk_rem = bs_read(&bs, 24);
                if (btype == 1 || btype == 2) {
                    if (btype == 2) {
                        for (int i = 0; i < 8; i++) aln_t.lens[i] = (uint8_t)bs_read(&bs, 3);
                        tree_build(&aln_t, 8);
                    }
                    lzx_read_lens(&bs, main_t.lens, 0, 256);
                    lzx_read_lens(&bs, main_t.lens, 256, main_syms);
                    tree_build(&main_t, main_syms);
                    lzx_read_lens(&bs, len_t.lens, 0, LZX_LEN_MAX);
                    tree_build(&len_t, LZX_LEN_MAX);
                } else if (btype == 3) {
                    bs_align16(&bs);
                    if (bs.pos + 12 <= bs.len) {
                        R0 = chm_u32(bs.src + bs.pos);
                        R1 = chm_u32(bs.src + bs.pos + 4);
                        R2 = chm_u32(bs.src + bs.pos + 8);
                        bs.pos += 12;
                    }
                } else {
                    free(out); free(win); return 0;
                }
            }
            size_t todo = frame_end - out_pos;
            if (todo > blk_rem) todo = blk_rem;

            if (btype == 3) {
                size_t avail = bs.pos < bs.len ? bs.len - bs.pos : 0;
                size_t n = todo < avail ? todo : avail;
                for (size_t i = 0; i < n; i++) {
                    uint8_t c = bs.src[bs.pos++];
                    win[win_pos] = c;
                    win_pos = (win_pos + 1) & (win_bytes - 1);
                    out[out_pos++] = c;
                }
                if (todo & 1u && bs.pos < bs.len) bs.pos++;
                blk_rem -= (uint32_t)todo;
                continue;
            }

            while (todo > 0) {
                int sym = tree_dec(&bs, &main_t);
                if (sym < 256) {
                    uint8_t c = (uint8_t)sym;
                    win[win_pos] = c;
                    win_pos = (win_pos + 1) & (win_bytes - 1);
                    out[out_pos++] = c;
                    blk_rem--;
                    todo--;
                } else {
                    int msym = sym - 256;
                    int pslot = msym >> 3;
                    int lhdr = msym & 7;
                    uint32_t mlen = (lhdr == 7 ? (uint32_t)tree_dec(&bs, &len_t) + 7u : (uint32_t)lhdr) + 2u;
                    uint32_t off;
                    if (pslot == 0) off = R0;
                    else if (pslot == 1) { off = R1; R1 = R0; R0 = off; }
                    else if (pslot == 2) { off = R2; R2 = R0; R0 = off; }
                    else {
                        int eb = pslot < 51 ? extra_bits[pslot] : 17;
                        uint32_t bp = pslot < 51 ? base_pos[pslot] : 0;
                        uint32_t lo = 0;
                        if (btype == 2 && eb >= 3) {
                            lo = (bs_read(&bs, eb - 3) << 3) | (uint32_t)tree_dec(&bs, &aln_t);
                        } else if (eb > 0) {
                            lo = bs_read(&bs, eb);
                        }
                        off = bp + lo - 2u;
                        R2 = R1; R1 = R0; R0 = off;
                    }
                    if (mlen > todo) mlen = (uint32_t)todo;
                    for (uint32_t i = 0; i < mlen; i++) {
                        uint8_t c = win[(win_pos - off) & (win_bytes - 1)];
                        win[win_pos] = c;
                        win_pos = (win_pos + 1) & (win_bytes - 1);
                        out[out_pos++] = c;
                    }
                    blk_rem -= mlen;
                    todo -= mlen;
                }
            }
        }
        if (e8_sz && frames_done < 0x8000u)
            lzx_un_e8(out + frame_start, out_pos - frame_start, frame_start, e8_sz);
        if (reset_int && frames_done + 1 < nrt && ((frames_done + 1) % reset_int) != 0)
            bs_align16(&bs);
        frames_done++;
    }
    free(win);
    return out;
}

static void chm_mkdirs(const char *path) {
    char tmp[1024]; snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') { *p = 0; mkdir(tmp, 0755); *p = '/'; }
    }
    mkdir(tmp, 0755);
}

static int chm_extract_and_resolve(const char *chm_path, const char *topic, char *out_url, size_t out_cap) {
    if (!chm_path || !*chm_path || !out_url || out_cap < 32) return 0;
    struct stat st;
    if (stat(chm_path, &st) != 0 || st.st_size < 96) return 0;

    uint64_t h = 14695981039346656037ull;
    for (const char *p = chm_path; *p; p++) { h ^= (uint8_t)*p; h *= 1099511628211ull; }
    const char *td = getenv("TMPDIR"); if (!td || !*td) td = "/tmp";
    char dir[512], marker[544];
    snprintf(dir, sizeof dir, "%s/daisy-chm-%016llx", td, (unsigned long long)h);
    snprintf(marker, sizeof marker, "%s/.done-%lld-%lld", dir, (long long)st.st_size, (long long)st.st_mtime);

    int retried = 0;
    FILE *mf = fopen(marker, "rb");
    if (mf) { fclose(mf); goto resolve; }

extract:;
    FILE *f = fopen(chm_path, "rb");
    if (!f) return 0;
    uint8_t *raw = malloc((size_t)st.st_size);
    if (!raw || fread(raw, 1, (size_t)st.st_size, f) != (size_t)st.st_size) { free(raw); fclose(f); return 0; }
    fclose(f);
    size_t rlen = (size_t)st.st_size;
    if (memcmp(raw, "ITSF", 4) != 0) { free(raw); return 0; }

    uint32_t ver = chm_u32(raw + 4);
    uint64_t dir_off = chm_u64(raw + 0x48), dir_len = chm_u64(raw + 0x50);
    uint64_t data_off = ver >= 3 ? chm_u64(raw + 0x58) : (dir_off + dir_len);
    if (dir_off + dir_len > rlen || dir_len < 84 || memcmp(raw + dir_off, "ITSP", 4) != 0) { free(raw); return 0; }

    uint32_t ihdr = chm_u32(raw + dir_off + 8), csz = chm_u32(raw + dir_off + 16);
    if (!csz || ihdr > dir_len) { free(raw); return 0; }

    chm_ent *ents = 0; int nents = 0, cap = 0;
    for (uint64_t p = dir_off + ihdr; p + csz <= dir_off + dir_len; p += csz) {
        if (memcmp(raw + p, "PMGL", 4) != 0) continue;
        uint32_t fsp = chm_u32(raw + p + 4);
        size_t pos = (size_t)p + 20, end = (size_t)p + csz - (fsp < csz ? fsp : csz);
        while (pos < end) {
            uint64_t nl = chm_encint(raw, end, &pos);
            if (pos + nl > end) break;
            char *nm = malloc((size_t)nl + 1);
            memcpy(nm, raw + pos, (size_t)nl); nm[nl] = 0; pos += (size_t)nl;
            uint32_t sec = (uint32_t)chm_encint(raw, end, &pos);
            uint64_t off = chm_encint(raw, end, &pos);
            uint64_t elen = chm_encint(raw, end, &pos);
            if (nents == cap) { cap = cap ? cap * 2 : 128; ents = realloc(ents, (size_t)cap * sizeof *ents); }
            ents[nents++] = (chm_ent){nm, sec, off, elen};
        }
    }

    const chm_ent *cd = 0, *rt_e = 0, *cnt_e = 0;
    for (int i = 0; i < nents; i++) {
        if (strstr(ents[i].name, "ControlData")) cd = &ents[i];
        else if (strstr(ents[i].name, "ResetTable")) rt_e = &ents[i];
        else if (strstr(ents[i].name, "MSCompressed/Content")) cnt_e = &ents[i];
    }

    uint8_t *sec1 = 0; uint64_t sec1_len = 0;
    if (cd && cnt_e && data_off + cd->off + cd->len <= rlen && cd->len >= 20 &&
        data_off + cnt_e->off + cnt_e->len <= rlen) {
        const uint8_t *cp = raw + data_off + cd->off;
        uint32_t reset_int = chm_u32(cp + 12), win_mul = chm_u32(cp + 16);
        uint32_t win_bytes = win_mul ? win_mul * 0x8000u : 0x8000u;
        uint64_t *rto = 0; uint32_t nrt = 0;
        if (rt_e && data_off + rt_e->off + rt_e->len <= rlen && rt_e->len >= 40) {
            const uint8_t *rp = raw + data_off + rt_e->off;
            nrt = chm_u32(rp + 4);
            uint32_t toff = chm_u32(rp + 12);
            sec1_len = chm_u64(rp + 16);
            if (toff + (uint64_t)nrt * 8 <= rt_e->len) {
                rto = malloc((size_t)nrt * 8);
                for (uint32_t i = 0; i < nrt; i++) rto[i] = chm_u64(rp + toff + (size_t)i * 8);
            }
        }
        if (sec1_len > 0)
            sec1 = lzx_decompress(raw + data_off + cnt_e->off, (size_t)cnt_e->len, sec1_len, win_bytes, reset_int, rto, nrt);
        free(rto);
    }

    chm_mkdirs(dir);
    int written = 0;
    for (int i = 0; i < nents; i++) {
        const char *nm = ents[i].name;
        if (nm[0] != '/' || nm[1] == 0 || nm[1] == '#' || nm[1] == '$' || strstr(nm, "..")) continue;
        size_t nl = strlen(nm);
        if (nm[nl - 1] == '/') continue;
        const uint8_t *src = 0;
        if (ents[i].sec == 0 && data_off + ents[i].off + ents[i].len <= rlen)
            src = raw + data_off + ents[i].off;
        else if (ents[i].sec == 1 && sec1 && ents[i].off + ents[i].len <= sec1_len)
            src = sec1 + ents[i].off;
        if (!src) continue;
        char full[1024], parent[1024];
        snprintf(full, sizeof full, "%s%s", dir, nm);
        snprintf(parent, sizeof parent, "%s", full);
        char *sl = strrchr(parent, '/'); if (sl) { *sl = 0; chm_mkdirs(parent); }
        FILE *wf = fopen(full, "wb");
        if (wf) { fwrite(src, 1, (size_t)ents[i].len, wf); fclose(wf); written++; }
    }
    if (written > 0) { FILE *done = fopen(marker, "wb"); if (done) fclose(done); }
    for (int i = 0; i < nents; i++) free(ents[i].name);
    free(ents); free(sec1); free(raw);

resolve:;
    char want[512] = "", frag[256] = "";
    if (topic && *topic) {
        const char *t = topic; while (*t == '/' || *t == '\\') t++;
        const char *hash = strchr(t, '#');
        size_t wl = hash ? (size_t)(hash - t) : strlen(t);
        if (wl >= sizeof want) wl = sizeof want - 1;
        memcpy(want, t, wl); want[wl] = 0;
        for (size_t i = 0; i < wl; i++) if (want[i] == '\\') want[i] = '/';
        if (hash) snprintf(frag, sizeof frag, "%s", hash);
    }
    static const char *const cands[] = {"start.htm", "index.htm", "index.html", "fm/index.htm", 0};
    char found[1024] = "";
    for (int pass = want[0] ? 0 : 1; pass < 5; pass++) {
        const char *rel = pass == 0 ? want : cands[pass - 1];
        if (!rel) break;
        char test[1024]; snprintf(test, sizeof test, "%s/%s", dir, rel);
        if (stat(test, &st) == 0 && S_ISREG(st.st_mode)) { snprintf(found, sizeof found, "%s", test); break; }
        /* Case-insensitive one-level/two-level fallback for lowercase filenames (e.g. FM/index.htm -> fm/index.htm). */
        char low[512]; snprintf(low, sizeof low, "%s", rel);
        for (size_t i = 0; low[i]; i++) low[i] = (char)tolower((unsigned char)low[i]);
        snprintf(test, sizeof test, "%s/%s", dir, low);
        if (stat(test, &st) == 0 && S_ISREG(st.st_mode)) { snprintf(found, sizeof found, "%s", test); break; }
    }
    if (!found[0]) {
        if (!retried) { retried = 1; unlink(marker); goto extract; }
        return 0;
    }
    snprintf(out_url, out_cap, "file://%s%s", found, frag);
    return 1;
}
