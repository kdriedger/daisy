#!/usr/bin/env python3
"""The Omarchy UI/monospace font, the same family lg_font asks fontconfig for.

    omarchy_font.py family      first fc-match monospace family (`omarchy font current`)
    omarchy_font.py file        the TTF/OTF path
    omarchy_font.py --export    T_FONT_MONO=1   (safe for eval; family has spaces)

GetTextFaceW on a stock/default DC answers `family`.  Alacritty/foot size 9 at 96 dpi is
12 px, which is CreateFont height -12, so the size this layer already used stays.
"""
import os, subprocess, sys


def fc_match(fmt):
    try:
        out = subprocess.check_output(
            ['fc-match', 'monospace', '-f', fmt], text=True, stderr=subprocess.DEVNULL)
    except (OSError, subprocess.CalledProcessError):
        return ''
    return out.strip()


def family():
    env = os.environ.get('DAISY_FONT_FAMILY')
    if env:
        return env
    # fc-match returns "JetBrainsMono Nerd Font,JetBrainsMono NF"; take the first alias,
    # the same cut omarchy-font-current makes.
    s = fc_match('%{family}\\n')
    return s.split(',')[0].strip() or 'Liberation Sans'


def font_file():
    env = os.environ.get('DAISY_FONT')
    if env and os.path.isfile(env):
        return env
    s = fc_match('%{file}\\n')
    return s.split('\n')[0].strip()


def is_mono():
    if fc_match('%{spacing}').strip() == '100':
        return True
    fam = family().lower()
    return 'mono' in fam or 'nerd font' in fam


def main(argv):
    if not argv or argv[0] in ('-h', '--help'):
        print(__doc__.strip())
        return 0
    if argv[0] == '--export':
        print('T_FONT_MONO=%d' % (1 if is_mono() else 0))
        return 0
    if argv[0] == 'family':
        print(family())
        return 0
    if argv[0] == 'file':
        print(font_file())
        return 0
    print('unknown command', file=sys.stderr)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
