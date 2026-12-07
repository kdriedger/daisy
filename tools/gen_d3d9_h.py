#!/usr/bin/env python3
"""Write tests/linux/d3d9/d3d9.h: the Direct3D 9 header a fixture compiles against.

Two things have to agree or nothing works - the slot a program calls and the slot the runtime
answers. Both come from one table here:

    tools/d9v_api.txt     <interface> <return type> <Method> <arguments>, in Microsoft's order
    tools/d3d9_enums.txt  the constant values those arguments are made of
    tests/linux/d3d9/d3d9_head.h   structures passed by value (hand-written, 64-bit layout)

tools/gen_d9v_vtbl.py reads the same table for the runtime's thunks.

    python3 -I tools/gen_d3d9_h.py            # rewrite the header
    python3 -I tools/gen_d3d9_h.py --check    # exit 1 if stale
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'tests', 'linux', 'd3d9', 'd3d9.h')


def read(p):
    with open(os.path.join(ROOT, p)) as f:
        return f.read()


def api():
    ifaces = []
    for line in read('tools/d9v_api.txt').splitlines():
        if not line.strip() or line.startswith('#'):
            continue
        iface, ret, meth, args = (line.split('\t') + ['', '', '', ''])[:4]
        if not ifaces or ifaces[-1][0] != iface:
            ifaces.append((iface, []))
        ifaces[-1][1].append((ret.strip(), meth.strip(), args.strip()))
    return ifaces


def consts():
    out = ['/* Direct3D 9 constants. */',
           '#define CONST const',
           '#define MAKEFOURCC(a,b,c,d) ((unsigned)((a) | ((b) << 8) | ((c) << 16) | ((d) << 24)))',
           '#define D3D_OK 0',
           '#define D3DERR_INVALIDCALL 0x8876086Cu',
           '#define D3DERR_NOTAVAILABLE 0x8876086Au',
           '#define D3DADAPTER_DEFAULT 0',
           '#define D3DCOLOR_ARGB(a,r,g,b) ((D3DCOLOR)((((a)&0xffu)<<24)|(((r)&0xffu)<<16)|(((g)&0xffu)<<8)|((b)&0xffu)))',
           '#define D3DCOLOR_RGBA(r,g,b,a) D3DCOLOR_ARGB(a,r,g,b)',
           '#define D3DCOLOR_XRGB(r,g,b) D3DCOLOR_ARGB(0xff,r,g,b)',
           'typedef int HRESULT;']
    for line in read('tools/d3d9_enums.txt').splitlines():
        s = line.strip()
        if not s or s.startswith('#') or s.startswith('//'):
            continue
        if s.startswith('ENUM '):
            out.append('enum {')
        elif s.startswith('DEFINE '):
            _, name, value = s.split(' ', 2)
            out.append('#define %s %s' % (name, value))
        else:
            out.append('    ' + s + ',')
    # close each enum block: an ENUM line opens one and the next opener or the end closes it
    text = '\n'.join(out)
    blocks = text.split('enum {\n')
    text = blocks[0] + ''.join('enum {\n' + b.rstrip().rstrip(',') + '\n};\n' for b in blocks[1:])
    return text


def params(args):
    """Split an argument list into (declaration, name) pairs.

    The table writes some arguments with a type and no name (`D3DLIGHT9*`), which a prototype
    tolerates and a method body cannot: a body has to pass them on by name. Those get a positional
    name, so the C++ methods below read `SetLight(DWORD a0, D3DLIGHT9* a1)` where the vtable says
    `DWORD, D3DLIGHT9*` - the same call, spelled the way a method declaration needs.
    """
    out = []
    for i, p in enumerate(a for a in args.split(',') if a.strip()):
        p = ' '.join(p.split())
        toks = p.split(' ')
        # A parameter has a name unless the last token is still the type - `CONST D3DMATRIX*` and
        # `D3DLIGHT9*` are unnamed in the table, while `CONST D3DMATRIX* pMatrix` is not.
        if len(toks) == 1 or toks[-1].endswith('*'):
            out.append(('%s a%d' % (p, i), 'a%d' % i))
        else:
            # `D3DMATRIX *pMatrix` and `D3DMATRIX* pMatrix` both name the parameter pMatrix
            out.append((p, toks[-1].lstrip('*')))
    return out


# Direct3D 9's interfaces inherit in C++, and the base interfaces are the ones a *parameter* names:
# SetTexture takes an IDirect3DBaseTexture9*, SetStreamSource an IDirect3DVertexBuffer9*, and a program
# passes the derived type to both. The table holds only the interfaces the runtime answers, so a base
# is declared here as the longest method prefix its derived interfaces share - that prefix is what the
# inheritance means at the vtable level - and every derived interface widens to it.
BASES = {
    'IDirect3DResource9': ['IDirect3DVertexBuffer9', 'IDirect3DIndexBuffer9', 'IDirect3DSurface9'],
    'IDirect3DBaseTexture9': ['IDirect3DTexture9', 'IDirect3DVolumeTexture9', 'IDirect3DCubeTexture9'],
}


def bases(ifaces):
    """The base interfaces, as shared prefixes of their derived interfaces."""
    have = dict(ifaces)
    out = []
    for base, members in BASES.items():
        sigs = [have[m] for m in members if m in have]
        if not sigs:
            continue
        prefix = []
        for i in range(min(len(s) for s in sigs)):
            if all(s[i] == sigs[0][i] for s in sigs):
                prefix.append(sigs[0][i])
            else:
                break
        if prefix:
            out.append((base, prefix, [m for m in members if m in have]))
    return out


def iface_body(name, meths, out, parent=None):
    """One interface: its vtable, then the struct a C++ program calls methods on.

    In C the interface is a flat struct whose first member is the vtable pointer, which is the whole
    ABI. In C++ it inherits its COM base, because that is how a program gets from an
    `IDirect3DTexture9 *` to the `IDirect3DBaseTexture9 *` that `SetTexture` takes - a user-defined
    conversion cannot do that for a pointer, only inheritance can. The base holds the vtable pointer
    in both languages and nothing else is in the object, so the layout is the same either way.
    """
    out.append('typedef struct %sVtbl {' % name)
    for ret, meth, args in meths:
        a = ('%s *This' % name) + (', ' + args if args else '')
        out.append('    %s (STDMETHODCALLTYPE *%s)(%s);' % (ret, meth, a))
    out.append('} %sVtbl;' % name)
    if parent:
        out.append('#ifdef __cplusplus')
        out.append('struct %s : public %s {' % (name, parent))
        out.append('#else')
        out.append('struct %s {' % name)
        out.append('    %sVtbl *lpVtbl;' % name)
        out.append('#endif')
    else:
        out.append('struct %s {' % name)
        out.append('    %sVtbl *lpVtbl;' % name)


def methods(name, meths, out):
    out.append('#ifdef __cplusplus')
    # C++ sees the interface a program was written against: `dev->Clear(...)`, not `lpVtbl->Clear`.
    # Third party Direct3D 9 code is C++, and every one of those calls is a method call on the
    # interface, so a header that only offered `lpVtbl` could not compile a real program at all. The
    # cast is there because a derived interface inherits its base's pointer and still needs its own
    # table to reach its own slots.
    for ret, meth, args in meths:
        ps = params(args)
        decl = ', '.join(d for d, _ in ps) if ps else 'void'
        names = ', '.join(n for _, n in ps)
        call = '((%sVtbl *)lpVtbl)->%s(this%s)' % (name, meth, (', ' + names) if names else '')
        body = ('return %s;' % call) if ret.strip() != 'void' else ('%s;' % call)
        out.append('    %s %s(%s) { %s }' % (ret, meth, decl, body))
    out.append('#endif')
    out.append('};')
    out.append('')


def ifaces_decl(ifaces):
    bs = bases(ifaces)
    out = ['/* The interfaces: every method in vtable order, with its real signature. */',
           '#define STDMETHODCALLTYPE']
    for name, _ in ifaces:
        out.append('typedef struct %s %s;' % (name, name))
    for base, _, _ in bs:
        out.append('typedef struct %s %s;' % (base, base))
    for base, prefix, members in bs:
        cand = max((x for x in bs if x[0] != base and x[1] and prefix[:len(x[1])] == x[1]), key=lambda x: len(x[1]), default=None)
        parent = cand[0] if cand else None
        out.append('')
        out.append('/* %s: the slots %s share, in vtable order. */' % (base, ', '.join(members)))
        iface_body(base, prefix, out, parent)
        methods(base, prefix, out)
    for name, meths in ifaces:
        # the longest matching prefix is the real base: BaseTexture9 is also a Resource9, but a
        # texture is a texture, and the chain has to reach both.
        parent = max((x for x in bs if x[1] and meths[:len(x[1])] == x[1]), key=lambda x: len(x[1]), default=None)
        parent = parent[0] if parent else None
        out.append('')
        iface_body(name, meths, out, parent)
        methods(name, meths, out)
    out.append('#ifndef DAISY_WIN32_DECL_D3D9')
    # the DLL's own export, declared the way d3d9.h does: C linkage, or C++ would look for a mangled
    # name no import library has
    out.append('#ifdef __cplusplus')
    out.append('extern "C" {')
    out.append('#endif')
    out.append('__declspec(dllimport) IDirect3D9 *__stdcall Direct3DCreate9(UINT SDKVersion);')
    out.append('#ifdef __cplusplus')
    out.append('}')
    out.append('#endif')
    out.append('#endif')
    return '\n'.join(out)


def gen():
    ifaces = api()
    head = read('tests/linux/d3d9/d3d9_head.h')
    return head + '\n/* everything below is generated by tools/gen_d3d9_h.py */\n' + consts() + '\n\n' + ifaces_decl(ifaces) + '\n'


def main():
    text = gen()
    if '--check' in sys.argv:
        have = open(OUT).read() if os.path.exists(OUT) else ''
        if have != text:
            print('FAIL  tests/linux/d3d9/d3d9.h is stale: run python3 -I tools/gen_d3d9_h.py')
            return 1
        print('ok    d3d9.h matches tools/d9v_api.txt')
        return 0
    with open(OUT, 'w') as f:
        f.write(text)
    print('wrote %s' % os.path.relpath(OUT, ROOT))
    return 0


if __name__ == '__main__':
    sys.exit(main())
