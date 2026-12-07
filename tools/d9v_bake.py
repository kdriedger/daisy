#!/usr/bin/env python3
"""Bake the shader bytecode a learn run recorded into SPIR-V, as w64/linux/d9v_bake.inc.

    python3 -I tools/d9v_bake.py <learn-dir> -o w64/linux/d9v_bake.inc
    python3 -I tools/d9v_bake.py <learn-dir> -o w64/linux/d9v_bake.inc --check

A learn directory holds one file per shader the run saw handed to CreateVertexShader or
CreatePixelShader: `<16 hex digits>.bin`, a u32 magic 0x4439424B ('KB9D'), a u32 kind (0 vertex,
1 pixel), a u32 word count, then that many little-endian u32 bytecode words. The file name is the
FNV-1a 64 of those words taken as little-endian bytes; this tool recomputes it and refuses a file
whose name disagrees, so a table keyed by that hash can never point at the wrong program.

Each shader is translated to GLSL 450 (D3D9 assembly, shader model 2 and 3 only), compiled by
glslangValidator to Vulkan 1.3 SPIR-V, checked by spirv-val, and written out as a C array. Nothing
is translated or compiled while a program runs: this is the build-time half of that rule, and a
shader the bake does not hold stays a traced `not implemented` in the C runtime.

The translator mirrors runtime/d3d9_shader.c, the Mac runtime's bytecode -> Metal path: the same
parser, the same register semantics, the same instruction switch. Where MSL and GLSL name a thing
differently, the conventions w64/linux/d9v_draw.c's pipeline layout fixes decide what this emits -
the constant block at binding 0 (a vertex shader's c#n is d9c.c[n], a pixel shader's is
d9c.c[256+n]), inputs and outputs at the locations that layout expects, and the y flip in
gl_Position that Vulkan's clip space needs. What those conventions have no slot for (the sampler
state's mip bias in texldb, fog, alpha test, sRGB, the half-pixel offset) is not invented here:
the C runtime applies those after the shader, exactly as it does on the fixed-function path.

A shader this tool cannot translate is a hard error naming the shader, not a guess and not a
silent skip: the build fails, and the alternative - a cleared slot that renders nothing - would
look like the program's own bug. Shader model 1 and its texture ops, cube and volume samplers, the
blend/tessellator vertex inputs, and any opcode outside the switch below all take that path.
"""
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

MAGIC = 0x4439424B                      # 'KB9D' little-endian: the first word of a learn file
FNV_OFFSET = 0xCBF29CE484222325
FNV_PRIME = 0x100000001B3
M64 = (1 << 64) - 1

GLSLANG = '/usr/bin/glslangValidator'
SPIRV_VAL = '/usr/bin/spirv-val'

SW = 'xyzw'

# D3DSPR: register type. Bits 28..30 hold the low three, bits 11..12 the next two, so the types
# past 7 (s, i, b, aL, ...) need both halves - the same unpacking the C parser does.
(R_TEMP, R_INPUT, R_CONST, R_ADDR, R_RASTOUT, R_ATTROUT, R_OUTPUT, R_CONSTINT,
 R_COLOROUT, R_DEPTHOUT, R_SAMPLER, R_CONST2, R_CONST3, R_CONST4, R_CONSTBOOL, R_LOOP,
 R_TEMPF16, R_MISC, R_LABEL, R_PRED) = range(20)

SRC_MOD = {0: '', 1: '-', 2: 'bias ', 3: 'biasneg ', 4: 'sign ', 5: 'signneg ', 6: '1-',
           7: 'x2 ', 8: '-x2 ', 9: 'dz ', 10: 'dw ', 11: 'abs ', 12: '-abs ', 13: '!'}

# Every ps_1_x texture op, refused by name so a recorded ps_1_x shader fails the bake instead of
# turning into a guess.
SM1_TEXTURE_OPS = {64: 'texcoord/texcrd', 67: 'texbem', 68: 'texbeml', 69: 'texreg2ar',
                   70: 'texreg2gb', 71: 'texm3x2pad', 72: 'texm3x2tex', 73: 'texm3x3pad',
                   74: 'texm3x3tex', 76: 'texm3x3spec', 77: 'texm3x3vspec', 82: 'texreg2rgb',
                   83: 'texdp3tex', 84: 'texm3x2depth', 85: 'texdp3', 86: 'texm3x3',
                   87: 'texdepth', 89: 'bem'}

OPNAME = {0: 'nop', 1: 'mov', 2: 'add', 3: 'sub', 4: 'mad', 5: 'mul', 6: 'rcp', 7: 'rsq',
          8: 'dp3', 9: 'dp4', 10: 'min', 11: 'max', 12: 'slt', 13: 'sge', 14: 'exp',
          15: 'log', 16: 'lit', 17: 'dst', 18: 'lrp', 19: 'frc', 20: 'm4x4', 21: 'm4x3',
          22: 'm3x4', 23: 'm3x3', 24: 'm3x2', 25: 'call', 26: 'callnz', 27: 'loop',
          28: 'ret', 29: 'endloop', 30: 'endsub', 31: 'dcl', 32: 'pow', 33: 'crs', 34: 'sgn',
          35: 'abs', 36: 'nrm', 37: 'sincos', 38: 'rep', 39: 'endrep', 40: 'if', 41: 'ifc',
          42: 'else', 43: 'endif', 44: 'break', 45: 'breakc', 46: 'mova', 47: 'defb',
          48: 'defi', 64: 'texcrd', 65: 'texkill', 66: 'texld', 78: 'exp', 79: 'log',
          80: 'cnd', 81: 'def', 88: 'cmp', 90: 'dp2add', 91: 'dsx', 92: 'dsy', 93: 'texldd',
          94: 'setp', 95: 'texldl', 96: 'breakp'}

USAGE_NAME = {0: 'position', 1: 'blendweight', 2: 'blendindices', 3: 'normal', 4: 'psize',
              5: 'texcoord', 6: 'tangent', 7: 'binormal', 8: 'tessfactor', 9: 'positiont',
              10: 'color', 11: 'fog', 12: 'depth', 13: 'sample'}

SAMP_TYPE = {1: '1d', 2: '2d', 3: 'cube', 4: 'volume'}

# Both stages must see exactly these bytes, or the block the C side uploads disagrees.
CONST_BLOCK = ('layout(set = 0, binding = 0, std140) uniform D9C { vec4 c[480]; ivec4 i[32]; '
               'ivec4 b[32]; } d9c;')

HELPERS = {
    'rcp': 'float d3d_rcp(float x) { return x == 1.0 ? 1.0 : 1.0 / x; }',
    'rsq': 'float d3d_rsq(float x) { float a = abs(x); return a == 1.0 ? 1.0 : inversesqrt(a); }',
    'log': ('float d3d_log(float x) { float a = abs(x); '
            'return a == 0.0 ? uintBitsToFloat(0xff800000u) : log2(a); }'),
    'lit': ('vec4 d3d_lit(vec4 s) {\n'
            '    vec4 d = vec4(1.0, 0.0, 0.0, 1.0);\n'
            '    if (s.x > 0.0) { d.y = s.x; if (s.y > 0.0) '
            'd.z = pow(s.y, clamp(s.w, -127.9961, 127.9961)); }\n'
            '    return d;\n}'),
}


class BakeError(Exception):
    """A shader that cannot be translated. The message names the shader and the reason."""


