#!/usr/bin/env python3
"""Assemble the small Direct3D 9 shader language the fixtures write, into vs/ps bytecode.

    d9v_asm.py shaders/f3_cube_vs.asm -o build/x.bin            one shader
    d9v_asm.py --inc tests/linux/d3d9/shaders -o tests/linux/d3d9/f3_shaders.inc
    d9v_asm.py --inc tests/linux/d3d9/shaders -o tests/linux/d3d9/f3_shaders.inc --check

A program ships its shaders as bytecode, so a fixture does too: the .asm files are the source a
person edits, and the generated .inc is what the fixture compiles in - the same shape as
tools/d9v_shaders.py, which generates the fixed-function SPIR-V. Only the subset the fixtures use
is implemented; an unknown instruction is an error rather than a guess.

The .asm format is D3D9 assembly with the version as the first line:

    vs_3_0
    dcl_position o0             ; outputs are generic o# in SM3
    dcl_texcoord0 o1
    dcl_position v0
    dcl_texcoord0 v1
    m4x4 o0, v0, c0
    mov o1.xy, v1

    ps_2_0
    dcl_2d s0
    dcl t0.xy
    texld r0, t0, s0
    mul r0, r0, c0
    mov oC0, r0

Registers are named as D3D9 names them (r#, v#, c#, i#, b#, s#, a0, aL, oPos, oD#, oT#, o#, oC#,
oDepth, t#, vPos, vFace). A source may carry a swizzle (.xyzw), a write mask on the destination,
and a leading '-' for the negate modifier. ';' or '//' starts a comment.
"""
import os
import re
import sys

VERSION = {
    'vs_1_1': 0xFFFE0101, 'vs_2_0': 0xFFFE0200, 'vs_2_x': 0xFFFE0201, 'vs_3_0': 0xFFFE0300,
    'ps_1_1': 0xFFFF0101, 'ps_1_2': 0xFFFF0102, 'ps_1_3': 0xFFFF0103, 'ps_1_4': 0xFFFF0104,
    'ps_2_0': 0xFFFF0200, 'ps_2_x': 0xFFFF0201, 'ps_3_0': 0xFFFF0300,
}

OP = {
    'mov': 1, 'add': 2, 'sub': 3, 'mad': 4, 'mul': 5, 'rcp': 6, 'rsq': 7, 'dp3': 8,
    'dp4': 9, 'min': 10, 'max': 11, 'slt': 12, 'sge': 13, 'exp': 14, 'log': 15, 'lit': 16,
    'dst': 17, 'lrp': 18, 'frc': 19, 'm4x4': 20, 'm4x3': 21, 'm3x4': 22, 'm3x3': 23,
    'm3x2': 24, 'call': 25, 'callnz': 26, 'loop': 27, 'ret': 28, 'endloop': 29, 'endsub': 30,
    'dcl': 31, 'pow': 32, 'crs': 33, 'sgn': 34, 'abs': 35, 'nrm': 36, 'sincos': 37, 'rep': 38,
    'endrep': 39, 'if': 40, 'ifc': 41, 'else': 42, 'endif': 43, 'break': 44, 'breakc': 45,
    'mova': 46, 'defb': 47, 'defi': 48, 'texcrd': 64, 'texkill': 65, 'texld': 66, 'tex': 66,
    'texbem': 67, 'texbeml': 68, 'texreg2ar': 69, 'texreg2gb': 70, 'texm3x2pad': 71,
    'texm3x2tex': 72, 'texm3x3pad': 73, 'texm3x3tex': 74, 'texdepth': 87, 'cmp': 88,
    'dp2add': 90, 'dsx': 91, 'dsy': 92, 'texldd': 93, 'texldl': 95,
}

# D3DSPR: register type numbers; the token keeps the low 3 bits at 28..30 and bits 3..4 at 11..12
R_TEMP, R_INPUT, R_CONST, R_ADDR, R_RASTOUT, R_ATTROUT, R_OUTPUT, R_CONSTINT = range(8)
R_COLOROUT, R_DEPTHOUT, R_SAMPLER, R_CONST2, R_CONST3, R_CONST4, R_CONSTBOOL, R_LOOP = range(8, 16)
R_TEMPF16, R_MISC, R_LABEL, R_PRED = 16, 17, 18, 19

USAGE = {'position': 0, 'blendweight': 1, 'blendindices': 2, 'normal': 3, 'psize': 4,
         'texcoord': 5, 'tangent': 6, 'binormal': 7, 'tessfactor': 8, 'positiont': 9,
         'color': 10, 'fog': 11, 'depth': 12, 'sample': 13}
