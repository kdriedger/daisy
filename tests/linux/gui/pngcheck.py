#!/usr/bin/env python3
"""Read one of the runtime's DAISY_SHOT PNGs with zlib alone and check its pixels.

    pngcheck.py frame.png 200x120 solid:0,0,200,40,cc2020 count:0,0,200,40,ffffff,100

Assertions, one per argument after the size:
    solid:X0,Y0,X1,Y1,RRGGBB[,TOL] every pixel in the half-open box is that colour, by default
                                 exactly; a tolerance is for a colour the driver rounds - Clear's
                                 0.45 reaches the image as 0x72 on a conversion that truncates and
                                 0x73 on one that rounds
    count:X0,Y0,X1,Y1,RRGGBB,MIN at least MIN pixels in the box are that colour
    absent:X0,Y0,X1,Y1,RRGGBB[,TOL]  no pixel in the box is that colour, within TOL (0) - the
                                 depth test's shape of assertion: a colour that must not have
                                 survived to the image
    diff:X0,Y0,X1,Y1,RRGGBB,MIN  at least MIN pixels in the box are NOT that colour
    ink:X0,Y0,X1,Y1,RRGGBB,MIN   at least MIN pixels in the box differ from that colour by more
                                 than 24 in some channel - antialiased glyph edges included
    grey:X0,Y0,X1,Y1,MIN[,LVL,TOL] at least MIN pixels in the box are neutral - all three channels
                                 within TOL (16) of each other - and at least LVL (170) bright.
                                 This is how a text-covered box proves the font atlas arrived with
                                 its three colour channels: a single-channel texture samples as
                                 (r, 0, 0, 1), so glyphs drawn from it are red, not grey
    sample:X,Y,RRGGBB,TOL        the pixel at X,Y is within TOL of that colour in every channel -
                                 for a point a rasteriser interpolated, where the exact value is
                                 the driver's arithmetic rather than the program's intent
    partial:X0,Y0,X1,Y1,BG,FG,MIN at least MIN pixels are a blend of BG and FG: not within 8 of
                                 either, but each channel sits between them.  Antialiased glyph
                                 edges against a solid face produce these; a bilevel blit does not.
    changed:X0,Y0,X1,Y1,MIN[,TOL] at least MIN pixels in the box differ from the same box of the
                                 --against image by more than TOL (24) in some channel
    same:X0,Y0,X1,Y1,MAX[,TOL]   at most MAX pixels in the box differ from that image
                                 A widget's answer is a different picture, but the pixels of
                                 "counter = 1" are a font raster, not a promise; the two frames
                                 are compared instead, in one box, with every pixel outside it
                                 held still by the `same` on the box that did not move.
The image must be 8-bit RGBA - what plat.c writes - and every chunk CRC must verify, so a
truncated or malformed capture fails here rather than being read as blank.
"""
import struct, sys, zlib


def read_png(path):
    d = open(path, 'rb').read()
    if d[:8] != b'\x89PNG\r\n\x1a\n':
        raise SystemExit('FAIL  %s: not a PNG' % path)
    pos, idat, W = 8, b'', None
    while pos < len(d):
        n = struct.unpack('>I', d[pos:pos + 4])[0]
        tag = d[pos + 4:pos + 8]
        data = d[pos + 8:pos + 8 + n]
        crc = struct.unpack('>I', d[pos + 8 + n:pos + 12 + n])[0]
        if zlib.crc32(tag + data) & 0xffffffff != crc:
            raise SystemExit('FAIL  %s: %s chunk CRC is wrong' % (path, tag.decode()))
        if tag == b'IHDR':
            W, H, depth, ctype, comp, filt, inter = struct.unpack('>IIBBBBB', data)
            if (depth, ctype) != (8, 6):
                raise SystemExit('FAIL  %s: IHDR is %d-bit type %d, expected 8-bit RGBA' % (path, depth, ctype))
        elif tag == b'IDAT':
            idat += data
        elif tag == b'IEND':
            break
        pos += 12 + n
    if W is None:
        raise SystemExit('FAIL  %s: no IHDR' % path)
    raw = zlib.decompress(idat)
    stride = W * 4 + 1
    if len(raw) != stride * H:
        raise SystemExit('FAIL  %s: %d bytes of scanlines, expected %d' % (path, len(raw), stride * H))
    px = []
    for y in range(H):
        o = y * stride
        if raw[o] != 0:
            raise SystemExit('FAIL  %s: row %d uses filter %d, the runtime writes 0' % (path, y, raw[o]))
        for x in range(W):
            p = o + 1 + x * 4
            px.append((raw[p], raw[p + 1], raw[p + 2], raw[p + 3]))
    return W, H, px


def arg_rgb(s):
    v = int(s, 16)
    return ((v >> 16) & 255, (v >> 8) & 255, v & 255)