# ---------------------------------------------------------------- bytecode

def regtype(t):
    return ((t >> 28) & 7) | ((t >> 8) & 0x18)


def swift(tok):
    s = (tok >> 16) & 0xff
    return ''.join(SW[(s >> (2 * i)) & 3] for i in range(4))


def mask_of(tok):
    m = (tok >> 16) & 0xf
    if m == 0:
        return 'xyzw'
    return ''.join(SW[i] for i in range(4) if m >> i & 1)


class Param:
    __slots__ = ('tok', 'rel', 'has_rel')

    def __init__(self, tok):
        self.tok = tok
        self.rel = 0
        self.has_rel = False


class Insn:
    __slots__ = ('op', 'ctrl', 'pred_on', 'itok', 'dst', 'src', 'pred', 'extra', 'start',
                 'has_dst')

    def __init__(self):
        self.has_dst = False        # r0's token is 0, so a truthiness test cannot stand in
        self.op = 0
        self.ctrl = 0
        self.pred_on = False
        self.itok = 0
        self.dst = Param(0)
        self.src = []
        self.pred = Param(0)
        self.extra = []
        self.start = 0


class Prog:
    def __init__(self):
        self.ps = False
        self.major = 0
        self.minor = 0
        self.ins = []
        self.vin = {}                # v# -> (usage, index)
        self.vout = {}               # o# -> (usage, index)
        self.pin = {}                # ps v# / ps_2_0 t# -> (usage, index)
        self.samp_type = {}
        self.defc = {}
        self.defi = {}
        self.defb = {}
        self.labels = {}
        self.temps = set()
        self.colors_written = set()
        self.depth_written = False
        self.textures = set()
        self.uses_a0 = False
        self.uses_aL = False
        self.uses_p0 = False
        self.misc = set()
        self.written = set()         # (register type, number) the shader writes


def parse(words, tag):
    """The tokenizer of runtime/d3d9_shader.c parse(), for shader model 2 and 3 only."""
    p = Prog()
    if not words:
        raise BakeError('%s: empty shader' % tag)
    ver = words[0]
    if (ver >> 16) not in (0xFFFF, 0xFFFE):
        raise BakeError('%s: bad version token %#010x' % (tag, ver))
    p.ps = (ver >> 16) == 0xFFFF
    p.major = (ver >> 8) & 0xff
    p.minor = ver & 0xff
    if p.major < 2 or p.major > 3:
        raise BakeError('%s: %s_%d_%d is outside shader model 2 and 3, which this baker covers'
                        % (tag, 'ps' if p.ps else 'vs', p.major, p.minor))
    i = 1
    n = len(words)
    while i < n:
        it = words[i]
        op = it & 0xffff
        if op in (0xFFFF, 0xFFFD):                 # end of program / END token
            break
        if op == 0xFFFE:                                     # comment
            i += 1 + ((it >> 16) & 0x7fff)
            continue
        in_ = Insn()
        in_.op = op
        in_.ctrl = (it >> 16) & 0xff
        in_.itok = it
        in_.start = i
        length = (it >> 24) & 0xf
        i += 1
        end = i + length
        if end > n:
            raise BakeError('%s: truncated at %s (instruction %d)'
                            % (tag, OPNAME.get(op, 'op %d' % op), len(p.ins)))
        if op == 31:                                         # dcl: usage/sampler token, dst
            in_.extra = [words[i]]
            i += 1
            in_.dst = Param(words[i])
            in_.has_dst = True
            i += 1
        elif op in (81, 48):                                 # def / defi: dst, four words
            in_.dst = Param(words[i])
            in_.has_dst = True
            i += 1
            in_.extra = list(words[i:i + 4])
            i += 4
        elif op == 47:                                       # defb: dst, one word
            in_.dst = Param(words[i])
            in_.has_dst = True
            i += 1
            in_.extra = [words[i]]
            i += 1
        else:
            def take(what):
                if i >= end:
                    raise BakeError('%s: %s at word %d is short of its %s'
                                    % (tag, OPNAME.get(op, 'op %d' % op), in_.start, what))
                return words[i]
            has_dst = op not in (0, 25, 26, 27, 28, 29, 30, 38, 39, 40, 41, 42, 43, 44, 45,
                                 65, 96)
            if op == 65:                                     # texkill: the tested register
                in_.dst = Param(take('destination'))
                in_.has_dst = True
                i += 1
            elif has_dst:
                in_.dst = Param(take('destination'))
                in_.has_dst = True
                i += 1
                if (in_.dst.tok >> 13) & 1 and p.major >= 3:  # write to a relatively addressed reg
                    in_.dst.rel = take('relative address token')
                    in_.dst.has_rel = True
                    i += 1
            if it & (1 << 28):                               # predicated instruction
                in_.pred_on = True
                in_.pred = Param(take('predicate token'))
                i += 1
            while i < end and len(in_.src) < 4:
                s = Param(words[i])
                i += 1
                if (s.tok >> 13) & 1:                        # relative address token follows
                    s.has_rel = True
                    s.rel = words[i] if i < end else 0
                    i += 1
                in_.src.append(s)
            if i != end:
                i = end
        p.ins.append(in_)
    if not p.ins:
        raise BakeError('%s: no instructions' % tag)
    return p


def scan(p, tag):
    """The declaration and register-use pass of runtime/d3d9_shader.c scan()."""
    for k, in_ in enumerate(p.ins):
        op = in_.op
        dt = regtype(in_.dst.tok)
        dn = in_.dst.tok & 0x7ff
        if op == 31:
            u = in_.extra[0]
            usage = u & 0x1f
            index = (u >> 16) & 0xf
            if dt == R_SAMPLER:
                p.samp_type[dn] = (u >> 27) & 0xf
            elif dt == R_INPUT and not p.ps:
                p.vin[dn] = (usage, index)
            elif dt == R_INPUT and p.ps:
                p.pin[dn] = (usage, index) if p.major >= 3 else (10, dn)
            elif dt == R_ADDR and p.ps:
                p.textures.add(dn)                           # ps_2_0 dcl t#
            elif dt == R_OUTPUT and p.ps:
                raise BakeError('%s: a pixel shader cannot declare output register o%d'
                                % (tag, dn))
            elif dt == R_OUTPUT:
                p.vout[dn] = (usage, index)
            elif dt == R_MISC:
                p.misc.add(dn)
            continue
        if op == 81:
            p.defc[dn] = in_.extra
            continue
        if op == 48:
            p.defi[dn] = in_.extra
            continue
        if op == 47:
            p.defb[dn] = in_.extra[0]
            continue
        if op == 30:
            p.labels[in_.src[0].tok & 0x7ff] = k      # the C keys a label by instruction index
            continue
        if in_.has_dst and op != 65:
            if dt in (R_TEMP, R_TEMPF16):
                p.temps.add(dn)
            if dt == R_COLOROUT:
                p.colors_written.add(dn)
            if dt == R_DEPTHOUT:
                p.depth_written = True
            if dt == R_ADDR and not p.ps:
                p.uses_a0 = True
            if dt == R_PRED:
                p.uses_p0 = True
            p.written.add((dt, dn))
        if in_.pred_on:
            p.uses_p0 = True
            if ((in_.pred.tok >> 24) & 0xf):
                pass
        for s in in_.src:
            st = regtype(s.tok)
            sn = s.tok & 0x7ff
            if st in (R_TEMP, R_TEMPF16):
                p.temps.add(sn)
            if st == R_CONST and s.has_rel:
                if regtype(s.rel) == R_LOOP:
                    p.uses_aL = True
                else:
                    p.uses_a0 = True
            if st == R_LOOP:
                p.uses_aL = True
            if st == R_ADDR:
                if p.ps:
                    p.textures.add(sn)
                else:
                    p.uses_a0 = True
            if st == R_MISC:
                p.misc.add(sn)
            if st == R_INPUT and p.ps and p.major < 3 and sn < 2:
                p.pin[sn] = (10, sn)
        if op in (66, 93, 95) and len(in_.src) > 1:
            p.samp_type.setdefault(in_.src[1].tok & 0x7ff, 2)
        if op == 65 and dt == R_ADDR and p.ps:
            p.textures.add(dn)
    return p


