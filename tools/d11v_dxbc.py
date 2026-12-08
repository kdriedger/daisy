#!/usr/bin/env python3
"""Read, assemble and bake DXBC (shader model 4/5) blobs for the D3D11 stack.

    python3 -I tools/d11v_dxbc.py --corpus FILE            # scan for containers, report
    python3 -I tools/d11v_dxbc.py --disasm FILE            # SM4-style text for eyeballing
    python3 -I tools/d11v_dxbc.py --asm IN.asm -o OUT.dxbc # assemble the documented subset
    python3 -I tools/d11v_dxbc.py --bake w64/shaders/d3d11 -o w64/linux/d11v_spv.inc [--check]

The phase-5 rule of this project is that nothing is compiled or translated while a program
runs: a shader reaches the device as SPIR-V that a build-time tool produced, and the runtime
only looks a blob up by hash in w64/linux/d11v_spv.inc.  This is the D3D11 half of that rule,
the D3D9 half being tools/d9v_bake.py.  Both use FNV-1a 64 over every byte of the recorded
bytecode so a table row cannot survive an edit to its blob.

Everything here is python3 stdlib.  glslangValidator and spirv-val are only needed by --bake,
which is a build step; the .inc is checked in so a build without them still works.

Token layouts follow d3d11TokenizedProgramFormat.hpp (tpf.hpp in the D3D11 SDK); the comments
below name the header field a mask came from.  No network, no compiler at run time.
"""
import hashlib
import os
import re
import struct
import subprocess
import sys
import tempfile

# FNV-1a 64, same convention as tools/d9v_bake.py: xor a byte, multiply, mask.
FNV_OFFSET = 0xcbf29ce484222325
FNV_PRIME = 0x100000001b3
M64 = 0xffffffffffffffff

# D3D10_SB_OPCODE_TYPE from tpf.hpp, in enum order.  The enum starts at ADD = 0 and every
# entry steps by one, so the index in this tuple is the opcode number the hardware reads.
OPCODES = (
    'ADD', 'AND', 'BREAK', 'BREAKC', 'CALL', 'CALLC', 'CASE', 'CONTINUE', 'CONTINUEC', 'CUT',
    'DEFAULT', 'DERIV_RTX', 'DERIV_RTY', 'DISCARD', 'DIV', 'DP2', 'DP3', 'DP4', 'ELSE', 'EMIT',
    'EMITTHENCUT', 'ENDIF', 'ENDLOOP', 'ENDSWITCH', 'EQ', 'EXP', 'FRC', 'FTOI', 'FTOU', 'GE',
    'IADD', 'IF', 'IEQ', 'IGE', 'ILT', 'IMAD', 'IMAX', 'IMIN', 'IMUL', 'INE', 'INEG', 'ISHL',
    'ISHR', 'ITOF', 'LABEL', 'LD', 'LD_MS', 'LOG', 'LOOP', 'LT', 'MAD', 'MIN', 'MAX',
    'CUSTOMDATA', 'MOV', 'MOVC', 'MUL', 'NE', 'NOP', 'NOT', 'OR', 'RESINFO', 'RET', 'RETC',
    'ROUND_NE', 'ROUND_NI', 'ROUND_PI', 'ROUND_Z', 'RSQ', 'SAMPLE', 'SAMPLE_C', 'SAMPLE_C_LZ',
    'SAMPLE_L', 'SAMPLE_D', 'SAMPLE_B', 'SQRT', 'SWITCH', 'SINCOS', 'UDIV', 'ULT', 'UGE',
    'UMUL', 'UMAD', 'UMAX', 'UMIN', 'USHR', 'UTOF', 'XOR', 'DCL_RESOURCE',
    'DCL_CONSTANT_BUFFER', 'DCL_SAMPLER', 'DCL_INDEX_RANGE',
    'DCL_GS_OUTPUT_PRIMITIVE_TOPOLOGY', 'DCL_GS_INPUT_PRIMITIVE',
    'DCL_MAX_OUTPUT_VERTEX_COUNT', 'DCL_INPUT', 'DCL_INPUT_SGV', 'DCL_INPUT_SIV',
    'DCL_INPUT_PS', 'DCL_INPUT_PS_SGV', 'DCL_INPUT_PS_SIV', 'DCL_OUTPUT', 'DCL_OUTPUT_SGV',
    'DCL_OUTPUT_SIV', 'DCL_TEMPS', 'DCL_INDEXABLE_TEMP', 'DCL_GLOBAL_FLAGS', 'RESERVED0',
    'LOD', 'GATHER4', 'SAMPLE_POS', 'SAMPLE_INFO', 'RESERVED1', 'HS_DECLS',
    'HS_CONTROL_POINT_PHASE', 'HS_FORK_PHASE', 'HS_JOIN_PHASE', 'EMIT_STREAM', 'CUT_STREAM',
    'EMITTHENCUT_STREAM', 'INTERFACE_CALL', 'BUFINFO', 'DERIV_RTX_COARSE', 'DERIV_RTX_FINE',
    'DERIV_RTY_COARSE', 'DERIV_RTY_FINE', 'GATHER4_C', 'GATHER4_PO', 'GATHER4_PO_C', 'RCP',
    'F32TOF16', 'F16TOF32', 'UADDC', 'USUBB', 'COUNTBITS', 'FIRSTBIT_HI', 'FIRSTBIT_LO',
    'FIRSTBIT_SHI', 'UBFE', 'IBFE', 'BFI', 'BFREV', 'SWAPC', 'DCL_STREAM', 'DCL_FUNCTION_BODY',
    'DCL_FUNCTION_TABLE', 'DCL_INTERFACE', 'DCL_INPUT_CONTROL_POINT_COUNT',
    'DCL_OUTPUT_CONTROL_POINT_COUNT', 'DCL_TESS_DOMAIN', 'DCL_TESS_PARTITIONING',
    'DCL_TESS_OUTPUT_PRIMITIVE', 'DCL_HS_MAX_TESSFACTOR', 'DCL_HS_FORK_PHASE_INSTANCE_COUNT',
    'DCL_HS_JOIN_PHASE_INSTANCE_COUNT', 'DCL_THREAD_GROUP', 'DCL_UNORDERED_ACCESS_VIEW_TYPED',
    'DCL_UNORDERED_ACCESS_VIEW_RAW', 'DCL_UNORDERED_ACCESS_VIEW_STRUCTURED',
    'DCL_THREAD_GROUP_SHARED_MEMORY_RAW', 'DCL_THREAD_GROUP_SHARED_MEMORY_STRUCTURED',
    'DCL_RESOURCE_RAW', 'DCL_RESOURCE_STRUCTURED', 'LD_UAV_TYPED', 'STORE_UAV_TYPED', 'LD_RAW',
    'STORE_RAW', 'LD_STRUCTURED', 'STORE_STRUCTURED', 'ATOMIC_AND', 'ATOMIC_OR', 'ATOMIC_XOR',
    'ATOMIC_CMP_STORE', 'ATOMIC_IADD', 'ATOMIC_IMAX', 'ATOMIC_IMIN', 'ATOMIC_UMAX',
    'ATOMIC_UMIN', 'IMM_ATOMIC_ALLOC', 'IMM_ATOMIC_CONSUME', 'IMM_ATOMIC_IADD',
    'IMM_ATOMIC_AND', 'IMM_ATOMIC_OR', 'IMM_ATOMIC_XOR', 'IMM_ATOMIC_EXCH',
    'IMM_ATOMIC_CMP_EXCH', 'IMM_ATOMIC_IMAX', 'IMM_ATOMIC_IMIN', 'IMM_ATOMIC_UMAX',
    'IMM_ATOMIC_UMIN', 'SYNC', 'DADD', 'DMAX', 'DMIN', 'DMUL', 'DEQ', 'DGE', 'DLT', 'DNE',
    'DMOV', 'DMOVC', 'DTOF', 'FTOD', 'EVAL_SNAPPED', 'EVAL_SAMPLE_INDEX', 'EVAL_CENTROID',
    'DCL_GS_INSTANCE_COUNT', 'ABORT', 'DEBUG_BREAK', 'RESERVED0', 'DDIV', 'DFMA', 'DRCP',
    'MSAD', 'DTOI', 'DTOU', 'ITOD', 'UTOD', 'RESERVED0', 'GATHER4_FEEDBACK',
    'GATHER4_C_FEEDBACK', 'GATHER4_PO_FEEDBACK', 'GATHER4_PO_C_FEEDBACK', 'LD_FEEDBACK',
    'LD_MS_FEEDBACK', 'LD_UAV_TYPED_FEEDBACK', 'LD_RAW_FEEDBACK', 'LD_STRUCTURED_FEEDBACK',
    'SAMPLE_L_FEEDBACK', 'SAMPLE_C_LZ_FEEDBACK', 'SAMPLE_CLAMP_FEEDBACK',
    'SAMPLE_B_CLAMP_FEEDBACK', 'SAMPLE_D_CLAMP_FEEDBACK', 'SAMPLE_C_CLAMP_FEEDBACK',
    'CHECK_ACCESS_FULLY_MAPPED', 'RESERVED0',
)
OPNUM = {n: i for i, n in enumerate(OPCODES)}
# A wrong table would silently misname every instruction, so check the anchors the spec of
# this tool was written against (tpf.hpp: ADD first, MOV, RET, DCL_*, DCL_TEMPS, DCL_GLOBAL).
for _n, _v in (('ADD', 0), ('MOV', 54), ('RET', 62), ('DCL_RESOURCE', 88), ('DCL_INPUT', 95),
               ('DCL_INPUT_PS', 98), ('DCL_INPUT_PS_SIV', 100), ('DCL_OUTPUT', 101),
               ('DCL_OUTPUT_SIV', 103), ('DCL_TEMPS', 104), ('DCL_GLOBAL_FLAGS', 106)):
    if OPNUM.get(_n) != _v:
        raise SystemExit('d11v_dxbc: opcode table is wrong at %s (got %r, header says %d)'
                         % (_n, OPNUM.get(_n), _v))