def main(argv):
    path, size = argv[1], argv[2]
    ew, eh = (int(v) for v in size.lower().split('x'))
    W, H, px = read_png(path)
    specs, against, bpx = [], None, None
    for a in argv[3:]:
        if a.startswith('--against='):
            against = a.split('=', 1)[1]
        else:
            specs.append(a)
    if against:
        bW, bH, bpx = read_png(against)
        if (bW, bH) != (W, H):
            print('FAIL  %s is %dx%d, --against %s is %dx%d' % (path, W, H, against, bW, bH))
            return 1
    bad = 0
    if (W, H) != (ew, eh):
        print('FAIL  %s is %dx%d, expected %dx%d' % (path, W, H, ew, eh))
        return 1
    for spec in specs:
        kind, rest = spec.split(':', 1)
        f = rest.split(',')
        if kind == 'sample':
            x, y = int(f[0]), int(f[1])
            c = arg_rgb(f[2]); tol = int(f[3])
            if not (0 <= x < W and 0 <= y < H):
                print('FAIL  bad pixel in %s' % spec); bad += 1; continue
            p = px[y * W + x][:3]
            d = max(abs(p[i] - c[i]) for i in range(3))
            ok = d <= tol
            print('%s  %-42s is %02x%02x%02x, %02x%02x%02x off by %d (tolerance %d)'
                  % ('ok  ' if ok else 'FAIL', spec, *c, *p, d, tol))
            bad += 0 if ok else 1
            continue
        x0, y0, x1, y1 = (int(v) for v in f[:4])
        if x0 < 0 or y0 < 0 or x1 > W or y1 > H or x1 <= x0 or y1 <= y0:
            print('FAIL  bad box in %s' % spec); bad += 1; continue
        if kind in ('changed', 'same'):
            if not against:
                print('FAIL  %s needs an --against image' % spec); bad += 1; continue
            tol = int(f[5]) if len(f) > 5 else 24
            moved = sum(1 for y in range(y0, y1) for x in range(x0, x1)
                        if max(abs(px[y * W + x][i] - bpx[y * W + x][i]) for i in range(3)) > tol)
            ok = moved >= int(f[4]) if kind == 'changed' else moved <= int(f[4])
            print('%s  %-42s %d pixels moved (>%d from %s), allowed %s %s'
                  % ('ok  ' if ok else 'FAIL', spec, moved, tol, against.rsplit('/', 1)[-1],
                     'at least' if kind == 'changed' else 'at most', f[4]))
            bad += 0 if ok else 1
            continue
        c = arg_rgb(f[4])
        hits = sum(1 for y in range(y0, y1) for x in range(x0, x1) if px[y * W + x][:3] == c)
        total = (x1 - x0) * (y1 - y0)
        if kind == 'solid':
            if len(f) > 5:
                tol = int(f[5])
                hits = sum(1 for y in range(y0, y1) for x in range(x0, x1)
                           if max(abs(px[y * W + x][i] - c[i]) for i in range(3)) <= tol)
            ok = hits == total
            print('%s  %-42s %d/%d pixels are %02x%02x%02x' % ('ok  ' if ok else 'FAIL', spec, hits, total, *c))
        elif kind == 'ink':
            hits = sum(1 for y in range(y0, y1) for x in range(x0, x1)
                       if max(abs(px[y * W + x][i] - c[i]) for i in range(3)) > 24)
            ok = hits >= int(f[5])
            print('%s  %-42s %d inked pixels (need %s)' % ('ok  ' if ok else 'FAIL', spec, hits, f[5]))
        elif kind == 'grey':
            lvl = int(f[5]) if len(f) > 5 else 170
            tol = int(f[6]) if len(f) > 6 else 16
            hits = sum(1 for y in range(y0, y1) for x in range(x0, x1)
                       if min(px[y * W + x][:3]) >= lvl
                       and max(px[y * W + x][:3]) - min(px[y * W + x][:3]) <= tol)
            ok = hits >= int(f[4])
            print('%s  %-42s %d neutral, bright pixels (need %s)' % ('ok  ' if ok else 'FAIL', spec, hits, f[4]))
        elif kind == 'count':
            ok = hits >= int(f[5])
            print('%s  %-42s %d pixels of %02x%02x%02x (need %s)' % ('ok  ' if ok else 'FAIL', spec, hits, *c, f[5]))
        elif kind == 'absent':
            tol = int(f[5]) if len(f) > 5 else 0
            hits = sum(1 for y in range(y0, y1) for x in range(x0, x1)
                       if max(abs(px[y * W + x][i] - c[i]) for i in range(3)) <= tol)
            ok = hits == 0
            print('%s  %-42s %d pixels of %02x%02x%02x, allowed 0' % ('ok  ' if ok else 'FAIL', spec, hits, *c))
        elif kind == 'diff':
            ok = total - hits >= int(f[5])
            print('%s  %-42s %d pixels differ from %02x%02x%02x (need %s)' % ('ok  ' if ok else 'FAIL', spec, total - hits, *c, f[5]))
        elif kind == 'partial':
            bg, fg = arg_rgb(f[4]), arg_rgb(f[5])
            need = int(f[6])
            def between(p):
                if max(abs(p[i] - bg[i]) for i in range(3)) <= 8: return False
                if max(abs(p[i] - fg[i]) for i in range(3)) <= 8: return False
                for i in range(3):
                    lo, hi = (bg[i], fg[i]) if bg[i] <= fg[i] else (fg[i], bg[i])
                    if p[i] < lo - 8 or p[i] > hi + 8: return False
                return True
            hits = sum(1 for y in range(y0, y1) for x in range(x0, x1) if between(px[y * W + x][:3]))
            ok = hits >= need
            print('%s  %-42s %d blended pixels (need %s)' % ('ok  ' if ok else 'FAIL', spec, hits, need))
        else:
            print('FAIL  unknown assertion %r' % kind); bad += 1; continue
        bad += 0 if ok else 1
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