# ---------------------------------------------------------------- operand text, for the comments

def dreg(p, tok):
    t = regtype(tok)
    n = tok & 0x7ff
    if t in (R_TEMP, R_TEMPF16):
        return 'r%d' % n
    if t == R_INPUT:
        return 'v%d' % n
    if t == R_CONST:
        return 'c%d' % n
    if t == R_ADDR:
        return 't%d' % n if p.ps else 'a0'
    if t == R_RASTOUT:
        return ('oPos', 'oFog', 'oPts')[n] if n < 3 else 'rast%d' % n
    if t == R_ATTROUT:
        return 'oD%d' % n
    if t == R_OUTPUT:
        return 'o%d' % n if p.major >= 3 else 'oT%d' % n
    if t == R_CONSTINT:
        return 'i%d' % n
    if t == R_COLOROUT:
        return 'oC%d' % n
    if t == R_DEPTHOUT:
        return 'oDepth'
    if t == R_SAMPLER:
        return 's%d' % n
    if t == R_CONSTBOOL:
        return 'b%d' % n
    if t == R_LOOP:
        return 'aL'
    if t == R_MISC:
        return 'vPos' if n == 0 else 'vFace'
    if t == R_PRED:
        return 'p0'
    return 'reg%d_%d' % (t, n)


def fnum(v):
    """A float as GLSL wants it: 1 would be an int literal, so give it a fraction."""
    s = '%.9g' % v
    if not any(c in s for c in '.eE'):
        s += '.0'
    return s


def dsrc(p, tok):
    s = dreg(p, tok)
    sw = swift(tok)
    if sw != 'xyzw':
        s += '.' + sw
    mod = (tok >> 24) & 0xf
    if mod:
        s = SRC_MOD.get(mod, 'mod%d ' % mod) + s
    return s


def dinsn(p, in_):
    op = in_.op
    name = OPNAME.get(op, 'op%d' % op)
    if op == 31:
        u = in_.extra[0]
        if regtype(in_.dst.tok) == R_SAMPLER:
            return 'dcl_%s %s' % (SAMP_TYPE.get((u >> 27) & 0xf, '?'), dreg(p, in_.dst.tok))
        usage = u & 0x1f
        index = (u >> 16) & 0xf
        return 'dcl_%s%d %s' % (USAGE_NAME.get(usage, 'usage%d' % usage), index,
                                dreg(p, in_.dst.tok))
    if op == 81:
        vals = [struct.unpack('<f', struct.pack('<I', w & 0xffffffff))[0] for w in in_.extra]
        return 'def %s, %s' % (dreg(p, in_.dst.tok), ', '.join(fnum(v) for v in vals))
    if op == 48:
        return 'defi %s, %s' % (dreg(p, in_.dst.tok), ', '.join(str(w) for w in in_.extra))
    if op == 47:
        return 'defb %s, %d' % (dreg(p, in_.dst.tok), in_.extra[0])
    parts = []
    if op == 65:
        parts.append(dreg(p, in_.dst.tok))
    elif in_.has_dst:
        d = dreg(p, in_.dst.tok)
        m = mask_of(in_.dst.tok)
        if op not in (25, 26) and m != 'xyzw':
            d += '.' + m
        parts.append(d)
    parts.extend(dsrc(p, s.tok) for s in in_.src)
    return '%s %s' % (name, ', '.join(parts)) if parts else name


# ---------------------------------------------------------------- GLSL

