#!/usr/bin/env python3
"""Discover non-native 64-bit Windows DLL dependencies for a PE executable in topological order."""
import argparse
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'pe2mac'))
from pe64 import PE64  # noqa: E402

NATIVE_DLLS = {
    'kernel32.dll', 'kernelbase.dll', 'ntdll.dll', 'msvcrt.dll', 'ucrtbase.dll',
    'user32.dll', 'gdi32.dll', 'shell32.dll', 'advapi32.dll', 'ole32.dll',
    'oleaut32.dll', 'shlwapi.dll', 'version.dll', 'winmm.dll', 'psapi.dll',
    'iphlpapi.dll', 'bcrypt.dll', 'ws2_32.dll', 'wsock32.dll', 'comdlg32.dll',
    'dsound.dll', 'xinput1_4.dll', 'xinput1_3.dll', 'combase.dll',
    'secur32.dll', 'security.dll', 'shfolder.dll', 'mpr.dll',
}
NATIVE_PREFIXES = ('api-ms-win-', 'ext-ms-win-')


def is_native(name_lower):
    return name_lower in NATIVE_DLLS or name_lower.startswith(NATIVE_PREFIXES)


def build_dir_map(directory):
    mapping = {}
    if not directory or not os.path.isdir(directory):
        return mapping
    # Deterministic lookup; prefer exact lowercase when duplicate-cased names exist (e.g. comctl32.dll + COMCTL32.dll).
    for entry in sorted(os.listdir(directory)):
        full = os.path.join(directory, entry)
        if not os.path.isfile(full):
            continue
        low = entry.lower()
        if low not in mapping or entry == low:
            mapping[low] = full
    return mapping


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('exe', help='Path to target PE64 executable')
    ap.add_argument('--msys2', default='', help='Fallback directory for msys2/mingw64 DLLs')
    ap.add_argument('--extra-dlls', default='', help='Space-separated extra DLLs to include')
    ap.add_argument('--gui', action='store_true', help='Treat missing comctl32.dll as natively provided')
    args = ap.parse_args()

    exe_path = os.path.realpath(args.exe)
    exe_dir = os.path.dirname(exe_path)
    exe_map = build_dir_map(exe_dir)
    msys_map = build_dir_map(args.msys2)

    seen = set()
    missing_noted = set()
    order = []

    def resolve_dll(low_name, exe_only=False):
        if low_name in exe_map:
            return exe_map[low_name]
        if not exe_only and low_name in msys_map:
            return msys_map[low_name]
        return None

    def is_pe64(path):
        try:
            p = PE64(path)
            return p.is64 and p.machine == 0x8664
        except Exception:
            return False

    def visit(path, key, is_root=False):
        if key in seen:
            return
        seen.add(key)

        try:
            p = PE64(path)
            raw_lower = p.b.lower()
            imports = p.imports()
        except Exception:
            if not is_root:
                order.append(path)
            return

        imp_dlls = []
        seen_imp = set()
        for dll, _ in imports:
            low = dll.lower()
            if low not in seen_imp:
                seen_imp.add(low)
                imp_dlls.append((dll, low))

        for orig_name, low in imp_dlls:
            if is_native(low):
                continue
            if low == 'comctl32.dll':
                cand = resolve_dll(low, exe_only=True)
                if cand and is_pe64(cand):
                    visit(cand, low)
                elif not args.gui and low not in missing_noted:
                    missing_noted.add(low)
                    print(f'note: {orig_name} not found; its functions stay missing stubs', file=sys.stderr)
                continue
            cand = resolve_dll(low)
            if cand:
                if is_pe64(cand):
                    visit(cand, low)
            elif low not in missing_noted:
                missing_noted.add(low)
                print(f'note: {orig_name} not found; its functions stay missing stubs', file=sys.stderr)

        # Sibling DLLs referenced by name (ASCII or UTF-16LE) for LoadLibrary at run time.
        for low, cand in sorted(exe_map.items()):
            if not low.endswith('.dll') or low in seen or is_native(low):
                continue
            if os.path.realpath(cand) == exe_path:
                continue
            if low.encode('ascii', 'ignore') in raw_lower or low.encode('utf-16le') in raw_lower:
                if is_pe64(cand):
                    visit(cand, low)

        if not is_root:
            order.append(path)

    visit(exe_path, os.path.basename(exe_path).lower(), is_root=True)

    for dll in args.extra_dlls.split():
        low = dll.lower()
        if low in seen or is_native(low):
            continue
        cand = resolve_dll(low)
        if cand:
            if is_pe64(cand):
                visit(cand, low)
        elif low not in missing_noted:
            missing_noted.add(low)
            print(f'note: {dll} not found; it stays missing at run time', file=sys.stderr)

    for path in order:
        print(path)


if __name__ == '__main__':
    main()