# D3D10_SB_OPERAND_TYPE, from tpf.hpp.  Only entries this tool names or encodes appear;
# anything else decodes as its number, which the disassembler prints as op<kind>.
OPERAND_TYPES = {
    0: 'temp', 1: 'input', 2: 'output', 3: 'indexable_temp', 4: 'immediate32',
    5: 'immediate64', 6: 'sampler', 7: 'resource', 8: 'constant_buffer',
    9: 'immediate_constant_buffer', 10: 'label', 11: 'input_primitive_id',
    12: 'output_depth', 13: 'null', 14: 'rasterizer', 15: 'output_coverage_mask',
    16: 'stream', 17: 'function_body', 18: 'function_table', 19: 'interface',
    20: 'function_input', 21: 'function_output', 22: 'output_control_point_id',
    23: 'input_fork_instance_id', 24: 'input_join_instance_id', 25: 'input_control_point',
    26: 'output_control_point', 27: 'input_patch_constant', 28: 'input_domain_point',
    29: 'this_pointer', 30: 'unordered_access_view', 31: 'thread_group_shared_memory',
    32: 'input_thread_id', 33: 'input_thread_group_id', 34: 'input_thread_id_in_group',
    35: 'input_coverage_mask', 36: 'input_thread_id_in_group_flattened',
    37: 'input_gs_instance_id', 38: 'output_depth_greater_equal',
    39: 'output_depth_less_equal', 40: 'cycle_counter',
}
# Register prefix fxc prints for each operand type; bits [19:12] of OperandToken0.
REG_PREFIX = {0: 'r', 1: 'v', 2: 'o', 3: 'x', 6: 's', 7: 't', 8: 'cb', 13: 'null',
              30: 'u', 31: 'g'}

# DCL* opcodes have custom operand layouts (tpf.hpp, "Declaration Statements"), so the generic
# operand walk does not apply.  Value is (standard operands, trailing plain DWORDs).
DCL_LAYOUT = {
    OPNUM['DCL_RESOURCE']: (1, 1),                     # t# operand + ResourceReturnTypeToken
    OPNUM['DCL_CONSTANT_BUFFER']: (1, 0),              # cb#[size], size in the operand index
    OPNUM['DCL_SAMPLER']: (1, 0),
    OPNUM['DCL_INDEX_RANGE']: (1, 1),
    OPNUM['DCL_GS_OUTPUT_PRIMITIVE_TOPOLOGY']: (0, 0),
    OPNUM['DCL_GS_INPUT_PRIMITIVE']: (0, 0),
    OPNUM['DCL_MAX_OUTPUT_VERTEX_COUNT']: (0, 0),
    OPNUM['DCL_INPUT']: (1, 0),
    OPNUM['DCL_INPUT_SGV']: (1, 1),                    # operand + NameToken
    OPNUM['DCL_INPUT_SIV']: (1, 1),
    OPNUM['DCL_INPUT_PS']: (1, 0),                     # interpolation mode is in the opcode
    OPNUM['DCL_INPUT_PS_SGV']: (1, 1),
    OPNUM['DCL_INPUT_PS_SIV']: (1, 1),
    OPNUM['DCL_OUTPUT']: (1, 0),
    OPNUM['DCL_OUTPUT_SGV']: (1, 1),
    OPNUM['DCL_OUTPUT_SIV']: (1, 1),
    OPNUM['DCL_TEMPS']: (0, 1),                        # count as a plain DWORD
    OPNUM['DCL_INDEXABLE_TEMP']: (0, 3),               # register, registers, components
    OPNUM['DCL_GLOBAL_FLAGS']: (0, 0),                 # flags live in the opcode token
    OPNUM['DCL_STREAM']: (1, 0),
    OPNUM['DCL_FUNCTION_BODY']: (0, 1),                # body identifier
    OPNUM['DCL_FUNCTION_TABLE']: (0, 1),               # table identifier
    OPNUM['DCL_INPUT_CONTROL_POINT_COUNT']: (0, 0),
    OPNUM['DCL_OUTPUT_CONTROL_POINT_COUNT']: (0, 0),
    OPNUM['DCL_TESS_DOMAIN']: (0, 0),
    OPNUM['DCL_TESS_PARTITIONING']: (0, 0),
    OPNUM['DCL_TESS_OUTPUT_PRIMITIVE']: (0, 0),
    OPNUM['DCL_HS_MAX_TESSFACTOR']: (0, 1),            # float32
    OPNUM['DCL_HS_FORK_PHASE_INSTANCE_COUNT']: (0, 1),
    OPNUM['DCL_HS_JOIN_PHASE_INSTANCE_COUNT']: (0, 1),
    OPNUM['DCL_THREAD_GROUP']: (0, 3),                 # x, y, z
    OPNUM['DCL_UNORDERED_ACCESS_VIEW_TYPED']: (1, 1),  # u# operand + return type token
    OPNUM['DCL_UNORDERED_ACCESS_VIEW_RAW']: (1, 0),
    OPNUM['DCL_UNORDERED_ACCESS_VIEW_STRUCTURED']: (1, 1),   # u# operand + byte stride
    OPNUM['DCL_THREAD_GROUP_SHARED_MEMORY_RAW']: (1, 1),     # g# operand + element count
    OPNUM['DCL_THREAD_GROUP_SHARED_MEMORY_STRUCTURED']: (1, 2),  # g#, stride, count
    OPNUM['DCL_RESOURCE_RAW']: (1, 0),
    OPNUM['DCL_RESOURCE_STRUCTURED']: (1, 1),          # t# operand + byte stride
    OPNUM['DCL_GS_INSTANCE_COUNT']: (0, 1),
}

# D3D10_SB_NAME / D3D10_SB_SYSTEM_VALUE (tpf.hpp).  Only the values this tool translates.
SV_POSITION = 1
SV_NAMES = {0: '', 1: 'position', 2: 'clip_distance', 3: 'cull_distance',
            4: 'render_target_array_index', 5: 'viewport_array_index', 6: 'vertex_id',
            7: 'primitive_id', 8: 'instance_id', 9: 'is_front_face', 10: 'sample_index'}

# D3D10_SB_INTERPOLATION_MODE, bits [14:11] of a DCL_INPUT_PS opcode token.
INTERP_NAMES = {0: '', 1: 'constant', 2: 'linear', 3: 'linear_centroid',
                4: 'linear_noperspective', 5: 'linear_noperspective_centroid',
                6: 'linear_sample', 7: 'linear_noperspective_sample'}
INTERP_BITS = {v: k for k, v in INTERP_NAMES.items()}

# D3D10_SB_RESOURCE_DIMENSION, bits [15:11] of DCL_RESOURCE's opcode token.
RES_DIM_NAMES = {0: 'unknown', 1: 'buffer', 2: 'texture1d', 3: 'texture2d', 4: 'texture2dms',
                 5: 'texture3d', 6: 'texturecube', 7: 'texture1darray', 8: 'texture2darray',
                 9: 'texture2dmsarray', 10: 'texturecubearray'}
RES_DIM_NUM = {v: k for k, v in RES_DIM_NAMES.items()}

# D3D10_SB_COMPONENT_MASK bits 0..3: x=1, y=2, z=4, w=8.
MASK_X, MASK_Y, MASK_Z, MASK_W = 0x1, 0x2, 0x4, 0x8
MASK_ALL = 0xf
COMP = 'xyzw'

# D3D10_SB_REGISTER_COMPONENT_TYPE (tpf.hpp, D3D10_SB_REGISTER_COMPONENT_TYPE).
CT_FLOAT32 = 3

# OperandToken0 fields (tpf.hpp).
OT_TYPE_SHIFT = 12
OT_TYPE_MASK = 0x000ff000
OT_DIM_SHIFT = 20
OT_DIM_MASK = 0x00300000
OT_NUMCOMP_MASK = 0x00000003
OT_SEL_MODE_SHIFT = 2
OT_SEL_MODE_MASK = 0x0000000c
OT_EXTENDED = 0x80000000
# OpcodeToken0 fields.
OP_LENGTH_SHIFT = 24
OP_LENGTH_MASK = 0x7f000000
OP_OPCODE_MASK = 0x000007ff
OP_SATURATE = 0x00002000          # D3D10_SB_INSTRUCTION_SATURATE_MASK
OP_EXTLEN_MASK = 0x0000007f       # [06:00] of an extended opcode token

# D3D10_SB_TOKENIZED_PROGRAM_TYPE, bits [31:16] of the version token.
PROGRAM_TYPES = {0: 'ps', 1: 'vs', 2: 'gs', 3: 'hs', 4: 'ds', 5: 'cs'}

# Chunk tags a DXBC container may hold; used only to keep the container scan honest about
# what it is looking at, not to decide what to parse.
DXBC_MAGIC = b'DXBC'


class DxbcError(Exception):
    """A blob or an input file that does not hold together.  The message is the report."""


def rd32(buf, off):
    return struct.unpack_from('<I', buf, off)[0]


def as_float(word):
    return struct.unpack('<f', struct.pack('<I', word))[0]


def to_float_word(value):
    return struct.unpack('<I', struct.pack('<f', value))[0]


def fnv1a64(data):
    h = FNV_OFFSET
    for byte in data:
        h = ((h ^ byte) * FNV_PRIME) & M64
    return h


# ---------------------------------------------------------------------------------------
# Containers
#
# Header: 'DXBC', 16-byte checksum, one reserved DWORD, total size, chunk count, then one
# offset per chunk.  The checksum is a variant of MD5 that only the Windows runtime ever
# looked at; nothing here verifies it and the assembler writes a plain MD5 to keep the bytes
# deterministic.
# ---------------------------------------------------------------------------------------