class Gen:
    """One shader's GLSL body. `lines` holds main()'s statements; the declarations are gathered
    by the caller because they depend on what the body turned out to use."""

    def __init__(self, p, tag):
        self.p = p
        self.tag = tag
        self.lines = []
        self.ind = 1
        self.loop = 0
        self.helpers = set()
        self.need_c_at = False       # a relative read in a program that also carries defs
        self.samplers = set()
        self.declared = set()        # vs_3_0 o# registers a dcl_ line named

    def w(self, s=''):
        self.lines.append(('    ' * self.ind + s) if s else '')

    def need(self, name):
        self.helpers.add(name)

    # -- a register as a vec4-valued GLSL expression, before swizzle and modifier
    def reg(self, tok, pr=None):
        p = self.p
        t = regtype(tok)
        n = tok & 0x7ff
        if t in (R_TEMP, R_TEMPF16):
            return 'r%d' % n
        if t == R_INPUT:
            if p.ps and p.major < 3 and n > 1:
                raise BakeError('%s: v%d is not a ps_2_0 input; only COLOR0 and COLOR1 are, '
                                'and they arrive through the dcl t# registers' % (self.tag, n))
            return 'v%d' % n
        if t == R_CONST:
            if n > (255 if not p.ps else 223):
                raise BakeError('%s: constant c%d is past the %d the runtime uploads'
                                % (self.tag, n, 256 if not p.ps else 224))
            base = n + (256 if p.ps else 0)
            if pr is not None and pr.has_rel:
                k = self.rel_index(pr.rel)
                if p.defc:
                    # the C writes a program's defs into the C[] it addresses, so a dynamic
                    # read has to see them too; d9v_c is that array
                    self.need_c_at = True
                    return 'd9v_c(%s + %d)' % (k, n)
                lo, hi = (256, 479) if p.ps else (0, 255)
                return 'd9c.c[clamp(%s + %d, %d, %d)]' % (k, base, lo, hi)
            if n in p.defc:
                return 'vec4(%s)' % ', '.join(fnum(struct.unpack('<f', struct.pack(
                    '<I', w & 0xffffffff))[0]) for w in p.defc[n])
            return 'd9c.c[%d]' % base
        if t == R_ADDR:
            if not p.ps:
                return 'a0f'
            if p.major >= 3:
                raise BakeError('%s: t%d is a ps_2_0 register; ps_3_0 declares v#' % (self.tag, n))
            return 't%d' % n
        if t == R_RASTOUT:
            if p.ps:
                raise BakeError('%s: a pixel shader cannot read %s' % (self.tag, dreg(p, tok)))
            return ('oPos', 'oFog', 'oPts')[n] if n < 3 else 'rast%d' % n
        if t == R_ATTROUT:
            if p.ps:
                raise BakeError('%s: a pixel shader cannot read oD%d' % (self.tag, n))
            return 'oD%d' % n
        if t == R_OUTPUT:
            return 'o%d' % n if p.major >= 3 else 'oT%d' % n
        if t == R_CONSTINT:
            if n in p.defi:
                return 'vec4(%s)' % self.ivec(n)
            limit = 31 if not p.ps else 15
            if n > limit:
                raise BakeError('%s: integer constant i%d is past the %d the runtime uploads'
                                % (self.tag, n, limit + 1))
            return 'vec4(d9c.i[%d])' % (n + (0 if not p.ps else 16))
        if t == R_COLOROUT:
            return 'oC%d' % n
        if t == R_DEPTHOUT:
            return 'oDepth'
        if t == R_SAMPLER:
            return 's%d' % n
        if t == R_CONSTBOOL:
            if n in p.defb:
                return 'vec4(%s)' % ('1.0' if p.defb[n] else '0.0')
            if n > 15:
                raise BakeError('%s: boolean constant b%d is past the 16 the runtime uploads'
                                % (self.tag, n))
            return 'vec4(float(d9c.b[%d].x != 0))' % (n + (0 if not p.ps else 16))
        if t == R_LOOP:
            return 'vec4(float(aL))'          # aL is an int, as in the C
        if t == R_MISC:
            return 'vPos' if n == 0 else 'vFace'
        if t == R_PRED:
            return 'p0'
        raise BakeError('%s: register type %d is not supported' % (self.tag, t))

    def rel_index(self, tok):
        if regtype(tok) == R_LOOP:
            self.p.uses_aL = True
            return 'aL'
        comp = (tok >> 16) & 3
        self.p.uses_a0 = True
        return 'a0.' + SW[comp]

    def src(self, pr):
        base = self.reg(pr.tok, pr)
        sw = swift(pr.tok)
        if re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*', base):
            e = base if sw == 'xyzw' else '%s.%s' % (base, sw)
        else:
            e = base if sw == 'xyzw' else '(%s).%s' % (base, sw)
        mod = (pr.tok >> 24) & 0xf
        if mod == 0:
            return e
        if mod == 1:
            return '(-%s)' % e
        if mod == 2:
            return '(%s - 0.5)' % e
        if mod == 3:
            return '(-(%s - 0.5))' % e
        if mod == 4:
            return '(2.0 * %s - 1.0)' % e
        if mod == 5:
            return '(-(2.0 * %s - 1.0))' % e
        if mod == 6:
            return '(1.0 - %s)' % e
        if mod == 7:
            return '(2.0 * %s)' % e
        if mod == 8:
            return '(-2.0 * %s)' % e
        if mod == 9:                                         # dz: divide by the register's z
            return '(%s / %s.zzzz)' % (e, self.reg(pr.tok))
        if mod == 10:                                        # dw
            return '(%s / %s.wwww)' % (e, self.reg(pr.tok))
        if mod == 11:
            return 'abs(%s)' % e
        if mod == 12:
            return '(-abs(%s))' % e
        if mod == 13:                                        # not: the 0/1 complement
            return '(1.0 - %s)' % e
        raise BakeError('%s: source modifier %d is not supported' % (self.tag, mod))

    def srcx(self, pr):
        return '(%s).x' % self.src(pr)

    # -- write `expr` (a vec4) to the destination, with mask, shift and saturate
    def store(self, in_, expr):
        dst = in_.dst.tok
        t = regtype(dst)
        n = dst & 0x7ff
        mask = mask_of(dst)
        shift = (dst >> 24) & 0xf
        scale = {1: 2.0, 2: 4.0, 3: 8.0, 0xF: 0.5, 0xE: 0.25, 0xD: 0.125}.get(shift)
        e = '(%s)' % expr
        if scale is not None:
            e = '(%s * %s)' % (fnum(scale), e)
        if (dst >> 20) & 1:
            e = 'clamp(%s, 0.0, 1.0)' % e
        if t == R_OUTPUT and self.p.major >= 3 and n not in self.declared:
            raise BakeError('%s: o%d is written but never declared (a vs_3_0 output needs a '
                            'dcl_<usage> line)' % (self.tag, n))
        if t == R_INPUT:
            raise BakeError('%s: writing to input register %s is not supported'
                            % (self.tag, dreg(self.p, dst)))
        if t == R_SAMPLER:
            raise BakeError('%s: writing to sampler s%d is not supported' % (self.tag, n))
        if in_.pred_on:
            neg = ((in_.pred.tok >> 24) & 0xf) == 13
            self.w('{ vec4 _v = %s; bvec4 _p = %s(p0.%s, vec4(0.0));'
                   % (e, 'equal' if neg else 'notEqual', swift(in_.pred.tok)))
            for c in SW:
                if c in mask:
                    self.w('  if (_p.%s) %s.%s = _v.%s;' % (c, self.target(t, n), c, c))
            self.w('}')
            return
        if t == R_RASTOUT and n != 0:
            self.w('%s.%s = %s.x;   /* %s is not carried to the pipeline yet */'
                   % (self.target(t, n), 'x', e, 'oFog' if n == 1 else 'oPts'))
            return
        if t == R_DEPTHOUT:
            self.w('oDepth = %s.x;' % e)
            return
        if t == R_ADDR and not self.p.ps:
            self.w('a0f.%s = %s.%s;' % (mask, e, mask))
            self.w('a0 = ivec4(%s(a0f));' % ('round' if in_.op == 46 else 'floor'))
            return
        if t == R_PRED:
            self.w('p0.%s = %s.%s;' % (mask, e, mask))
            return
        self.w('%s.%s = %s.%s;' % (self.target(t, n), mask, e, mask))

    def target(self, t, n):
        if t in (R_TEMP, R_TEMPF16):
            return 'r%d' % n
        if t == R_RASTOUT:
            return ('oPos', 'oFog', 'oPts')[n] if n < 3 else 'rast%d' % n
        if t == R_ATTROUT:
            return 'oD%d' % n
        if t == R_OUTPUT:
            return 'o%d' % n if self.p.major >= 3 else 'oT%d' % n
        if t == R_COLOROUT:
            return 'oC%d' % n
        if t == R_ADDR:
            return 'a0f' if not self.p.ps else 't%d' % n
        if t == R_DEPTHOUT:
            return 'oDepth'
        if t == R_PRED:
            return 'p0'
        raise BakeError('%s: cannot write to register type %d' % (self.tag, t))

    # -- a texture fetch: mode 0 plain, 1 projected, 2 bias, 3 lod, 4 gradients
    def sample(self, sn, co, mode, gx=None, gy=None):
        if sn > 7:
            raise BakeError('%s: sampler s%d is past the 8 the runtime binds' % (self.tag, sn))
        self.samplers.add(sn)
        stype = self.p.samp_type.get(sn, 2)
        if stype != 2:
            raise BakeError('%s: s%d is a %s sampler; only 2D samplers are supported'
                            % (self.tag, sn, SAMP_TYPE.get(stype, 'type %d' % stype)))
        uv = '(%s).xy / (%s).w' % (co, co) if mode == 1 else '(%s).xy' % co
        if mode == 4:
            return 'textureGrad(s%d, %s, (%s).xy, (%s).xy)' % (sn, uv, gx, gy)
        if mode == 3:
            return 'textureLod(s%d, %s, (%s).w)' % (sn, uv, co)
        if not self.p.ps:
            # a vertex shader has no derivatives: the implicit-LOD forms are fragment-only, and
            # D3D9 vs_3_0 only offers texldl here anyway
            return 'textureLod(s%d, %s, 0.0)' % (sn, uv)
        if mode == 2:
            return 'texture(s%d, %s, (%s).w)' % (sn, uv, co)
        return 'texture(s%d, %s)' % (sn, uv)

    # -- instructions
    def comment(self, k):
        self.w('// %04d: %s' % (self.p.ins[k].start, dinsn(self.p, self.p.ins[k])))

    def cmp(self, c):
        if c not in (1, 2, 3, 4, 5, 6):
            raise BakeError('%s: compare code %d is not one of the six a D3D9 instruction may '
                            'carry' % (self.tag, c))
        return {1: '>', 2: '==', 3: '>=', 4: '<', 5: '!=', 6: '<='}[c]

    def ivec(self, n):
        p = self.p
        if n in p.defi:
            return 'ivec4(%s)' % ', '.join(str(w - (1 << 32) if w >> 31 else w)
                                           for w in p.defi[n])
        limit = 31 if not p.ps else 15
        if n > limit:
            raise BakeError('%s: integer constant i%d is past the %d the runtime uploads'
                            % (self.tag, n, limit + 1))
        return 'd9c.i[%d]' % (n + (0 if not p.ps else 16))

    def insn(self, k, depth):
        p = self.p
        in_ = p.ins[k]
        op = in_.op
        S = in_.src
        if op in (0, 31, 81, 48, 47):
            return
        if op in SM1_TEXTURE_OPS:
            raise BakeError('%s: ps_1_x texture ops are not supported (%s)'
                            % (self.tag, SM1_TEXTURE_OPS[op]))
        self.comment(k)

        if op == 1:
            self.store(in_, self.src(S[0]))
        elif op == 2:
            self.store(in_, '%s + %s' % (self.src(S[0]), self.src(S[1])))
        elif op == 3:
            self.store(in_, '%s - %s' % (self.src(S[0]), self.src(S[1])))
        elif op == 4:
            self.store(in_, '%s * %s + %s' % (self.src(S[0]), self.src(S[1]), self.src(S[2])))
        elif op == 5:
            self.store(in_, '%s * %s' % (self.src(S[0]), self.src(S[1])))
        elif op == 6:
            self.need('rcp')
            self.store(in_, 'vec4(d3d_rcp(%s))' % self.srcx(S[0]))
        elif op == 7:
            self.need('rsq')
            self.store(in_, 'vec4(d3d_rsq(%s))' % self.srcx(S[0]))
        elif op == 8:
            self.store(in_, 'vec4(dot((%s).xyz, (%s).xyz))' % (self.src(S[0]), self.src(S[1])))
        elif op == 9:
            self.store(in_, 'vec4(dot(%s, %s))' % (self.src(S[0]), self.src(S[1])))
        elif op == 10:
            self.store(in_, 'min(%s, %s)' % (self.src(S[0]), self.src(S[1])))
        elif op == 11:
            self.store(in_, 'max(%s, %s)' % (self.src(S[0]), self.src(S[1])))
        elif op == 12:
            self.store(in_, 'mix(vec4(0.0), vec4(1.0), lessThan(%s, %s))'
                        % (self.src(S[0]), self.src(S[1])))
        elif op == 13:
            self.store(in_, 'mix(vec4(0.0), vec4(1.0), greaterThanEqual(%s, %s))'
                        % (self.src(S[0]), self.src(S[1])))
        elif op in (14, 78):
            self.store(in_, 'vec4(exp2(%s))' % self.srcx(S[0]))
        elif op in (15, 79):
            self.need('log')
            self.store(in_, 'vec4(d3d_log(%s))' % self.srcx(S[0]))
        elif op == 16:
            self.need('lit')
            self.store(in_, 'd3d_lit(%s)' % self.src(S[0]))
        elif op == 17:
            a, b = self.src(S[0]), self.src(S[1])
            self.store(in_, 'vec4(1.0, (%s).y * (%s).y, (%s).z, (%s).w)' % (a, b, a, b))
        elif op == 18:
            self.store(in_, 'mix(%s, %s, %s)' % (self.src(S[2]), self.src(S[1]), self.src(S[0])))
        elif op == 19:
            a = self.src(S[0])
            self.store(in_, '(%s - floor(%s))' % (a, a))
        elif op in (20, 21, 22, 23, 24):
            rows = 4 if op in (20, 22) else 3 if op in (21, 23) else 2
            dp4 = op in (20, 21)
            a = self.src(S[0])
            parts = []
            for r in range(rows):
                m = Param(S[1].tok)
                m.tok = (m.tok & ~0x7ff) | ((m.tok & 0x7ff) + r)
                m.has_rel = S[1].has_rel
                m.rel = S[1].rel
                b = self.src(m)
                parts.append('dot(%s, %s)' % (a, b) if dp4
                             else 'dot((%s).xyz, (%s).xyz)' % (a, b))
            parts += ['0.0'] * (4 - rows)
            self.store(in_, 'vec4(%s)' % ', '.join(parts))
        elif op in (25, 26):
            label = S[0].tok & 0x7ff
            at = p.labels.get(label)
            if at is None or depth > 8:
                raise BakeError('%s: call to missing label %d' % (self.tag, label))
            end = at + 1
            while end < len(p.ins) and p.ins[end].op != 30:
                end += 1
            if op == 26:
                self.w('if ((%s).x != 0.0) {' % self.src(S[1]))
            else:
                self.w('{')
            self.ind += 1
            self.w('do {')
            self.ind += 1
            self.body(at + 1, end, depth + 1)
            self.ind -= 1
            self.w('} while (false);')
            self.ind -= 1
            self.w('}')
        elif op == 27:
            iv = self.ivec(S[1].tok & 0x7ff)
            key = depth * 8 + self.loop
            self.w('{ int _lc%d = %s.x; aL = %s.y; for (int _li%d = 0; _li%d < min(_lc%d, 255); '
                   '_li%d++, aL += %s.z) {' % (key, iv, iv, key, key, key, key, iv))
            self.ind += 1
            self.loop += 1
        elif op == 38:
            iv = self.ivec(S[0].tok & 0x7ff)
            key = self.loop
            self.w('{ for (int _ri%d = 0; _ri%d < min(%s.x, 255); _ri%d++) {'
                   % (key, key, iv, key))
            self.ind += 1
            self.loop += 1
        elif op in (29, 39):
            self.loop -= 1
            self.ind -= 1
            self.w('} }')
        elif op == 28:
            if depth > 0:
                self.w('break;   /* ret */')
        elif op == 40:
            self.w('if ((%s).x != 0.0) {' % self.src(S[0]))
            self.ind += 1
        elif op == 41:
            self.w('if ((%s).x %s (%s).x) {' % (self.src(S[0]), self.cmp(in_.ctrl),
                                                self.src(S[1])))
            self.ind += 1
        elif op == 42:
            self.ind -= 1
            self.w('} else {')
            self.ind += 1
        elif op == 43:
            self.ind -= 1
            self.w('}')
        elif op == 44:
            self.w('break;')
        elif op == 45:
            self.w('if ((%s).x %s (%s).x) break;' % (self.src(S[0]), self.cmp(in_.ctrl),
                                                     self.src(S[1])))
        elif op == 96:
            self.w('if ((%s).x != 0.0) break;' % self.src(S[0]))
        elif op == 32:
            self.store(in_, 'vec4(pow(abs(%s), %s))' % (self.srcx(S[0]), self.srcx(S[1])))
        elif op == 33:
            self.store(in_, 'vec4(cross((%s).xyz, (%s).xyz), 0.0)'
                        % (self.src(S[0]), self.src(S[1])))
        elif op == 34:
            self.store(in_, 'sign(%s)' % self.src(S[0]))
        elif op == 35:
            self.store(in_, 'abs(%s)' % self.src(S[0]))
        elif op == 36:
            a = self.src(S[0])
            self.need('rsq')
            d = 'd3d_rsq(dot((%s).xyz, (%s).xyz))' % (a, a)
            self.store(in_, 'vec4((%s).xyz * %s, (%s).w * %s)' % (a, d, a, d))
        elif op == 37:
            a = self.srcx(S[0])
            self.store(in_, 'vec4(cos(%s), sin(%s), 0.0, 0.0)' % (a, a))
        elif op == 46:
            self.store(in_, self.src(S[0]))
        elif op == 88:                                       # cmp: src0 >= 0 ? src1 : src2
            self.store(in_, 'mix(%s, %s, greaterThanEqual(%s, vec4(0.0)))'
                        % (self.src(S[2]), self.src(S[1]), self.src(S[0])))
        elif op == 80:                                       # cnd: src0.a > 0.5 ? src1 : src2
            self.store(in_, 'mix(%s, %s, greaterThan(%s, vec4(0.5)))'
                        % (self.src(S[2]), self.src(S[1]), self.src(S[0])))
        elif op == 94:                                       # setp: the predicate flag
            fn = {'>': 'greaterThan', '==': 'equal', '>=': 'greaterThanEqual',
                  '<': 'lessThan', '!=': 'notEqual', '<=': 'lessThanEqual'}[self.cmp(in_.ctrl)]
            self.store(in_, 'mix(vec4(0.0), vec4(1.0), %s(%s, %s))'
                        % (fn, self.src(S[0]), self.src(S[1])))
        elif op == 90:
            self.store(in_, 'vec4(dot((%s).xy, (%s).xy) + %s)'
                        % (self.src(S[0]), self.src(S[1]), self.srcx(S[2])))
        elif op == 91:
            self.store(in_, 'dFdx(%s)' % self.src(S[0]))
        elif op == 92:
            self.store(in_, 'dFdy(%s)' % self.src(S[0]))
        elif op == 65:
            self.w('if (any(lessThan(%s, vec4(0.0)))) discard;'
                   % self.target(regtype(in_.dst.tok), in_.dst.tok & 0x7ff))
        elif op == 66:
            sn = S[1].tok & 0x7ff
            mode = 1 if in_.ctrl == 1 else 2 if in_.ctrl == 2 else 0
            e = self.sample(sn, self.src(S[0]), mode)
            sw = swift(S[1].tok)
            self.store(in_, e if sw == 'xyzw' else '(%s).%s' % (e, sw))
        elif op == 95:
            e = self.sample(S[1].tok & 0x7ff, self.src(S[0]), 3)
            sw = swift(S[1].tok)
            self.store(in_, e if sw == 'xyzw' else '(%s).%s' % (e, sw))
        elif op == 93:
            self.store(in_, self.sample(S[1].tok & 0x7ff, self.src(S[0]), 4,
                                        self.src(S[2]), self.src(S[3])))
        else:
            raise BakeError('%s: unsupported opcode %d (%s)'
                            % (self.tag, op, OPNAME.get(op, 'unknown')))

    def body(self, frm, to, depth):
        p = self.p
        k = frm
        while k < to:
            op = p.ins[k].op
            if op == 30 and depth == 0:              # subroutine bodies follow the main ret
                e = k + 1
                while e < to and p.ins[e].op != 30:
                    e += 1
                k = e
                continue
            if op in (28, 30) and depth == 0:
                break
            self.insn(k, depth)
            k += 1