# dcl_2d / dcl_cube / dcl_volume / dcl_1d: D3DSP_TEXTURETYPE at bit 27
TEXTT = {'1d': 1, '2d': 2, 'cube': 3, 'volume': 4}

SW = 'xyzw'
MASK = {c: 1 << i for i, c in enumerate(SW)}


class AsmError(Exception):
    pass


def reg_type(name, is_dst, ps):
    """(type, number) for a register name with no swizzle or mask. In a pixel shader t# is the\n    texture/attribute register (D3DSPR 3, the number a0 uses in a vertex shader); ps_3_0\n    declares v# instead."""
    m = re.fullmatch(r'([a-zA-Z]+)(\d*)', name)
    if not m:
        raise AsmError('not a register: %r' % name)
    p, n = m.group(1), int(m.group(2) or 0)
    if p == 'r':
        return R_TEMP, n
    if p == 'v':
        return R_INPUT, n
    if p == 'c':
        return R_CONST, n
    if p == 'i':
        return R_CONSTINT, n
    if p == 'b':
        return R_CONSTBOOL, n
    if p == 's':
        return R_SAMPLER, n
    if p == 't':
        return R_ADDR, n                        # ps texture/attribute register
    if p == 'a':
        return R_ADDR, n
    if p == 'aL':
        return R_LOOP, 0
    if p == 'oPos':
        return R_RASTOUT, 0
    if p == 'oFog':
        return R_RASTOUT, 1
    if p == 'oPts':
        return R_RASTOUT, 2
    if p == 'oD':
        return R_ATTROUT, n
    if p == 'oT':
        return R_OUTPUT, n
    if p == 'o':
        return R_OUTPUT, n
    if p == 'oC':
        return R_COLOROUT, n
    if p == 'oDepth':
        return R_DEPTHOUT, 0
    if p == 'vPos':
        return R_MISC, 0
    if p == 'vFace':
        return R_MISC, 1
    raise AsmError('unknown register: %r' % name)


def reg_token(text, is_dst, ps):
    """Encode one register operand, with its write mask (dst) or swizzle (src)."""
    s = text.strip()
    neg = bias = compl = False
    if s.startswith('-'):
        neg, s = True, s[1:].strip()
    base, suffix = s, ''
    if '.' in s:
        base, suffix = s.split('.', 1)
        base = base.strip()
    t, n = reg_type(base, is_dst, ps)
    tok = n | ((t & 7) << 28) | (((t >> 3) & 3) << 11)
    if suffix and not re.fullmatch(r'[xyzw]{1,4}', suffix):
        raise AsmError('bad channel list: %r' % suffix)
    if is_dst:
        m = 0xF                                       # no suffix writes every component
        if suffix:
            m = 0
            for c in suffix:
                m |= MASK[c]
        tok |= m << 16
    else:
        sw = 0xE4                                     # no suffix is the identity .xyzw
        if suffix:
            sw = 0
            for i, c in enumerate(suffix):
                sw |= SW.index(c) << (2 * i)
            for i in range(len(suffix), 4):           # a short swizzle replicates its last channel
                sw |= SW.index(suffix[-1]) << (2 * i)
        tok |= sw << 16
    if not is_dst:
        mod = 6 if compl else 2 if bias else 0
        if neg:
            mod = {0: 1, 6: 13, 2: 3}[mod]
        tok |= mod << 24                              # D3DSP_SRCMOD_SHIFT is 24, not 20
    return tok


def version_of(text):
    v = text.strip()
    if v not in VERSION:
        raise AsmError('unknown shader version %r' % v)
    return VERSION[v], v.startswith('ps')