def iter_containers(data):
    """Yield (offset, chunks) for each DXBC container in data.

    chunks is a list of (tag, payload_offset, size).  A candidate whose header claims to be a
    container but whose chunk table does not hold together raises DxbcError with its offset:
    the scan is a gate, not a best effort.
    """
    pos = 0
    while True:
        pos = data.find(DXBC_MAGIC, pos)
        if pos < 0:
            return
        start = pos
        pos += 4
        if start + 32 > len(data):
            continue
        total = rd32(data, start + 24)
        count = rd32(data, start + 28)
        # Sizes that a real container cannot have mean these four bytes are just text inside
        # some other structure; that is not an error, it is the next candidate's turn.
        if total < 32 or count < 1 or count > 64 or 32 + 4 * count > total:
            continue
        if start + total > len(data):
            continue
        table_end = 32 + 4 * count
        tags = []
        for k in range(count):
            off = rd32(data, start + 32 + 4 * k)
            if off < table_end or off + 8 > total:
                raise DxbcError('chunk %d offset 0x%x is outside a 0x%x-byte container at 0x%x'
                                % (k, off, total, start))
            tag = data[start + off:start + off + 4]
            size = rd32(data, start + off + 4)
            if not all(0x20 <= c < 0x7f for c in tag):
                raise DxbcError('chunk %d at 0x%x has tag %r, which is not four printable '
                                'characters' % (k, start + off, tag))
            if off + 8 + size > total:
                raise DxbcError('chunk %s at 0x%x claims 0x%x bytes, past the end of its '
                                '0x%x-byte container' % (tag.decode('latin-1'), start + off,
                                                        size, total))
            tags.append((tag, start + off + 8, size))
        yield start, tags
        # Do not skip to the end of this container: shader libraries and D2D's cached bundles
        # hold whole DXBC containers inside their chunks, and those are programs too.
        pos = start + 4


# ---------------------------------------------------------------------------------------
# Operands and instructions
# ---------------------------------------------------------------------------------------

class Operand:
    """One decoded operand: register file, component selection, indices, immediate value."""

    __slots__ = ('kind', 'mode', 'comps', 'idx', 'imm', 'mod', 'relative')

    def __init__(self, kind, mode, comps, idx, imm, mod, relative):
        self.kind = kind
        self.mode = mode          # 0 = mask, 1 = swizzle, 2 = select one component
        self.comps = comps        # letters; mask mode keeps the set ones, swizzle has four
        self.idx = idx            # one entry per index dimension
        self.imm = imm            # four floats, or None
        self.mod = mod            # '', '-', 'abs', '-abs'
        self.relative = relative  # a relative index operand was folded away

    def mask(self):
        m = 0
        for c in self.comps:
            m |= 1 << COMP.index(c)
        return m


class Instruction:

    __slots__ = ('opcode', 'name', 'sat', 'ctrl', 'ops', 'index')

    def __init__(self, opcode, ops, sat, ctrl, index):
        self.opcode = opcode
        self.name = OPCODES[opcode] if opcode < len(OPCODES) else 'op%d' % opcode
        self.sat = sat
        self.ctrl = ctrl          # opcode-specific control bits [23:11] of the opcode token
        self.ops = ops
        self.index = index        # token offset inside the program, for error messages


class Program:

    __slots__ = ('version', 'length', 'ptype', 'major', 'minor', 'instrs', 'immcb')

    def __init__(self, version, length, ptype, major, minor, instrs, immcb):
        self.version = version
        self.length = length
        self.ptype = ptype
        self.major = major
        self.minor = minor
        self.instrs = instrs
        self.immcb = immcb        # list of float quadruples from CUSTOMDATA DCL_IMMEDIATE_CB

    def stage(self):
        return PROGRAM_TYPES.get(self.ptype, 'p%d' % self.ptype)

    def tag(self):
        return '%s_%d_%d' % (self.stage(), self.major, self.minor)


def read_operand(toks, i, end):
    """Decode one operand starting at toks[i]; returns (operand, next_index)."""
    if i >= end:
        raise DxbcError('operand expected but the instruction ended at token %d' % i)
    t0 = toks[i]
    i += 1
    kind = (t0 & OT_TYPE_MASK) >> OT_TYPE_SHIFT
    if kind > 40:                                   # last entry of D3D10_SB_OPERAND_TYPE
        raise DxbcError('operand token 0x%08x names register file %d, past the end of the '
                        'header enum' % (t0, kind))
    ndim = (t0 & OT_DIM_MASK) >> OT_DIM_SHIFT
    ncomp = t0 & OT_NUMCOMP_MASK
    mode = (t0 & OT_SEL_MODE_MASK) >> OT_SEL_MODE_SHIFT
    if mode == 0:
        comps = [c for c in COMP if t0 & (0x10 << COMP.index(c))]     # [07:04] mask
    elif mode == 1:
        comps = [COMP[(t0 >> (4 + 2 * k)) & 3] for k in range(4)]     # [11:04] swizzle
    else:
        comps = [COMP[(t0 >> 4) & 3]]                                 # [05:04] select one

    mod = ''
    if t0 & OT_EXTENDED:
        if i >= end:
            raise DxbcError('extended operand token missing at token %d' % i)
        t1 = toks[i]
        i += 1
        mod = ('', '-', 'abs', '-abs')[(t1 >> 6) & 3]                 # [07:06] modifier

    idx = []
    relative = False
    for d in range(ndim):
        rep = (t0 >> (22 + 3 * d)) & 3
        if rep == 0:                                                  # immediate32
            idx.append(toks[i])
            i += 1
        elif rep == 1:                                                # immediate64
            idx.append(toks[i] | (toks[i + 1] << 32))
            i += 2
        elif rep == 2:                                                # relative
            _, i = read_operand(toks, i, end)
            idx.append(0)
            relative = True
        else:                                                         # immediate + relative
            idx.append(toks[i])
            i += 1
            _, i = read_operand(toks, i, end)
            relative = True
        if i > end:
            raise DxbcError('operand index runs past the instruction at token %d' % i)

    imm = None
    if kind == 4:                                                     # D3D10_SB_OPERAND_TYPE_IMMEDIATE32
        n = 4 if ncomp == 2 else 1
        if i + n > end:
            raise DxbcError('immediate operand runs past the instruction at token %d' % i)
        values = [as_float(w) for w in toks[i:i + n]]
        i += n
        imm = tuple(values if n == 4 else values * 4)
    elif kind == 5:                                                   # IMMEDIATE64
        n = 2 if ncomp == 2 else 8
        i += n
        imm = (0.0, 0.0, 0.0, 0.0)
        raise DxbcError('64-bit immediate operands are outside the decoded subset')
    return Operand(kind, mode, comps, idx, imm, mod, relative), i


def parse_program(tokens):
    """Decode a SHDR/SHEX token stream into a Program, or raise DxbcError."""
    n = len(tokens)
    if n < 2:
        raise DxbcError('program is shorter than its version and length tokens')
    version, length = tokens[0], tokens[1]
    if length != n:
        raise DxbcError('program declares %d DWORDs but the chunk holds %d' % (length, n))
    ptype = (version >> 16) & 0xffff
    major = (version >> 4) & 0xf
    minor = version & 0xf

    instrs = []
    immcb = []
    i = 2
    while i < length:
        t0 = tokens[i]
        opcode = t0 & OP_OPCODE_MASK
        if opcode >= len(OPCODES):
            raise DxbcError('token %d holds opcode %d, past the end of the header enum'
                            % (i, opcode))
        if opcode == OPNUM['CUSTOMDATA']:
            # [31:11] is the custom-data class, [31:00] of the next DWORD the block length
            # including the opcode token.  fxc marks immediate constant buffers with class 0
            # in the header text and with bit 12 set in the blobs it actually writes, so the
            # block is recognised by its shape: 2 + 4k DWORDs of float data.
            if i + 1 >= length:
                raise DxbcError('custom-data block at token %d has no length' % i)
            block = tokens[i + 1]
            if block < 2 or i + block > length:
                raise DxbcError('custom-data block at token %d claims %d DWORDs' % (i, block))
            body = tokens[i + 2:i + block]
            if (block - 2) % 4 == 0 and body:
                for k in range(0, len(body), 4):
                    immcb.append(tuple(as_float(w) for w in body[k:k + 4]))
            i += block
            continue

        ilen = (t0 & OP_LENGTH_MASK) >> OP_LENGTH_SHIFT
        if ilen < 1:
            raise DxbcError('instruction at token %d has a zero length' % i)
        if i + ilen > length:
            raise DxbcError('instruction at token %d runs %d DWORDs past the program'
                            % (i, i + ilen - length))
        end = i + ilen
        j = i + 1
        # A set bit 31 means one extended opcode token follows; that token's bit 31 means
        # another does.  SAMPLE carries two, which is why this is a loop and not an if.
        while j < end and tokens[j - 1] & 0x80000000:
            j += 1
        sat = bool(t0 & OP_SATURATE)
        ops = []
        if opcode in DCL_LAYOUT:
            nops, nraw = DCL_LAYOUT[opcode]
            for _ in range(nops):
                op, j = read_operand(tokens, j, end)
                ops.append(op)
            if nraw:
                if j + nraw > end:
                    raise DxbcError('%s at token %d wants %d more DWORDs but only %d remain'
                                    % (OPCODES[opcode], i, nraw, end - j))
                ops.append(('raw', tuple(tokens[j:j + nraw])))
                j += nraw
        else:
            while j < end:
                before = j
                op, j = read_operand(tokens, j, end)
                ops.append(op)
                if j <= before:
                    raise DxbcError('operand at token %d consumed nothing' % before)
        if j != end:
            raise DxbcError('%s at token %d consumed %d of its %d DWORDs'
                            % (OPCODES[opcode], i, j - i, ilen))
        instrs.append(Instruction(opcode, ops, sat, (t0 >> 11) & 0x1fff, i))
        i += ilen
    return Program(version, length, ptype, major, minor, instrs, immcb)


# ---------------------------------------------------------------------------------------
# Signature chunks
#
# Chunk body: count, a DWORD that is the offset of the element array (8 in every blob fxc
# writes), count entries of 24 bytes, then the string table.  An entry is the semantic-name
# offset (from the chunk start, not the string table), semantic index, system-value type,
# component type, register index, then mask and read-write mask as the low two bytes of the
# last DWORD.  The D3D11_SIGNATURE_PARAMETER_DESC stream field is not stored on disk; it is
# zero for the stages this tool reads.
# ---------------------------------------------------------------------------------------