def gather(g, head, body):
    """head: declaration lines; body: main()'s locals. Splice in the block and the helpers."""
    text = list(head)
    text.append(CONST_BLOCK)
    text.append('')
    for h in sorted(g.helpers):
        text.append(HELPERS[h])
    if g.helpers:
        text.append('')
    for i in sorted(g.samplers):
        text.append('layout(set = 0, binding = %d) uniform sampler2D s%d;' % (1 + i, i))
    if g.samplers:
        text.append('')
    if g.need_c_at:
        # a dynamic read has to see a def the same way the C's C[] does
        text.append('vec4 d9v_c(int n) {')
        for i in sorted(g.p.defc):
            text.append('    if (n == %d) return vec4(%s);   /* def c%d */'
                        % (i, ', '.join(fnum(struct.unpack('<f', struct.pack(
                            '<I', w & 0xffffffff))[0]) for w in g.p.defc[i]), i))
        text.append('    return d9c.c[clamp(%d + n, %d, %d)];'
                    % (256 if g.p.ps else 0, 256 if g.p.ps else 0, 479 if g.p.ps else 255))
        text.append('}')
        text.append('')
    text.append('void main() {')
    text.extend(body)
    text.extend(g.lines)
    return text


def gen_vs(p, tag):
    g = Gen(p, tag)
    head = ['#version 450',
            '// %s: baked from recorded bytecode by tools/d9v_bake.py - do not edit.'
            % ('vs_%d_%d' % (p.major, p.minor)),
            '']
    # ---- inputs: the location comes from the dcl usage, and nothing else is carried yet
    locs = {}
    for n in sorted(p.vin):
        usage, index = p.vin[n]
        decl = 'dcl_%s%d' % (USAGE_NAME.get(usage, 'usage%d' % usage), index)
        if usage == 0:
            ok, loc, why = index == 0, 0, 'only POSITION0'
        elif usage == 3:
            ok, loc, why = index == 0, 1, 'only NORMAL0'
        elif usage == 10:
            ok, loc, why = index == 0, 2, 'only COLOR0'
        elif usage == 5:
            ok, loc, why = index <= 7, 3 + index, 'TEXCOORD0..7 only'
        else:
            ok, loc, why = False, 0, 'not a vertex input the pipeline carries'
        if not ok:
            raise BakeError('%s: %s v%d is not supported (%s)' % (tag, decl, n, why))
        if loc in locs:
            raise BakeError('%s: %s v%d and %s both claim input location %d'
                            % (tag, decl, n, locs[loc], loc))
        locs[loc] = '%s v%d' % (decl, n)
        head.append('layout(location = %d) in vec4 v%d;   /* %s */' % (loc, n, decl))
    if p.vin:
        head.append('')

    # ---- outputs
    body = ['    vec4 ' + ', '.join('r%d = vec4(0.0)' % n for n in range(8)) + ';']
    for n in sorted(x for x in p.temps if x >= 8):
        body.append('    vec4 r%d = vec4(0.0);' % n)
    if p.uses_a0:
        body.append('    vec4 a0f = vec4(0.0); ivec4 a0 = ivec4(0);')
    if p.uses_aL:
        body.append('    int aL = 0;')
    if p.uses_p0:
        body.append('    vec4 p0 = vec4(0.0);')
    if p.misc:
        raise BakeError('%s: vPos/vFace are pixel shader inputs' % tag)

    outs = []                        # (target local, out declaration, location, comment)
    if p.major >= 3:
        for n in sorted(p.vout):
            usage, index = p.vout[n]
            decl = 'dcl_%s%d' % (USAGE_NAME.get(usage, 'usage%d' % usage), index)
            g.declared.add(n)
            if usage in (0, 9) and index == 0:
                outs.append((n, None, None, decl, 'pos'))
            elif usage == 5 and index <= 7:
                outs.append((n, 'out_texcoord%d' % index, index, decl, 'out'))
            elif usage == 10 and index <= 1:
                outs.append((n, 'out_color%d' % index, 8 + index, decl, 'out'))
            elif usage in (11, 4):
                outs.append((n, None, None, decl, 'drop'))
            else:
                raise BakeError('%s: %s o%d is not supported as a vertex output'
                                % (tag, decl, n))
    else:
        for n in sorted(x for (t, x) in p.written if t == R_OUTPUT):
            if n > 7:
                raise BakeError('%s: oT%d is not a vs_2_0 output' % (tag, n))
            outs.append((n, 'out_texcoord%d' % n, n, 'oT%d' % n, 'out'))
        for n in sorted(x for (t, x) in p.written if t == R_ATTROUT):
            if n > 1:
                raise BakeError('%s: oD%d is not a vs_2_0 output' % (tag, n))
            outs.append((n, 'out_color%d' % n, 8 + n, 'oD%d' % n, 'out'))
    pos = pos_n = None
    for (n, outname, loc, decl, kind) in outs:
        reg = ('o%d' % n) if p.major >= 3 else ('oT%d' % n if kind == 'out' and outname
                                                and outname.startswith('out_texcoord')
                                                else 'oD%d' % n)
        if kind == 'pos':
            pos, pos_n = reg, (R_OUTPUT, n)
            body.append('    vec4 %s = vec4(0.0);   /* %s */' % (reg, decl))
        elif kind == 'drop':
            body.append('    vec4 %s = vec4(0.0);   /* %s: the write is dropped, the pipeline '
                        'has no slot for it yet */' % (reg, decl))
        else:
            body.append('    vec4 %s = vec4(0.0);   /* %s */' % (reg, decl))
    if p.major < 3:
        if (R_RASTOUT, 0) in p.written:
            pos, pos_n = 'oPos', (R_RASTOUT, 0)
            body.insert(0, '    vec4 oPos = vec4(0.0);   /* oPos: the position */')
        for n in (1, 2):
            if (R_RASTOUT, n) in p.written:
                body.append('    vec4 %s = vec4(0.0);   /* not carried to the pipeline yet */'
                            % ('oFog' if n == 1 else 'oPts'))
    if pos is None:
        raise BakeError('%s: writes no position output (vs_2_0 needs oPos, vs_3_0 needs '
                        'dcl_position o# and a write to it)' % tag)

    g.body(0, len(p.ins), 0)
    if pos_n not in p.written:
        raise BakeError('%s: declares the position output but never writes it, so every vertex '
                        'would land at the origin' % tag)

    for (n, outname, loc, decl, kind) in outs:
        if kind == 'out':
            head.append('layout(location = %d) out vec4 %s;   /* %s */' % (loc, outname, decl))
    for (n, outname, loc, decl, kind) in outs:
        if kind == 'drop':
            head.append('// %s: the pipeline has no varying for it yet, the write is dropped'
                        % decl)
    head.append('')
    text = gather(g, head, body)
    for (n, outname, loc, decl, kind) in outs:
        if kind == 'out':
            reg = ('o%d' % n) if p.major >= 3 else (
                'oT%d' % n if outname.startswith('out_texcoord') else 'oD%d' % n)
            text.append('    %s = %s;' % (outname, reg))
    text.append('    gl_Position = vec4(%s.x, -%s.y, %s.z, %s.w);   '
                '/* D3D9 clip space is y up, Vulkan y down */' % (pos, pos, pos, pos))
    text.append('}')
    return '\n'.join(text) + '\n'