def assemble(text):
    lines = []
    for ln, raw in enumerate(text.splitlines(), 1):
        line = re.split(r';|//', raw, maxsplit=1)[0].strip()
        if line:
            lines.append((ln, line))
    if not lines:
        raise AsmError('empty shader')
    ver, ps = version_of(lines[0][1])
    major = (ver >> 8) & 0xff
    words = [ver]
    for ln, line in lines[1:]:
        parts = [p.strip() for p in line.split(',')]
        head = parts[0].split()
        if not head:
            raise AsmError('line %d: empty instruction' % ln)
        name = head[0].lower()
        dst_text = ' '.join(head[1:]).strip()      # the destination, when the instruction has one
        args = parts[1:]
        # a declaration carries its usage in the name: dcl_position, dcl_texcoord0, dcl_2d
        if name.startswith('dcl'):
            kind = name[3:].lstrip('_')
            operand = ' '.join([dst_text] + args).strip()
            if kind == '':
                # 'dcl t0.xy' in ps_2_0: an input declaration with no usage token of its own
                dst = reg_token(operand, True, ps)
                extra = 0
                op = 31
            elif kind in TEXTT:
                dst = reg_token(operand, True, ps)
                extra = TEXTT[kind] << 27
                op = 31
            else:
                m = re.fullmatch(r'([a-z]+)(\d*)', kind)
                if not m or m.group(1) not in USAGE:
                    raise AsmError('line %d: unknown declaration dcl_%s' % (ln, kind))
                usage, index = USAGE[m.group(1)], int(m.group(2) or 0)
                if not operand:
                    raise AsmError('line %d: dcl_%s needs a register' % (ln, kind))
                dst = reg_token(operand, True, ps)
                extra = usage | (index << 16)
                op = 31
            words.append(op | (2 << 24) | (0 << 16))
            words.append(extra)
            words.append(dst)
            if operand == '':
                raise AsmError('line %d: declaration with no register' % ln)
            continue
        if name not in OP:
            raise AsmError('line %d: unknown instruction %r' % (ln, name))
        op = OP[name]
        if name == 'def':
            dst = reg_token(dst_text, True, ps)
            vals = [float(v) for v in parts[1:5]]
            if len(vals) != 4:
                raise AsmError('line %d: def takes four floats' % ln)
            words.append(op | (5 << 24))
            words.append(dst)
            for v in vals:
                words.extend(f32(v))
            continue
        if name == 'defi':
            dst = reg_token(dst_text, True, ps)
            words.append(op | (5 << 24))
            words.append(dst)
            words.extend(int(v) & 0xffffffff for v in args[:4])
            continue
        if name == 'defb':
            dst = reg_token(dst_text, True, ps)
            words.append(op | (2 << 24))
            words.append(dst)
            words.append(1 if args[0].strip() not in ('0', 'false') else 0)
            continue
        dst = reg_token(dst_text, True, ps)
        srcs = [reg_token(p, False, ps) for p in args if p]
        words.append(op | (len(srcs) + 1) << 24 | (0 << 16))
        words.append(dst)
        words.extend(srcs)
    words.append(0x0000FFFF)
    return words


def f32(v):
    import struct
    b = struct.pack('<f', v)
    return list(struct.unpack('<I', b))


def to_c(words, name):
    out = ['static const u32 %s[] = {' % name]
    line = '    '
    for i, w in enumerate(words):
        piece = '0x%08x,' % w
        if len(line) + len(piece) > 100:
            out.append(line)
            line = '    '
        line += piece + ' '
    out.append(line.rstrip())
    out.append('};')
    return '\n'.join(out)


def gen_inc(path):
    lines = ['/* generated by tools/d9v_asm.py - do not edit: edit the .asm instead */',
             '#pragma once']
    pair = []
    for f in sorted(os.listdir(path)):
        if not f.endswith('.asm'):
            continue
        stem = os.path.splitext(f)[0]
        src = open(os.path.join(path, f)).read()
        w = assemble(src)
        v = w[0]
        kind = 'ps' if (v >> 16) & 0xffff == 0xffff else 'vs'
        name = re.sub(r'\W', '_', stem) + '_' + kind
        lines.append(to_c(w, name))
        pair.append((name, len(w), kind, '%d.%d' % ((v >> 8) & 0xff, v & 0xff)))
    lines.append('')
    return '\n'.join(lines) + '\n', pair


def main(argv):
    args = argv[1:]
    if not args:
        print(__doc__)
        return 2
    if args[0] == '--inc':
        src = args[1]
        out = args[3] if len(args) > 3 else None
        check = '--check' in args
        if not out:
            print('--inc needs -o <file>')
            return 2
        text, pair = gen_inc(src)
        if check:
            try:
                cur = open(out).read()
            except OSError:
                cur = None
            if cur != text:
                print('FAIL  %s is stale, regenerate it with tools/d9v_asm.py' % out)
                return 1
            print('ok    %s is current (%d shaders)' % (out, len(pair)))
            return 0
        open(out, 'w').write(text)
        for name, n, kind, ver in pair:
            print('ok    %-28s %s %s, %d words' % (name, kind, ver, n))
        return 0
    src = args[0]
    out = None
    for i, a in enumerate(args):
        if a == '-o':
            out = args[i + 1]
    words = assemble(open(src).read())
    blob = b''.join(w.to_bytes(4, 'little') for w in words)
    if out:
        open(out, 'wb').write(blob)
        print('%s: %d words, %d bytes' % (out, len(words), len(blob)))
    else:
        print('\n'.join(to_c(words, 'shader')))
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main(sys.argv))
    except AsmError as e:
        print('FAIL  %s' % e)
        sys.exit(1)
