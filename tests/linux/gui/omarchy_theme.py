#!/usr/bin/env python3
"""The same GetSysColor map as w64/linux/theme.c, so a PNG assertion can name a theme colour.

    omarchy_theme.py --export     shell assignments T_WINDOW=... T_MENUBAR=...
    omarchy_theme.py window       framebuffer hex (no #) of COLOR_WINDOW
    omarchy_theme.py --cref window COLORREF hex of COLOR_WINDOW

Path search (first existing file wins), matching theme.c:
    $DAISY_THEME
    ~/.local/state/omarchy/current/theme/colors.toml
    ~/.config/omarchy/current/theme/colors.toml
    ~/.config/omarchy/current/colors.toml
Without a file the classic Win32 table is used, so the suite still runs off an Omarchy box.
"""
import os, re, sys

CLASSIC_CREF = [
    0xc8c8c8, 0, 0xd1b499, 0xdbcdbf, 0xf0f0f0, 0xffffff, 0x646464, 0, 0, 0,
    0xb4b4b4, 0xfcf7f4, 0xababab, 0xd77800, 0xffffff, 0xf0f0f0, 0xa0a0a0, 0x6d6d6d, 0, 0,
    0xffffff, 0x696969, 0xe3e3e3, 0, 0xe1ffff, 0, 0xcc6600, 0xead1b9, 0xf2e4d7, 0xd77800, 0xf0f0f0,
]

# Win32 GetSysColor indices we name for tests
IDX = {
    'scrollbar': 0, 'background': 1, 'activecaption': 2, 'inactivecaption': 3,
    'menu': 4, 'window': 5, 'windowframe': 6, 'menutext': 7, 'windowtext': 8,
    'captiontext': 9, 'activeborder': 10, 'inactiveborder': 11, 'appworkspace': 12,
    'highlight': 13, 'highlighttext': 14, 'btnface': 15, 'btnshadow': 16,
    'graytext': 17, 'btntext': 18, 'btnhighlight': 20, 'menuhilight': 29, 'menubar': 30,
    'border': 6,
}


def swap(c):
    return ((c & 0xff) << 16) | (c & 0xff00) | ((c >> 16) & 0xff)


def theme_path():
    env = os.environ.get('DAISY_THEME')
    if env:
        return env
    home = os.environ.get('HOME', '')
    for rel in (
        '/.local/state/omarchy/current/theme/colors.toml',
        '/.config/omarchy/current/theme/colors.toml',
        '/.config/omarchy/current/colors.toml',
    ):
        p = home + rel
        if os.path.isfile(p):
            return p
    return None


def parse_toml(path):
    t = {}
    try:
        text = open(path).read()
    except OSError:
        return t
    for m in re.finditer(r'^([A-Za-z_][A-Za-z0-9_]*)\s*=\s*"?#?([0-9A-Fa-f]{6})"?', text, re.M):
        t[m.group(1)] = int(m.group(2), 16)
    return t


def sysc_cref():
    """31 COLORREFs, identical to lg_syscolor's table after load."""
    c = list(CLASSIC_CREF)
    path = theme_path()
    t = parse_toml(path) if path else {}
    if not t.get('background') or not t.get('foreground') or not t.get('accent'):
        return c, False, path
    bg = t['background']
    dark_bg = t.get('dark_background', bg)
    lighter = t.get('lighter_background', bg)
    fg = t['foreground']
    dark_fg = t.get('dark_foreground', fg)
    bright_fg = t.get('bright_foreground', fg)
    accent = t['accent']
    muted = t.get('muted', fg)
    def cref(rgb):
        return swap(rgb)
    cbg, cdark, clight = cref(bg), cref(dark_bg), cref(lighter)
    cfg, cdim, cbr = cref(fg), cref(dark_fg), cref(bright_fg)
    cacc, cmut = cref(accent), cref(muted)
    c[0] = cmut
    c[1] = cbg
    c[2] = cacc
    c[3] = cmut
    c[4] = clight
    c[5] = cbg
    c[6] = cmut
    c[7] = cfg
    c[8] = cfg
    c[9] = cbr
    c[10] = cacc
    c[11] = cmut
    c[12] = cdark
    c[13] = cacc
    c[14] = cbg
    c[15] = clight
    c[16] = cmut
    c[17] = cdim
    c[18] = cfg
    c[19] = cdim
    c[20] = cmut
    c[21] = cmut
    c[22] = cmut
    c[23] = cfg
    c[24] = clight
    c[26] = cacc
    c[27] = cacc
    c[28] = cmut
    c[29] = cacc
    c[30] = clight
    return c, True, path


def rgb_of(name):
    table, _, _ = sysc_cref()
    return swap(table[IDX[name]])


def main(argv):
    if not argv or argv[0] in ('-h', '--help'):
        print(__doc__.strip())
        return 0
    table, from_file, path = sysc_cref()
    if argv[0] == '--export':
        names = ('window', 'menubar', 'menu', 'highlight', 'highlighttext',
                 'btnface', 'border', 'menutext', 'windowtext', 'btntext')
        for n in names:
            print('T_%s=%06x' % (n.upper(), swap(table[IDX[n]])))
        print('T_THEME=%s' % (1 if from_file else 0))
        if path:
            print('T_THEME_PATH=%s' % path)
        return 0
    cref = False
    if argv[0] == '--cref':
        cref = True
        argv = argv[1:]
    if not argv:
        print('need a colour name', file=sys.stderr)
        return 2
    name = argv[0].lower()
    if name not in IDX:
        print('unknown colour %s' % name, file=sys.stderr)
        return 2
    v = table[IDX[name]]
    print('%06x' % (v if cref else swap(v)))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