def gen_ps(p, tag):
    g = Gen(p, tag)
    head = ['#version 450',
            '// %s: baked from recorded bytecode by tools/d9v_bake.py - do not edit.'
            % ('ps_%d_%d' % (p.major, p.minor)),
            '']
    locs = {}
    for n in sorted(p.pin):
        usage, index = p.pin[n]
        if p.major >= 3:
            if usage == 5 and index <= 7:
                loc, decl = index, 'dcl_texcoord%d' % index
            elif usage == 10 and index <= 1:
                loc, decl = 8 + index, 'dcl_color%d' % index
            else:
                raise BakeError('%s: %s v%d is not supported as a pixel input'
                                % (tag, USAGE_NAME.get(usage, 'usage%d' % usage), n))
            if loc in locs:
                raise BakeError('%s: v%d and %s both claim input location %d'
                                % (tag, n, locs[loc], loc))
            locs[loc] = 'v%d' % n
            head.append('layout(location = %d) in vec4 v%d;   /* %s */' % (loc, n, decl))
    pre_extra = []
    if p.major < 3:
        for n in sorted(p.textures):
            if n > 7:
                raise BakeError('%s: texture register t%d is past the 8 the runtime binds'
                                % (tag, n))
            head.append('layout(location = %d) in vec4 t%d;   /* dcl t%d */' % (n, n, n))
        for n in sorted(k for k in p.pin if k < 2):
            head.append('layout(location = %d) in vec4 vin%d;   /* COLOR%d */' % (8 + n, n, n))
            pre_extra.append('    vec4 v%d = clamp(vin%d, 0.0, 1.0);   /* ps_2_0 clamps COLOR */'
                             % (n, n))
    if p.textures and p.major >= 3:
        raise BakeError('%s: t# texture registers are a ps_2_0 concept' % tag)
    ncol = max([1] + [c + 1 for c in p.colors_written])
    for n in sorted(p.colors_written):
        if n > 3:
            raise BakeError('%s: oC%d is past the 4 render targets' % (tag, n))
    for i in range(ncol):
        head.append('layout(location = %d) out vec4 out_color%d;' % (i, i))
    if p.depth_written:
        head.append('layout(depth_any) out float gl_FragDepth;')
    head.append('')

    body = []
    if p.uses_p0:
        body.append('    vec4 p0 = vec4(0.0);')
    if p.uses_a0:
        body.append('    vec4 a0f = vec4(0.0); ivec4 a0 = ivec4(0);')
    if p.uses_aL:
        body.append('    int aL = 0;')
    body.append('    vec4 ' + ', '.join('r%d = vec4(0.0)' % n for n in range(8)) + ';')
    for n in sorted(x for x in p.temps if x >= 8):
        body.append('    vec4 r%d = vec4(0.0);' % n)
    for i in range(4):
        body.append('    vec4 oC%d = vec4(0.0);' % i)
    if p.depth_written:
        body.append('    float oDepth = 0.0;')
    if 0 in p.misc:
        body.append('    vec4 vPos = vec4(gl_FragCoord.xy, 0.0, 0.0);')
    if 1 in p.misc:
        body.append('    vec4 vFace = vec4(gl_FrontFacing ? 1.0 : -1.0);')
    body.extend(pre_extra)
    g.body(0, len(p.ins), 0)
    text = gather(g, head, body)
    for i in range(ncol):
        text.append('    out_color%d = oC%d;' % (i, i))
    if p.depth_written:
        text.append('    gl_FragDepth = clamp(oDepth, 0.0, 1.0);')
    text.append('}')
    return '\n'.join(text) + '\n'