SIG_ENTRY = 32        # what build_signature writes: ISG1/OSG1 form, stream first
SIG_ENTRY_ISGN = 24   # what fxc's older ISGN/OSGN form writes: no stream field


def parse_signature(payload):
    if len(payload) < 8:
        raise DxbcError('signature chunk is shorter than its two header DWORDs')
    count = rd32(payload, 0)
    base = rd32(payload, 4)
    if count == 0:
        return []
    # Two on-disk variants exist: ISGN/OSGN write 24-byte entries, ISG1/OSG1 (D3D11.1) write
    # 32 and begin each one with the stream index.  The string table starts where the shortest
    # name offset points, so the stride falls out of the data instead of the chunk tag.
    stride = _sig_stride(payload, base, count)
    if base + count * stride > len(payload):
        raise DxbcError('signature chunk claims %d entries at offset %d in %d bytes'
                        % (count, base, len(payload)))
    entries = []
    for k in range(count):
        off = base + k * stride
        words = struct.unpack_from('<%dI' % (stride // 4), payload, off)
        if stride == 32:
            words = words[1:]           # drop the stream index; it is 0 for these stages
        name_off, semidx, sysval, ctype, reg, maskrw = words[:6]
        if name_off >= len(payload):
            raise DxbcError('signature entry %d names a string at 0x%x, past the chunk'
                            % (k, name_off))
        raw = payload[name_off:payload.index(b'\x00', name_off)]
        entries.append({
            'semantic': raw.decode('latin-1'),
            'index': semidx,
            'sysval': sysval,
            'ctype': ctype,
            'reg': reg,
            'mask': maskrw & 0xff,
            'rwmask': (maskrw >> 8) & 0xff,
        })
    return entries


def _sig_stride(payload, base, count):
    """Entry size, read out of the chunk rather than guessed from its tag.

    fxc writes the element array first and the string table straight after it, so the first
    name offset is exactly base + count * stride.  That holds for both on-disk variants: 24
    bytes for ISGN/OSGN, 32 for ISG1/OSG1.  If neither fits, the chunk is broken and saying
    so beats picking one.
    """
    seen = []
    for stride, name_word in ((SIG_ENTRY_ISGN, 0), (SIG_ENTRY, 1)):
        if base + count * stride > len(payload):
            continue
        first = rd32(payload, base + 4 * name_word)
        seen.append(first)
        if first == base + count * stride:
            return stride
    raise DxbcError('signature chunk gives %d entries at %d but its first string is at 0x%x, '
                    'which is neither variant%s' % (count, base, seen[0] if seen else 0,
                                                   '' if len(seen) != 2 else ' (0x%x)'
                                                   % seen[1]))


def build_signature(entries):
    """entries: list of dicts with semantic/index/sysval/ctype/reg/mask.  Returns payload.

    The element is the 32-byte ISG1/OSG1 form: stream, name offset, semantic index,
    system-value type, component type, register, then mask / read-write mask / minimum
    precision packed into one DWORD.  The 24-byte ISGN form fxc also writes is the same
    thing minus the leading stream field; parse_signature reads both.
    """
    base = 8
    names = b''
    table = base + SIG_ENTRY * len(entries)
    offsets = []
    for e in entries:
        offsets.append(table + len(names))
        names += e['semantic'].encode('latin-1') + b'\x00'
    body = b''.join(struct.pack('<8I', e.get('stream', 0), offsets[k], e['index'], e['sysval'],
                                e['ctype'], e['reg'],
                                (e['mask'] & 0xff) | ((e.get('rwmask', 0) & 0xff) << 8)
                                | ((e.get('minprec', 0) & 0xff) << 16), 0)
                    for k, e in enumerate(entries))
    payload = struct.pack('<II', len(entries), base) + body + names
    payload += b'\xab' * (-len(payload) % 4)   # fxc pads the string table with 0xab
    return payload


# ---------------------------------------------------------------------------------------
# Disassembly
# ---------------------------------------------------------------------------------------

def _num(value):
    """fxc prints integral immediates without a decimal point; match it."""
    if value == int(value) and abs(value) < 1e9:
        return '%d' % int(value)
    text = '%.9g' % value
    if 'e' not in text and '.' not in text:
        text += '.0'
    return text


def op_text(op, prog, dst=False):
    if isinstance(op, tuple):                 # trailing plain DWORDs
        return ', '.join('0x%x' % w for w in op[1])
    if op.kind == 4:
        return 'l(%s)' % ', '.join(_num(v) for v in op.imm)
    if op.kind == 9:
        start = op.idx[0] if op.idx else 0
        vals = []
        for k in range(4):
            t = prog.immcb[start + k] if start + k < len(prog.immcb) else (0.0,) * 4
            vals.append(_num(t[0]))
        return 'l(%s)' % ', '.join(vals)
    if op.kind == 13:
        return 'null'
    prefix = REG_PREFIX.get(op.kind, 'op%d' % op.kind)
    text = prefix
    if op.kind == 8:
        text += '%d[%d]' % (op.idx[0] if op.idx else 0, op.idx[1] if len(op.idx) > 1 else 0)
    elif op.kind in (3, 30, 31):
        text += '%d[%d]' % (op.idx[0] if op.idx else 0, op.idx[1] if len(op.idx) > 1 else 0)
    else:
        text += '%d' % (op.idx[0] if op.idx else 0)
    if op.relative:
        text += '[rel]'
    if op.comps:
        text += '.' + ''.join(op.comps)
    if op.mod == '-':
        text = '-' + text
    elif op.mod:
        text = op.mod + '(' + text + ')'
    return text


def _sig_for(sig, reg):
    for e in sig:
        if e['reg'] == reg:
            return e
    return None


def disassemble_program(prog, isg, osg):
    out = [prog.tag()]
    lines = []
    for ins in prog.instrs:
        op = ins.opcode
        if op == OPNUM['DCL_TEMPS']:
            lines.append('dcl_temps %d' % ins.ops[0][1][0])
        elif op == OPNUM['DCL_GLOBAL_FLAGS']:
            lines.append('dcl_global_flags refactoringAllowed')
        elif op == OPNUM['DCL_CONSTANT_BUFFER']:
            cb = ins.ops[0]
            size = cb.idx[1] if len(cb.idx) > 1 else 0
            lines.append('dcl_constant_buffer cb%d[%d].xyzw, immediate' % (cb.idx[0], size))
        elif op == OPNUM['DCL_SAMPLER']:
            s = ins.ops[0]
            lines.append('dcl_sampler s%d, default' % s.idx[0])
        elif op == OPNUM['DCL_RESOURCE']:
            t = ins.ops[0]
            dim = ins.ctrl & 0x1f          # D3D10_SB_RESOURCE_DIMENSION, bits [15:11]
            lines.append('dcl_resource t%d, %s, float4'
                         % (t.idx[0], RES_DIM_NAMES.get(dim, 'texture2d')))
        elif op in (OPNUM['DCL_INPUT'], OPNUM['DCL_INPUT_SGV'], OPNUM['DCL_INPUT_SIV'],
                    OPNUM['DCL_INPUT_PS'], OPNUM['DCL_INPUT_PS_SGV'],
                    OPNUM['DCL_INPUT_PS_SIV']):
            v = ins.ops[0]
            e = _sig_for(isg, v.idx[0])
            name = (e['semantic'] if e else '')
            name = '%s%d' % (name, e['index']) if e and e['index'] else name
            suffix = ''
            if op in (OPNUM['DCL_INPUT_SIV'], OPNUM['DCL_INPUT_PS_SIV']) and len(ins.ops) > 1:
                suffix = ', ' + SV_NAMES.get(ins.ops[1][1][0], 'sv%d' % ins.ops[1][1][0])
            if op in (OPNUM['DCL_INPUT_PS'], OPNUM['DCL_INPUT_PS_SGV'],
                      OPNUM['DCL_INPUT_PS_SIV']):
                interp = INTERP_NAMES.get(ins.ctrl & 0xf, '')   # bits [14:11] of the opcode
                lines.append('dcl_input_ps%s %s%s%s' % (
                    (' ' + interp) if interp else '', op_text(v, prog), suffix,
                    ('   ; ' + name) if name else ''))
            else:
                lines.append('dcl_input %s%s%s' % (
                    op_text(v, prog), suffix, ('   ; ' + name) if name else ''))
        elif op in (OPNUM['DCL_OUTPUT'], OPNUM['DCL_OUTPUT_SGV'], OPNUM['DCL_OUTPUT_SIV']):
            o = ins.ops[0]
            e = _sig_for(osg, o.idx[0])
            name = (e['semantic'] if e else '')
            name = '%s%d' % (name, e['index']) if e and e['index'] else name
            if op == OPNUM['DCL_OUTPUT_SIV'] and len(ins.ops) > 1:
                name = 'SV_' + SV_NAMES.get(ins.ops[1][1][0], 'sv').upper()
                lines.append('dcl_output_siv %s, %s' % (
                    op_text(o, prog), SV_NAMES.get(ins.ops[1][1][0], 'sv')))
            else:
                lines.append('dcl_output %s%s' % (
                    op_text(o, prog), ('   ; ' + name) if name else ''))
        elif op in DCL_LAYOUT:
            lines.append('%s %s' % (ins.name.lower(), ', '.join(op_text(o, prog) for o in ins.ops)))
        else:
            name = ins.name.lower()
            if ins.sat:
                name += '_sat'
            ops = ins.ops
            if not ops:
                lines.append(name)
            elif ops[0].kind in (1, 2, 13) and name.startswith(('if', 'loop', 'breakc')):
                lines.append('%s %s' % (name, ', '.join(op_text(o, prog, True) for o in ops)))
            else:
                args = [op_text(ops[0], prog, dst=True)]
                args += [op_text(o, prog) for o in ops[1:]]
                lines.append('%s %s' % (name, ', '.join(args)))
    return '\n'.join(out + ['  /* %d DWORDs, %d instructions */' % (prog.length,
                                                                  len(prog.instrs))] + lines)


def _sig_chunk(bytag, old, new):
    """Payload of whichever signature chunk variant this container carries."""
    for tag in (old, new):
        if tag in bytag:
            return bytag[tag][0]
    return None


def disassemble_container(blob, offset=0):
    for start, chunks in iter_containers(blob):
        if start != offset:
            continue
        bytag = {}
        for tag, off, size in chunks:
            bytag.setdefault(tag, []).append(blob[off:off + size])
        isg = parse_signature(_sig_chunk(bytag, b'ISGN', b'ISG1') or b'\x00' * 8)
        osg = parse_signature(_sig_chunk(bytag, b'OSGN', b'OSG1') or b'\x00' * 8)
        for tag in (b'SHDR', b'SHEX'):
            for payload in bytag.get(tag, []):
                tokens = list(struct.unpack('<%dI' % (len(payload) // 4), payload))
                prog = parse_program(tokens)
                return disassemble_program(prog, isg, osg)
    raise DxbcError('no shader program at offset 0x%x' % offset)


# ---------------------------------------------------------------------------------------
# Assembler
#
# Only the subset the tools need: the two h2 shaders and anything shaped like them.  It is a
# test-fixture generator, not a second fxc.
# ---------------------------------------------------------------------------------------

ASM_OPS = ('mov', 'mul', 'add', 'dp4', 'sample')
ASM_OPCODE = {'mov': OPNUM['MOV'], 'mul': OPNUM['MUL'], 'add': OPNUM['ADD'],
              'dp4': OPNUM['DP4'], 'sample': OPNUM['SAMPLE']}
ASM_SEMANTIC_SKIP = {'vertex', 'pixel', 'geometry', 'hull', 'domain', 'compute', 'linear',
                     'centroid', 'noperspective', 'sample', 'constant', 'float', 'float1',
                     'float2', 'float3', 'float4', 'uint', 'sint', 'int'}


def _asm_semantic(note):
    for word in re.split(r'[^A-Za-z0-9_]+', note or ''):
        if not word or word.lower() in ASM_SEMANTIC_SKIP:
            continue
        return word.upper()
    return None


def _enc_reg(kind, reg, comps, dst):
    """Operand token(s) for a register with the given component letters."""
    if dst:
        mask = 0
        for c in comps:
            mask |= 0x10 << COMP.index(c)
        t0 = (2 | (0 << OT_SEL_MODE_SHIFT) | (mask & 0xf0) | (kind << OT_TYPE_SHIFT)
              | (1 << OT_DIM_SHIFT))
        return [t0]
    # Components the caller did not name read as themselves, so mov r0.xyz, v0.xyz becomes
    # the identity swizzle xyzw rather than some invented filler.
    swiz = 0
    for k in range(4):
        swiz |= COMP.index(comps[k] if k < len(comps) else COMP[k]) << (2 * k)
    t0 = (2 | (1 << OT_SEL_MODE_SHIFT) | ((swiz & 0xff) << 4) | (kind << OT_TYPE_SHIFT)
          | (1 << OT_DIM_SHIFT))
    return [t0]


def _split_operands(text):
    """Split on commas that are not inside l(...)."""
    parts = []
    depth = 0
    cur = ''
    for ch in text:
        if ch == '(':
            depth += 1
        elif ch == ')':
            depth -= 1
        if ch == ',' and depth == 0:
            parts.append(cur.strip())
            cur = ''
        else:
            cur += ch
    if cur.strip():
        parts.append(cur.strip())
    return parts


def _parse_operand_text(text):
    text = text.strip()
    m = re.match(r'^l\((.*)\)$', text)
    if m:
        parts = [p.strip() for p in m.group(1).split(',') if p.strip()]
        vals = [float(p) for p in parts]
        while len(vals) < 4:
            vals.append(0.0)
        return ('imm', tuple(vals[:4]))
    m = re.match(r'^(v|o|r|cb|t|s)(\d+)(?:\[(\d+)\])?(?:\.([xyzw]+))?$', text)
    if not m:
        raise DxbcError('cannot parse operand %r' % text)
    kind = {'v': 1, 'o': 2, 'r': 0, 'cb': 8, 't': 7, 's': 6}[m.group(1)]
    reg = int(m.group(2))
    idx = int(m.group(3)) if m.group(3) is not None else 0
    comps = list(m.group(4)) if m.group(4) else list(COMP)
    return ('reg', kind, reg, idx, comps)


def _operand_tokens(parsed, dst):
    if parsed[0] == 'imm':
        # An immediate has no index dimension, so dimension 0 and no index DWORD: the four
        # value DWORDs follow the operand token directly (OperandToken0 [21:20]).
        vals = parsed[1]
        t0 = (2 | (0 << OT_SEL_MODE_SHIFT) | 0xf0 | (4 << OT_TYPE_SHIFT))
        return [t0] + [to_float_word(v) for v in vals]
    _, kind, reg, idx, comps = parsed
    if kind == 8:
        swiz = 0
        for k in range(4):
            swiz |= COMP.index(comps[k] if k < len(comps) else comps[-1]) << (2 * k)
        t0 = (2 | (1 << OT_SEL_MODE_SHIFT) | ((swiz & 0xff) << 4) | (8 << OT_TYPE_SHIFT)
              | (2 << OT_DIM_SHIFT))
        return [t0, 0, idx]
    tokens = _enc_reg(kind, reg, comps, dst)
    tokens[0] |= 0
    # put the register number in the first index DWORD
    return tokens + [reg]


class AsmShader:
    def __init__(self):
        self.version = None
        self.inputs = []       # (reg, comps, semantic, sysval, interp)
        self.outputs = []      # (reg, comps, semantic, sysval)
        self.temps = 0
        self.cbs = []          # (slot, size)
        self.res = []          # (slot, dimension) from dcl_resource
        self.samp = []         # slot from dcl_sampler
        self.body = []         # token lists, filled in order
        self.lines = 0


def assemble_text(text, source='<asm>'):
    sh = AsmShader()
    instructions = []          # (name, [operand text], line number)
    for lineno, raw in enumerate(text.splitlines(), 1):
        line, _, note = raw.partition(';')
        line = line.strip()
        if not line:
            continue
        words = line.replace(',', ' ').split()
        head = words[0].lower()
        if sh.version is None:
            if not re.match(r'^(vs|ps|gs|hs|ds|cs)_\d_\d$', line):
                raise DxbcError('%s:%d: first line must be a version token such as vs_5_0, '
                                'not %r' % (source, lineno, line))
            sh.version = line
            continue
        if head == 'dcl_temps':
            sh.temps = int(words[1])
        elif head == 'dcl_global_flags':
            pass
        elif head == 'dcl_constant_buffer':
            m = re.match(r'^cb(\d+)\[(\d+)\]', words[1])
            if not m:
                raise DxbcError('%s:%d: dcl_constant_buffer wants cb#[size]' % (source, lineno))
            sh.cbs.append((int(m.group(1)), int(m.group(2))))
        elif head == 'dcl_resource':
            # dcl_resource t0, texture2d, float4 - the return type is always float here, because
            # the translator emits a sampler2D and nothing else reads a texture
            m = re.match(r'^t(\d+)', words[1])
            if not m:
                raise DxbcError('%s:%d: dcl_resource wants t# as its first operand'
                                % (source, lineno))
            dim = words[2].lower().rstrip(',') if len(words) > 2 else 'texture2d'
            if dim not in RES_DIM_NAMES.values():
                raise DxbcError('%s:%d: %r is not a resource dimension' % (source, lineno, dim))
            sh.res.append((int(m.group(1)), dim))
        elif head == 'dcl_sampler':
            m = re.match(r'^s(\d+)', words[1])
            if not m:
                raise DxbcError('%s:%d: dcl_sampler wants s# as its first operand'
                                % (source, lineno))
            sh.samp.append(int(m.group(1)))
        elif head in ('dcl_input', 'dcl_input_ps', 'dcl_input_siv'):
            iv = 1 if head != 'dcl_input_ps' else 2
            target = words[iv].split(',')[0]
            m = re.match(r'^v(\d+)\.([xyzw]+)$', target)
            if not m:
                raise DxbcError('%s:%d: %s wants v#.<mask>' % (source, lineno, head))
            semantic = _asm_semantic(note)
            sysval = 0
            if head == 'dcl_input_siv':
                sv = words[iv + 1].lower() if len(words) > iv + 1 else ''
                sysval = {v: k for k, v in SV_NAMES.items()}.get(sv, 0)
                semantic = 'SV_' + sv.upper()
            if not semantic:
                raise DxbcError('%s:%d: %s needs a semantic name in its comment, for example '
                                '"; COLOR"' % (source, lineno, head))
            interp = words[1].lower() if head == 'dcl_input_ps' else ''
            sh.inputs.append((int(m.group(1)), m.group(2), semantic, sysval, interp))
        elif head in ('dcl_output', 'dcl_output_siv'):
            target = words[1].split(',')[0]
            m = re.match(r'^o(\d+)\.([xyzw]+)$', target)
            if not m:
                raise DxbcError('%s:%d: %s wants o#.<mask>' % (source, lineno, head))
            semantic = _asm_semantic(note)
            sysval = 0
            if head == 'dcl_output_siv':
                sv = words[2].lower().rstrip(',') if len(words) > 2 else ''
                sysval = {v: k for k, v in SV_NAMES.items()}.get(sv, 0)
                semantic = 'SV_' + sv.upper()
            if not semantic:
                raise DxbcError('%s:%d: %s needs a semantic name in its comment, for example '
                                '"; COLOR"' % (source, lineno, head))
            sh.outputs.append((int(m.group(1)), m.group(2), semantic, sysval))
        elif head == 'ret':
            instructions.append(('ret', [], lineno))
        elif head in ASM_OPCODE:
            parts = _split_operands(line.split(None, 1)[1])
            instructions.append((head, parts, lineno))
        else:
            raise DxbcError('%s:%d: %r is not in the assembler subset (%s)'
                            % (source, lineno, head, ', '.join(ASM_OPS + ('ret',))))
    if sh.version is None:
        raise DxbcError('%s: no version token' % source)

    body = []
    # dcl_temps first, the way fxc orders declarations, then the input and output dcls.
    if sh.temps:
        body.append([OPNUM['DCL_TEMPS'], sh.temps])
    for slot, size in sh.cbs:
        body.append(_enc_dcl_cb(slot, size))
    for slot, dim in sh.res:
        # D3D10_SB_RETURN_TYPE FLOAT in all four lanes, which is what the translator emits: a
        # sampler2D hands back a vec4 whatever the declaration says.
        head = OPNUM['DCL_RESOURCE'] | (RES_DIM_NUM[dim] << 11)
        body.append([head] + _enc_reg(7, slot, list(COMP), True) + [slot, 0x5555])
    for slot in sh.samp:
        body.append([OPNUM['DCL_SAMPLER']] + _enc_reg(6, slot, list(COMP), True) + [slot])
    for reg, comps, semantic, sysval, interp in sh.inputs:
        kind = OPNUM['DCL_INPUT_PS'] if interp else OPNUM['DCL_INPUT']
        toks = _enc_reg(1, reg, comps, True) + [reg]   # operand token, then its register
        head = kind
        if interp:
            head |= INTERP_BITS.get(interp, 0) << 11     # bits [14:11], DCL_INPUT_PS
        body.append([head] + toks)
    for reg, comps, semantic, sysval in sh.outputs:
        kind = OPNUM['DCL_OUTPUT_SIV'] if sysval else OPNUM['DCL_OUTPUT']
        toks = _enc_reg(2, reg, comps, True) + [reg]
        head = kind | (2 << OP_LENGTH_SHIFT)
        row = [head] + toks
        if sysval:
            row.append(sysval)
        body.append(row)

    for name, parts, lineno in instructions:
        if name == 'ret':
            body.append([OPNUM['RET']])
            continue
        if not parts or not parts[0]:
            raise DxbcError('%s:%d: %s needs a destination' % (source, lineno, name))
        try:
            dst = _parse_operand_text(parts[0])
            dst_tokens = _operand_tokens(dst, True)
        except (DxbcError, ValueError) as e:
            raise DxbcError('%s:%d: %s' % (source, lineno, e))
        row = []
        for p in parts[1:]:
            if not p:
                continue
            try:
                row += _operand_tokens(_parse_operand_text(p), False)
            except (DxbcError, ValueError) as e:
                raise DxbcError('%s:%d: %s' % (source, lineno, e))
        total = 1 + len(dst_tokens) + len(row)
        tokens = [ASM_OPCODE[name] | (total << OP_LENGTH_SHIFT)] + dst_tokens + row
        body.append(tokens)

    tokens = []
    # Every row is complete by now, so the instruction length written into bits [30:24] is
    # just its DWORD count; that keeps this assembler from disagreeing with itself.
    for row in body:
        row[0] = (row[0] & ~OP_LENGTH_MASK) | (len(row) << OP_LENGTH_SHIFT)
        tokens += row
    program = [0, 0] + tokens   # version token, token count; both filled in below

    stage = sh.version.split('_')[0]
    ptype = {v: k for k, v in PROGRAM_TYPES.items()}[stage]
    major = int(sh.version.split('_')[1])
    minor = int(sh.version.split('_')[2])
    program[0] = (ptype << 16) | (major << 4) | minor
    program[1] = len(program)

    isg = build_signature([{'semantic': s, 'index': 0, 'sysval': sv, 'ctype': CT_FLOAT32,
                            'reg': reg, 'mask': sum(1 << COMP.index(c) for c in comps)}
                           for reg, comps, s, sv, _ in sh.inputs])
    osg = build_signature([{'semantic': s, 'index': 0, 'sysval': sv, 'ctype': CT_FLOAT32,
                            'reg': reg, 'mask': sum(1 << COMP.index(c) for c in comps)}
                           for reg, comps, s, sv in sh.outputs])
    shdr = struct.pack('<%dI' % len(program), *program)
    return make_container([(b'SHDR', shdr), (b'ISG1', isg), (b'OSG1', osg)])


def _enc_dcl_cb(slot, size):
    swiz = 0
    for k in range(4):
        swiz |= k << (2 * k)
    operand = (2 | (1 << OT_SEL_MODE_SHIFT) | ((swiz & 0xff) << 4) | (8 << OT_TYPE_SHIFT)
               | (2 << OT_DIM_SHIFT))
    head = OPNUM['DCL_CONSTANT_BUFFER'] | (4 << OP_LENGTH_SHIFT)
    return [OPNUM['DCL_CONSTANT_BUFFER'], operand, slot, size]


def make_container(chunks):
    count = len(chunks)
    header = 32 + 4 * count
    offsets = []
    body = b''
    for tag, payload in chunks:
        offsets.append(header + len(body))
        padded = payload + b'\x00' * (-len(payload) % 4)
        body += tag + struct.pack('<I', len(payload)) + padded
    total = header + len(body)
    after_checksum = struct.pack('<III', 0, total, count) + b''.join(
        struct.pack('<I', o) for o in offsets) + body
    # The Windows runtime checks MD5 here; ours does not look at it.  A plain MD5 keeps the
    # bytes deterministic so an unchanged .asm assembles to an unchanged hash.
    checksum = hashlib.md5(after_checksum).digest()
    return DXBC_MAGIC + checksum + after_checksum


# ---------------------------------------------------------------------------------------
# Translation to GLSL 450
#
# The subset is the one the two h2 shaders need: mov/mul/add/dp4 over temps, inputs and
# outputs, immediates, and statically indexed constant buffers.  Anything else raises
# DxbcError naming the opcode, never a silent skip: a blob the baker cannot translate must
# not reach the table.
# ---------------------------------------------------------------------------------------

TRANSLATABLE = {OPNUM['MOV'], OPNUM['MUL'], OPNUM['ADD'], OPNUM['DP4'], OPNUM['SAMPLE'], OPNUM['RET']}


def _fmt(value):
    text = '%.9g' % value
    if 'e' not in text and '.' not in text:
        text += '.0'
    return text


def _glsl_vec_type(n):
    return {1: 'float', 2: 'vec2', 3: 'vec3', 4: 'vec4'}[n]


def translate(prog, isg, osg, source='<blob>'):
    """Return GLSL 450 text for one program.  Raises DxbcError on anything outside the subset."""
    stage = prog.stage()
    if stage not in ('vs', 'ps'):
        raise DxbcError('program type %d decodes as %s, and only vertex and pixel shaders are '
                        'in the subset' % (prog.ptype, stage))
    is_ps = stage == 'ps'
    decls = {'in': [], 'out': [], 'cb': {}, 'temps': 0}
    cb_used = {}
    tex_used = {}                # texture slot -> the sampler slot the program samples it with
    tex_decl = {}                # texture slot -> dimension, from dcl_resource
    position_reg = None

    for ins in prog.instrs:
        op = ins.opcode
        if op in (OPNUM['DCL_INPUT'], OPNUM['DCL_INPUT_SIV'], OPNUM['DCL_INPUT_PS'],
                  OPNUM['DCL_INPUT_PS_SIV']):
            v = ins.ops[0]
            e = _sig_for(isg, v.idx[0])
            semantic = e['semantic'] if e else 'TEXCOORD'
            n = len(v.comps)
            decls['in'].append({'reg': v.idx[0], 'n': n, 'semantic': semantic})
        elif op in (OPNUM['DCL_OUTPUT'], OPNUM['DCL_OUTPUT_SIV']):
            o = ins.ops[0]
            e = _sig_for(osg, o.idx[0])
            semantic = e['semantic'] if e else 'TEXCOORD'
            sysval = ins.ops[1][1][0] if len(ins.ops) > 1 else 0
            decls['out'].append({'reg': o.idx[0], 'n': len(o.comps), 'semantic': semantic,
                                 'sysval': sysval})
            if sysval == SV_POSITION:
                position_reg = o.idx[0]
        elif op == OPNUM['DCL_TEMPS']:
            decls['temps'] = ins.ops[0][1][0]
        elif op == OPNUM['DCL_CONSTANT_BUFFER']:
            cb = ins.ops[0]
            decls['cb'][cb.idx[0]] = cb.idx[1] if len(cb.idx) > 1 else 0
        elif op == OPNUM['DCL_GLOBAL_FLAGS']:
            pass
        elif op == OPNUM['DCL_RESOURCE']:
            t = ins.ops[0]
            tex_decl[t.idx[0]] = ins.ctrl & 0x1f
        elif op == OPNUM['DCL_SAMPLER']:
            pass
        elif op == OPNUM['CUSTOMDATA']:
            pass
        elif op in DCL_LAYOUT or op not in TRANSLATABLE:
            # Anything left is outside the subset, and the report names the token so a reader
            # can find it in a disassembly instead of guessing which line broke.
            raise DxbcError('%s (opcode %d) at token %d is not in the translation subset'
                            % (ins.name.lower(), op, ins.index))

    # Constant buffers referenced without a dcl still need a block; size them from use.  The
    # dcl's own operand is a register file 8 token too, but its index is the declared size,
    # not a reference, so leave declarations out of this count.
    for ins in prog.instrs:
        if ins.opcode in DCL_LAYOUT:
            continue
        for o in ins.ops:
            if isinstance(o, Operand) and o.kind == 8:
                slot = o.idx[0]
                need = (o.idx[1] if len(o.idx) > 1 else 0) + 1
                cb_used[slot] = max(cb_used.get(slot, 0), need)
        if ins.opcode == OPNUM['SAMPLE']:
            # sample dst, coord, resource, sampler: the pair has to travel with the blob, because
            # D3D binds textures and samplers separately and a Vulkan combined sampler needs both.
            tex_used[ins.ops[2].idx[0]] = ins.ops[3].idx[0]
    for slot, need in cb_used.items():
        decls['cb'][slot] = max(decls['cb'].get(slot, 0), need)

    used_temps = set()
    for ins in prog.instrs:
        for o in ins.ops:
            if isinstance(o, Operand) and o.kind == 0:
                used_temps.add(o.idx[0])

    body = []
    for ins in prog.instrs:
        op = ins.opcode
        if op in DCL_LAYOUT or op == OPNUM['CUSTOMDATA']:
            continue
        if op == OPNUM['RET']:
            continue
        if op not in TRANSLATABLE:
            raise DxbcError('opcode %d (%s) is not in the translation subset'
                            % (op, ins.name.lower()))
        dst = ins.ops[0]
        if dst.kind not in (0, 1, 2):
            raise DxbcError('%s writes to %s, which is not a temp, input or output'
                            % (ins.name.lower(), OPERAND_TYPES.get(dst.kind, dst.kind)))
        lhs = _glsl_reg(dst, decls, is_ps, position_reg, dst=True)
        ncomp = len(dst.comps)
        if op == OPNUM['DP4']:
            a, b = ins.ops[1], ins.ops[2]
            expr = 'dot(%s, %s)' % (_vec4(a, prog), _vec4(b, prog))
            rhs = '%s(%s)' % (_glsl_vec_type(ncomp), expr)
        elif op in (OPNUM['MOV'], OPNUM['MUL'], OPNUM['ADD']):
            srcs = ins.ops[1:]
            parts = []
            for k in range(ncomp):
                comp = dst.comps[k]
                if op == OPNUM['MOV']:
                    parts.append(_comp(srcs[0], prog, comp))
                else:
                    sep = ' * ' if op == OPNUM['MUL'] else ' + '
                    parts.append(sep.join(_comp(s, prog, comp) for s in srcs))
            rhs = parts[0] if ncomp == 1 else '%s(%s)' % (_glsl_vec_type(ncomp),
                                                         ', '.join(parts))
        elif op == OPNUM['SAMPLE']:
            coord, tex, samp = ins.ops[1], ins.ops[2], ins.ops[3]
            if tex.kind != 7 or samp.kind != 6:
                raise DxbcError('sample at token %d does not name a t# and an s#' % ins.index)
            if tex.idx[0] not in tex_decl:
                raise DxbcError('sample reads t%d, which the program never declared'
                                % tex.idx[0])
            if tex_decl[tex.idx[0]] != 3:
                raise DxbcError('sample reads t%d as %s, and only texture2d is in the scope of '
                                'this rung' % (tex.idx[0], RES_DIM_NAMES.get(tex_decl[tex.idx[0]])))
            rhs = 'texture(t%d, vec2(%s, %s))' % (tex.idx[0], _comp(coord, prog, 'x'),
                                                  _comp(coord, prog, 'y'))
        else:
            raise DxbcError('opcode %d (%s) is not in the translation subset'
                            % (op, ins.name.lower()))
        body.append('    %s = %s;' % (lhs, rhs))

    out = ['#version 450',
           '// generated from a recorded DXBC blob by tools/d11v_dxbc.py - do not edit.']
    for k, d in enumerate(decls['in']):
        out.append('layout(location = %d) in %s %s;   // %s'
                   % (k, _glsl_vec_type(d['n']), 'v%d' % d['reg'], d['semantic']))
    loc = 0
    for d in decls['out']:
        if is_ps:
            out.append('layout(location = %d) out %s %s;   // %s'
                       % (loc, _glsl_vec_type(d['n']), 'o%d' % d['reg'], d['semantic']))
            loc += 1
        elif d['sysval'] == SV_POSITION:
            continue
        else:
            out.append('layout(location = %d) out %s %s;   // %s'
                       % (loc, _glsl_vec_type(d['n']), 'o%d' % d['reg'], d['semantic']))
            loc += 1
    for slot in sorted(cb_used):
        size = max(decls['cb'].get(slot, 0), cb_used[slot], 1)
        # Vertex and pixel constant buffers are separate slot spaces in D3D - cb0 of the vertex
        # shader and cb0 of the pixel shader are two different bindings - so the pixel shader's
        # slots start at 8 and the vertex shader's at 0.
        out.append('layout(std140, set = 0, binding = %d) uniform cb%d_block { vec4 cb%d[%d]; };'
                   % (slot + (8 if is_ps else 0), slot, slot, size))
    for slot in sorted(tex_used):
        if not is_ps:
            raise DxbcError('t%d is sampled in a vertex shader, and only a pixel shader reads '
                            'textures in this rung' % slot)
        # binding 16 and up is where textures live: one set, constants first, so the pipeline
        # layout is the same one for every program.
        out.append('layout(set = 0, binding = %d) uniform sampler2D t%d;' % (16 + slot, slot))
    if is_ps and not decls['out']:
        raise DxbcError('pixel shader declares no output')
    out.append('')
    out.append('void main() {')
    # Only the temps something reads or writes; a dcl_temps 32 does not need 32 vec4s.
    for k in sorted(used_temps):
        out.append('    vec4 r%d = vec4(0.0);   // D3D leaves temps undefined; zero is not UB'
                   % k)
    if not is_ps and position_reg is not None:
        out.append('    vec4 o%d = vec4(0.0);   // SV_Position, becomes gl_Position below'
                   % position_reg)
    out += body
    if not is_ps and position_reg is not None:
        out.append('    // D3D clip space is y-up and the Vulkan viewport is y-down.  This')
        out.append('    // negation is the only place the D3D-to-Vulkan flip happens.')
        out.append('    gl_Position = vec4(o%d.x, -o%d.y, o%d.z, o%d.w);'
                   % (position_reg, position_reg, position_reg, position_reg))
    out.append('}')
    # What the runtime needs besides the SPIR-V: which constant buffer slots the program declares,
    # and which sampler slot each texture is sampled with.  Vulkan wants one combined sampler where
    # D3D hands over two objects, and only the blob knows the pair.
    meta = {'cbs': sorted(cb_used), 'texsamp': {k: tex_used[k] for k in sorted(tex_used)}}
    return '\n'.join(out) + '\n', meta


def _glsl_reg(op, decls, is_ps, position_reg, dst=False):
    if op.kind == 0:
        name = 'r%d' % op.idx[0]
    elif op.kind == 1:
        name = 'v%d' % op.idx[0]
    elif op.kind == 2:
        name = 'o%d' % op.idx[0]
    else:
        raise DxbcError('register file %s cannot be written'
                        % OPERAND_TYPES.get(op.kind, op.kind))
    return name + '.' + ''.join(op.comps)


def _src_base(op, prog):
    if op.kind == 0:
        return 'r%d' % op.idx[0]
    if op.kind == 1:
        return 'v%d' % op.idx[0]
    if op.kind == 2:
        return 'o%d' % op.idx[0]
    if op.kind == 4:
        return None
    if op.kind == 9:
        start = op.idx[0] if op.idx else 0
        vals = []
        for k in range(4):
            t = prog.immcb[start + k] if start + k < len(prog.immcb) else (0.0,) * 4
            vals.append(t[0])
        return ('imm', tuple(vals))
    if op.kind == 8:
        if op.relative:
            raise DxbcError('relative constant buffer indexing is not in the subset')
        return 'cb%d[%d]' % (op.idx[0], op.idx[1] if len(op.idx) > 1 else 0)
    raise DxbcError('register file %s is not in the translation subset'
                    % OPERAND_TYPES.get(op.kind, op.kind))


def _comp(op, prog, comp):
    base = _src_base(op, prog)
    if base is None:
        value = op.imm[COMP.index(comp)]
        text = _fmt(value)
    elif isinstance(base, tuple):
        text = _fmt(base[1][COMP.index(comp)])
    else:
        if op.mode == 2:
            text = '%s.%s' % (base, op.comps[0])
        else:
            k = COMP.index(comp)
            text = '%s.%s' % (base, op.comps[k] if k < len(op.comps) else op.comps[-1])
    if op.mod == '-':
        return '-' + text
    if op.mod == 'abs':
        return 'abs(%s)' % text
    if op.mod == '-abs':
        return '-abs(%s)' % text
    return text


def _vec4(op, prog):
    base = _src_base(op, prog)
    if base is None:
        return 'vec4(%s)' % ', '.join(_fmt(v) for v in op.imm)
    if isinstance(base, tuple):
        return 'vec4(%s)' % ', '.join(_fmt(v) for v in base[1])
    if op.mode == 1 and ''.join(op.comps) == 'xyzw':
        return base + '.xyzw'
    return 'vec4(%s)' % ', '.join(_comp(op, prog, c) for c in COMP)


# ---------------------------------------------------------------------------------------
# Baker
# ---------------------------------------------------------------------------------------

INC_NOTE = """/* generated by tools/d11v_dxbc.py - do not edit.
 *
 * A recorded DXBC blob becomes GLSL, then SPIR-V, at build time: this file is the result.
 * The runtime only looks the blob up by hash, in d11v_spvs below.  A miss means the blob was
 * never seen during the build, and nothing here will compile it now - that is the phase-5
 * rule, and tools/d11v_dxbc.py --bake is the only thing allowed to break it.
 *
 * The hash is FNV-1a 64 over every byte of the blob, the same function tools/d9v_bake.py
 * uses for SM2/SM3.  Rows are sorted by hash so the file does not move when a directory
 * listing does.
 *
 * Two things travel with each blob besides its words: the constant buffer slots the program
 * declares (cbs, ncb) and the resource-to-sampler pairs it samples with (ts, ntex).  D3D binds
 * a texture and a sampler as separate objects and Vulkan takes one combined descriptor, so the
 * pairing can only come from the program's own instructions.
 */

#pragma once

typedef struct d11v_spvblob { uint64_t hash; uint32_t n; uint32_t ps; uint32_t nin; const char *const *insem; const uint32_t *code;
                              uint32_t ncb; const uint8_t *cbs;
                              uint32_t ntex; const uint8_t *ts; } d11v_spvblob;
"""


def compile_glsl(glsl_text, stage, where):
    with tempfile.TemporaryDirectory() as td:
        src = os.path.join(td, 'shader.%s' % ('frag' if stage == 'frag' else 'vert'))
        spv = os.path.join(td, 'out.spv')
        with open(src, 'w') as f:
            f.write(glsl_text)
        r = subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.3',
                            '-S', stage, src, '-o', spv], capture_output=True, text=True)
        if r.returncode != 0:
            raise DxbcError('%s: glslangValidator rejected the generated GLSL\n%s'
                            % (where, (r.stdout + r.stderr).strip()))
        r = subprocess.run(['spirv-val', '--target-env', 'vulkan1.3', spv],
                           capture_output=True, text=True)
        if r.returncode != 0:
            raise DxbcError('%s: spirv-val rejected the SPIR-V\n%s'
                            % (where, (r.stdout + r.stderr).strip()))
        return open(spv, 'rb').read()


def bake_blob(path, data):
    """Translate, compile and validate one .dxbc file.  Returns a row dict."""
    programs = []
    for start, chunks in iter_containers(data):
        bytag = {}
        for tag, off, size in chunks:
            bytag.setdefault(tag, []).append(data[off:off + size])
        for tag in (b'SHDR', b'SHEX'):
            for payload in bytag.get(tag, []):
                tokens = list(struct.unpack('<%dI' % (len(payload) // 4), payload))
                isg = parse_signature(_sig_chunk(bytag, b'ISGN', b'ISG1') or b'\x00' * 8)
                osg = parse_signature(_sig_chunk(bytag, b'OSGN', b'OSG1') or b'\x00' * 8)
                programs.append((parse_program(tokens), isg, osg))
    if len(programs) != 1:
        raise DxbcError('%s: expected one shader program, found %d'
                        % (os.path.basename(path), len(programs)))
    prog, isg, osg = programs[0]
    name = os.path.basename(path)
    try:
        glsl_text, meta = translate(prog, isg, osg, name)
    except DxbcError as e:
        raise DxbcError('%s: %s' % (name, e))
    spv = compile_glsl(glsl_text, 'frag' if prog.stage() == 'ps' else 'vert',
                       os.path.basename(path))
    words = list(struct.unpack('<%dI' % (len(spv) // 4), spv))
    sem = [e['semantic'] for e in isg]
    return {
        'file': os.path.basename(path),
        'hash': fnv1a64(data),
        'words': words,
        'ps': 1 if prog.stage() == 'ps' else 0,
        'nin': len(sem),
        'insem': sem,
        'dxbc_bytes': len(data),
        'tag': prog.tag(),
        'sha256': hashlib.sha256(data).hexdigest(),
        'cbs': meta['cbs'],
        'texsamp': meta['texsamp'],
    }


def render_inc(rows):
    out = [INC_NOTE, '']
    for r in rows:
        h = '%016x' % r['hash']
        out.append('static const uint32_t dxbc_%s[] = {   /* %d words of SPIR-V, %s, from %d '
                   'DXBC bytes */' % (h, len(r['words']), r['tag'], r['dxbc_bytes']))
        w = r['words']
        for k in range(0, len(w), 6):
            out.append('    ' + ', '.join('0x%08x' % v for v in w[k:k + 6]) + ',')
        out.append('};')
        out.append('')
        names = r['insem']
        if names:
            out.append('static const char *const dxbc_%s_in[] = { %s };'
                       % (h, ', '.join('"%s"' % n for n in names)))
        else:
            out.append('static const char *const dxbc_%s_in[] = { 0 };' % h)
        out.append('')
        out.append('static const uint8_t dxbc_%s_cb[] = { %s };   /* constant buffer slots */'
                   % (h, ', '.join(str(v) for v in r['cbs']) or '0'))
        ts = []
        for slot in sorted(r['texsamp']):
            ts += [str(slot), str(r['texsamp'][slot])]
        out.append('static const uint8_t dxbc_%s_ts[] = { %s };   /* t# -> s# pairs */'
                   % (h, ', '.join(ts) or '0'))
        out.append('')
    out.append('static const d11v_spvblob d11v_spvs[] = {')
    for r in rows:
        h = '%016x' % r['hash']
        out.append('    { 0x%sull, %d, %d, %d, dxbc_%s_in, dxbc_%s, %d, dxbc_%s_cb, %d, '
                   'dxbc_%s_ts },   /* %s */'
                   % (h, len(r['words']), r['ps'], r['nin'], h, h, len(r['cbs']), h,
                      len(r['texsamp']), h, r['file']))
    out.append('};')
    out.append('static const uint32_t d11v_nspvs = sizeof d11v_spvs / sizeof d11v_spvs[0];')
    return '\n'.join(out) + '\n'


def cmd_bake(src_dir, out_path, check):
    files = sorted(f for f in os.listdir(src_dir) if f.endswith('.dxbc'))
    if not files:
        raise DxbcError('no .dxbc files in %s' % src_dir)
    rows = []
    for name in files:
        path = os.path.join(src_dir, name)
        rows.append(bake_blob(path, open(path, 'rb').read()))
    rows.sort(key=lambda r: r['hash'])
    text = render_inc(rows)
    if check:
        try:
            with open(out_path) as f:
                current = f.read()
        except OSError:
            current = None
        with tempfile.NamedTemporaryFile('w', suffix='.inc', delete=False) as tf:
            tf.write(text)
            temp_path = tf.name
        try:
            fresh = open(temp_path).read()
        finally:
            os.unlink(temp_path)
        if current != fresh:
            mine = fresh.splitlines()
            theirs = (current or '').splitlines()
            first = next((k for k in range(max(len(mine), len(theirs)))
                          if k >= len(mine) or k >= len(theirs) or mine[k] != theirs[k]),
                         len(mine))
            print('FAIL  %s is stale: regenerating gives %d lines, the file has %d; first '
                  'difference at line %d' % (out_path, len(mine), len(theirs), first + 1))
            if first < len(theirs):
                print('  on disk: %s' % theirs[first].strip())
            if first < len(mine):
                print('  rebuilt: %s' % mine[first].strip())
            print('  run: python3 -I tools/d11v_dxbc.py --bake %s -o %s' % (src_dir, out_path))
            return 1
        print('ok    %s is current (%d blobs)' % (out_path, len(rows)))
        return 0
    with open(out_path, 'w') as f:
        f.write(text)
    for r in rows:
        print('ok    %016x  %s  %-7s %5d words spv  %5d bytes dxbc  in: %s'
              % (r['hash'], r['file'], r['tag'], len(r['words']), r['dxbc_bytes'],
                 ', '.join(r['insem']) or '-'))
    print('ok    spirv-val passed on %d blob%s' % (len(rows), '' if len(rows) == 1 else 's'))
    print('wrote %s (%d blobs)' % (out_path, len(rows)))
    return 0


# ---------------------------------------------------------------------------------------
# Corpus report
# ---------------------------------------------------------------------------------------

def cmd_corpus(path):
    data = open(path, 'rb').read()
    containers = 0
    programs = 0
    hist = {}
    instrs = 0
    by_major = {}
    for start, chunks in iter_containers(data):
        containers += 1
        bytag = {}
        for tag, off, size in chunks:
            bytag.setdefault(tag, []).append(data[off:off + size])
        for tag in (b'SHDR', b'SHEX'):
            for payload in bytag.get(tag, []):
                if len(payload) % 4:
                    raise DxbcError('program chunk at 0x%x is %d bytes, not a whole number '
                                    'of DWORDs' % (start, len(payload)))
                tokens = list(struct.unpack('<%dI' % (len(payload) // 4), payload))
                try:
                    prog = parse_program(tokens)
                except DxbcError as e:
                    raise DxbcError('container at 0x%x: %s' % (start, e))
                programs += 1
                instrs += len(prog.instrs)
                by_major[prog.major] = by_major.get(prog.major, 0) + 1
                for ins in prog.instrs:
                    hist[ins.name] = hist.get(ins.name, 0) + 1
    if not programs:
        raise DxbcError('%s holds no shader programs' % path)
    print('corpus: %d containers, %d shader programs (sm 4.0: %d, sm 5.0: %d), %d '
          'instructions, 0 errors'
          % (containers, programs, by_major.get(4, 0), by_major.get(5, 0), instrs))
    for name, count in sorted(hist.items(), key=lambda kv: (-kv[1], kv[0])):
        print('  %6d  %s' % (count, name.lower()))
    return 0


# ---------------------------------------------------------------------------------------
# Command line
# ---------------------------------------------------------------------------------------

USAGE = """usage:
  python3 -I tools/d11v_dxbc.py --corpus FILE
  python3 -I tools/d11v_dxbc.py --disasm FILE [--offset N]
  python3 -I tools/d11v_dxbc.py --asm IN.asm -o OUT.dxbc
  python3 -I tools/d11v_dxbc.py --bake DIR -o OUT.inc [--check]"""


def main(argv):
    args = argv[1:]
    if not args or args[0] in ('-h', '--help'):
        print(USAGE)
        return 2
    try:
        if args[0] == '--corpus':
            if len(args) < 2:
                raise DxbcError('--corpus needs a file')
            return cmd_corpus(args[1])
        if args[0] == '--disasm':
            if len(args) < 2:
                raise DxbcError('--disasm needs a file')
            blob = open(args[1], 'rb').read()
            offset = int(args[3], 0) if len(args) > 3 and args[2] == '--offset' else None
            if offset is None:
                found = next(iter_containers(blob), None)
                if not found:
                    raise DxbcError('%s holds no DXBC container' % args[1])
                offset = found[0]
            print(disassemble_container(blob, offset))
            return 0
        if args[0] == '--asm':
            if len(args) < 4 or args[2] != '-o':
                raise DxbcError('--asm takes IN.asm -o OUT.dxbc')
            text = open(args[1]).read()
            blob = assemble_text(text, args[1])
            with open(args[3], 'wb') as f:
                f.write(blob)
            # Read the result back before claiming it is a container.
            start, chunks = next(iter_containers(blob))
            tags = [t.decode('latin-1') for t, _, _ in chunks]
            print('wrote %s (%d bytes, %s)' % (args[3], len(blob), ', '.join(tags)))
            print(disassemble_container(blob, start))
            return 0
        if args[0] == '--bake':
            if len(args) < 4 or args[2] != '-o':
                raise DxbcError('--bake takes DIR -o OUT.inc [--check]')
            return cmd_bake(args[1], args[3], '--check' in args)
        raise DxbcError('unknown option %r' % args[0])
    except DxbcError as e:
        print('FAIL  %s' % e)
        return 1
    except OSError as e:
        print('FAIL  %s' % e)
        return 1


if __name__ == '__main__':
    sys.exit(main(sys.argv))