# ---------------------------------------------------------------- learn files

def fnv1a(words):
    h = FNV_OFFSET
    for w in words:
        for b in struct.pack('<I', w):
            h ^= b
            h = (h * FNV_PRIME) & M64
    return h


def read_learn(path, name):
    blob = open(path, 'rb').read()
    if len(blob) < 12:
        raise BakeError('%s: %d bytes is too short to be a learn record' % (path, len(blob)))
    magic, kind, n = struct.unpack('<III', blob[:12])
    if magic != MAGIC:
        raise BakeError('%s: magic %#010x is not %#010x (KB9D)' % (path, magic, MAGIC))
    if kind not in (0, 1):
        raise BakeError('%s: kind %d is neither 0 (vertex) nor 1 (pixel)' % (path, kind))
    if len(blob) != 12 + 4 * n:
        raise BakeError('%s: says %d words but holds %d bytes' % (path, n, len(blob)))
    words = list(struct.unpack('<%dI' % n, blob[12:])) if n else []
    stem = os.path.splitext(name)[0]
    if not re.fullmatch(r'[0-9a-fA-F]{16}', stem):
        raise BakeError('%s: file name is not the 16 hex digits of the bytecode hash' % path)
    h = fnv1a(words)
    if int(stem, 16) != h:
        raise BakeError('%s: the name says %s but the bytecode hashes to %016x'
                        % (path, stem.lower(), h))
    if not words:
        raise BakeError('%s: holds no bytecode' % path)
    ver = words[0]
    if (ver >> 16) not in (0xFFFF, 0xFFFE):
        raise BakeError('%s: bad version token %#010x' % (path, ver))
    ps = (ver >> 16) == 0xFFFF
    if ps != bool(kind):
        raise BakeError('%s: recorded as a %s shader but its version token says %s'
                        % (path, 'pixel' if kind else 'vertex', 'pixel' if ps else 'vertex'))
    return h, kind, words


def translate(words, tag):
    p = scan(parse(words, tag), tag)
    return (gen_ps if p.ps else gen_vs)(p, tag)


def compile_glsl(text, stage, tag):
    exe = GLSLANG if os.path.exists(GLSLANG) else (shutil.which('glslangValidator') or '')
    if not exe:
        raise BakeError('%s: glslangValidator is not installed (looked at %s and PATH)'
                        % (tag, GLSLANG))
    td = tempfile.mkdtemp(prefix='d9v_bake_')
    src = os.path.join(td, '%s.glsl' % stage)
    spv = os.path.join(td, 'out.spv')
    open(src, 'w').write(text)
    r = subprocess.run([exe, '-V', '--target-env', 'vulkan1.3', '-S', stage, '-o', spv, src],
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise BakeError('%s: glslangValidator refused the generated GLSL\n      glsl: %s\n%s'
                        % (tag, src, r.stdout + r.stderr))
    val = SPIRV_VAL if os.path.exists(SPIRV_VAL) else (shutil.which('spirv-val') or '')
    if not val:
        raise BakeError('%s: spirv-val is not installed (looked at %s and PATH)'
                        % (tag, SPIRV_VAL))
    v = subprocess.run([val, spv], capture_output=True, text=True)
    if v.returncode != 0:
        raise BakeError('%s: spirv-val refused the module\n      spv: %s\n      glsl: %s\n%s'
                        % (tag, spv, src, v.stdout + v.stderr))
    data = open(spv, 'rb').read()
    shutil.rmtree(td, ignore_errors=True)
    return data


def bake(dirpath, allow_empty=False):
    if not os.path.isdir(dirpath):
        raise BakeError('%s is not a directory' % dirpath)
    names = sorted(f for f in os.listdir(dirpath) if f.endswith('.bin'))
    if not names:
        if not allow_empty:
            raise BakeError('%s holds no recorded shaders (*.bin): a learn run that recorded '
                            'nothing would bake an empty table and every shader would trace as '
                            'not implemented. Pass --allow-empty if that is what you mean.'
                            % dirpath)
        return []
    rows = []
    for name in names:
        h, kind, words = read_learn(os.path.join(dirpath, name), name)
        ver = words[0]
        what = '%s_%d_%d' % ('ps' if kind else 'vs', (ver >> 8) & 0xff, ver & 0xff)
        tag = '0x%016x %s' % (h, what)
        glsl = translate(words, tag)
        data = compile_glsl(glsl, 'frag' if kind else 'vert', tag)
        rows.append((h, kind, what, len(words), list(struct.unpack('<%dI' % (len(data) // 4),
                                                                   data))))
    rows.sort(key=lambda r: r[0])
    return rows


def render(dirpath, allow_empty=False):
    rows = bake(dirpath, allow_empty)
    out = ['/* generated by tools/d9v_bake.py - do not edit: the learn run records the bytecode, '
           'the build converts it */',
           '#pragma once', '']
    if not rows:
        out.append('static const d9v_baked d9v_bakes[1] = {{0,0,0,0,0}};')
        out.append('static const unsigned d9v_nbakes = 0;')
        return '\n'.join(out) + '\n', rows
    for h, kind, what, nwords, spv in rows:
        out.append('static const uint32_t bake_%016x[] = {   /* %d words of SPIR-V, %s, from %d '
                   'bytecode words */' % (h, len(spv), what, nwords))
        for i in range(0, len(spv), 6):
            out.append('    ' + ', '.join('0x%08x' % w for w in spv[i:i + 6]) + ',')
        out.append('};')
        out.append('')
    out.append('static const d9v_baked d9v_bakes[] = {')
    for h, kind, what, nwords, spv in rows:
        out.append('    { 0x%016xULL, bake_%016x, %d, %d, "%s" },'
                   % (h, h, len(spv), kind, what))
    out.append('};')
    out.append('static const unsigned d9v_nbakes = sizeof(d9v_bakes) / sizeof(d9v_bakes[0]);')
    return '\n'.join(out) + '\n', rows


def main(argv):
    args = argv[1:]
    if not args or args[0] in ('-h', '--help'):
        print(__doc__)
        return 2
    check = '--check' in args
    allow_empty = '--allow-empty' in args
    out = None
    dirp = None
    i = 0
    while i < len(args):
        a = args[i]
        if a == '-o':
            if i + 1 >= len(args):
                print('FAIL  -o needs a path')
                return 2
            out = args[i + 1]
            i += 2
            continue
        if not a.startswith('-') and dirp is None:
            dirp = a
        i += 1
    if dirp is None or out is None:
        print('usage: python3 -I tools/d9v_bake.py <learn-dir> -o w64/linux/d9v_bake.inc '
              '[--check]')
        return 2
    try:
        text, rows = render(dirp, allow_empty)
    except BakeError as e:
        print('FAIL  %s' % e)
        return 1
    if check:
        try:
            cur = open(out).read()
        except OSError:
            cur = None
        if cur != text:
            print('FAIL  %s is stale: run python3 -I tools/d9v_bake.py %s -o %s'
                  % (out, dirp, out))
            return 1
        print('ok    %s is current (%d shaders)' % (out, len(rows)))
        return 0
    with open(out, 'w') as f:
        f.write(text)
    for h, kind, what, nwords, spv in rows:
        print('ok    %016x %s %s %d words -> %d bytes spv'
              % (h, 'ps' if kind else 'vs', what.split('_', 1)[1], nwords, 4 * len(spv)))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
