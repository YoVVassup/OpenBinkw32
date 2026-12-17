"""Compare instruction sequences: our .obj disassembly vs orig DLL range.

Calls/jumps are compared by target address (orig) vs target symbol (ours), so
we normalise both sides to a canonical text.

Usage:
    python tools/cmp_insns.py OBJ LO HI [SKIP-SKIP ...] [--bytes] [--dumpbin PATH]

OBJ is an object file from our build. LO and HI are hex addresses in the
original DLL. Each SKIP is a hex address range "start-end" excluded from the
DLL side. dumpbin.exe is taken from --dumpbin, the DUMPBIN environment
variable, PATH, or the latest Visual Studio installation.

With --bytes the tool also compares raw instruction bytes. Bytes covered by
text-section relocations and the displacement field of direct branches/calls
are excluded, because the linker or code layout sets them. All other bytes
must match the original DLL exactly.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys

LINE_RE = re.compile(
    r'^\s*([0-9A-F]{8}):\s+((?:[0-9A-F]{2}\s)+)\s*([a-z][a-z0-9]*)\s*(.*?)\s*$'
)
CONT_RE = re.compile(r'^\s+((?:[0-9A-F]{2}\s*)+)\s*$')
BRANCH_RE = re.compile(r'^(?:call|j\w+|loop\w*)$')
RELOC_SIZES = {
    'REL32': 4, 'DIR32': 4, 'REL16': 2, 'DIR16': 2, 'REL8': 1, 'DIR8': 1,
    'SECREL': 4, 'SECTION': 2,
}


def find_dumpbin(explicit):
    candidates = [explicit, os.environ.get('DUMPBIN')]
    for candidate in candidates:
        if not candidate:
            continue
        path = shutil.which(candidate)
        if path:
            return path
        if os.path.isfile(candidate):
            return candidate
    found = shutil.which('dumpbin')
    if found:
        return found
    program_files = [
        os.environ.get('ProgramFiles(x86)', ''),
        os.environ.get('ProgramFiles', ''),
    ]
    vswhere = None
    for base in program_files:
        if not base:
            continue
        path = os.path.join(base, 'Microsoft Visual Studio', 'Installer', 'vswhere.exe')
        if os.path.isfile(path):
            vswhere = path
            break
    if vswhere:
        try:
            install = subprocess.run(
                [vswhere, '-latest', '-products', '*', '-property', 'installationPath'],
                capture_output=True, text=True).stdout.strip()
        except OSError:
            install = ''
        if install:
            msvc = os.path.join(install, 'VC', 'Tools', 'MSVC')
            if os.path.isdir(msvc):
                for version in sorted(os.listdir(msvc), reverse=True):
                    for host in ('Hostx64', 'Hostx86'):
                        path = os.path.join(msvc, version, 'bin', host, 'x86', 'dumpbin.exe')
                        if os.path.isfile(path):
                            return path
    sys.exit('dumpbin.exe not found; set DUMPBIN, pass --dumpbin, or put dumpbin on PATH')


def run_dumpbin(dumpbin, args):
    result = subprocess.run([dumpbin, '/nologo'] + args,
                            capture_output=True, text=True)
    if result.returncode != 0:
        sys.exit('dumpbin failed:\n%s' % result.stderr.strip())
    return result.stdout


def norm(mn, ops):
    ops = ops.replace('ds:[10037D30h]', 'flt_one').replace('ds:[10037D38h]', 'flt_half')
    ops = ops.replace('[10037D30h]', 'flt_one').replace('[10037D38h]', 'flt_half')
    ops = ops.replace('[flt_one]', 'flt_one').replace('[flt_half]', 'flt_half')
    ops = ops.replace('ds:', '')
    # Strip leading zeros in hex constants: 00000080h -> 80h.
    ops = re.sub(r'\b0+([0-9A-Fa-f]+)h\b', lambda m: m.group(1) + 'h', ops)
    # Drop zero displacement terms: [eax*4+00000000h] -> [eax*4].
    ops = re.sub(r'[+\-]0h\b', '', ops)
    ops = re.sub(r'\s*,\s*', ', ', ops).strip()
    return mn + (' ' + ops if ops else '')


def parse_disasm(text):
    out = []
    pending = None
    for raw in text.splitlines():
        line = raw.rstrip()
        m = LINE_RE.match(line)
        if m:
            rec = {
                'addr': int(m.group(1), 16),
                'bytes': [int(x, 16) for x in m.group(2).split()],
                'mn': m.group(3),
                'ops': m.group(4).strip(),
            }
            out.append(rec)
            pending = rec
            continue
        if pending is not None:
            c = CONT_RE.match(line)
            if c:
                pending['bytes'].extend(int(x, 16) for x in c.group(1).split())
            pending = None
    return out


def find_text_section(dumpbin, obj):
    text = run_dumpbin(dumpbin, ['/headers', obj])
    m = re.search(r'SECTION HEADER #(\d+)\s+(\S+) name', text)
    for m in re.finditer(r'SECTION HEADER #(\d+)\s+(\S+) name', text):
        if m.group(2).startswith('.text'):
            return int(m.group(1))
    return None


def text_relocations(dumpbin, obj, section_index):
    if section_index is None:
        return set()
    text = run_dumpbin(dumpbin, ['/relocations', obj])
    positions = set()
    in_block = False
    for line in text.splitlines():
        m = re.match(r'^RELOCATIONS #(\d+)', line)
        if m:
            in_block = int(m.group(1)) == section_index
            continue
        if not in_block:
            continue
        m = re.match(r'^\s*([0-9A-F]{8})\s+([A-Z0-9]+)\s+', line)
        if m:
            offset = int(m.group(1), 16)
            size = RELOC_SIZES.get(m.group(2), 4)
            positions.update(range(offset, offset + size))
    return positions


def branch_mask(rec):
    b = rec['bytes']
    mn = rec['mn']
    n = len(b)
    mask = set()
    if mn == 'call' and b and b[0] == 0xE8 and n >= 5:
        mask.update(range(n - 4, n))
    elif mn == 'jmp':
        if b and b[0] == 0xE9 and n >= 5:
            mask.update(range(n - 4, n))
        elif b and b[0] == 0xEB and n >= 2:
            mask.add(n - 1)
    elif mn.startswith('j'):
        if n >= 6 and b[0] == 0x0F and 0x80 <= b[1] <= 0x8F:
            mask.update(range(n - 4, n))
        elif b and 0x70 <= b[0] <= 0x7F:
            mask.add(n - 1)
    elif mn.startswith('loop') or mn in ('jecxz', 'jcxz'):
        if n >= 2:
            mask.add(n - 1)
    return mask


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('obj')
    parser.add_argument('lo')
    parser.add_argument('hi')
    parser.add_argument('skips', nargs='*')
    parser.add_argument('--bytes', action='store_true',
                        help='also compare raw instruction bytes')
    parser.add_argument('--allow-text-mismatches', type=int, default=0,
                        help='tolerate up to N text instruction mismatches')
    parser.add_argument('--allow-byte-mismatches', type=int, default=0,
                        help='tolerate up to N byte mismatches (with --bytes)')
    parser.add_argument('--dumpbin', help='path to dumpbin.exe')
    args = parser.parse_args()

    dumpbin = find_dumpbin(args.dumpbin)
    lo, hi = int(args.lo, 16), int(args.hi, 16)
    skips = []
    for a in args.skips:
        s, e = a.split('-')
        skips.append((int(s, 16), int(e, 16)))

    orig_dll = os.environ.get('BINK_ORIG_DLL', 'binkw32_1.0q.dll')
    ours = parse_disasm(run_dumpbin(dumpbin, ['/disasm', args.obj]))
    orig = [r for r in parse_disasm(run_dumpbin(dumpbin, ['/disasm', orig_dll]))
            if lo <= r['addr'] < hi
            and not any(s <= r['addr'] < e for s, e in skips)]

    print('ours=%d orig=%d' % (len(ours), len(orig)))
    bad = abs(len(ours) - len(orig))

    def canon(rec):
        s = norm(rec['mn'], rec['ops'])
        mn = s.split(' ', 1)[0]
        if BRANCH_RE.match(mn):
            return mn
        s = re.sub(r'\b(?:fn_)?([0-9A-F]{8})\b',
                   lambda m: 'T(' + m.group(1) + ')', s)
        return s

    text_bad = 0
    for i in range(min(len(ours), len(orig))):
        a, b = canon(ours[i]), canon(orig[i])
        if a != b:
            text_bad += 1
            if text_bad <= 20:
                print('%08X ours: %-40s orig: %s' % (orig[i]['addr'], a, b))
    print('mismatching instructions: %d' % (bad + text_bad))
    total_bad = bad + text_bad

    if args.bytes:
        reloc = text_relocations(dumpbin,
                                 args.obj,
                                 find_text_section(dumpbin, args.obj))
        byte_bad = 0
        for i in range(min(len(ours), len(orig))):
            o, g = ours[i], orig[i]
            if len(o['bytes']) != len(g['bytes']):
                byte_bad += 1
                if byte_bad <= 20:
                    print('%08X bytes length ours=%d orig=%d (%s)' %
                          (g['addr'], len(o['bytes']), len(g['bytes']), o['mn']))
                continue
            ignored = branch_mask(o)
            ignored.update(pos - o['addr'] for pos in reloc
                           if o['addr'] <= pos < o['addr'] + len(o['bytes']))
            diffs = [j for j in range(len(o['bytes']))
                     if j not in ignored and o['bytes'][j] != g['bytes'][j]]
            if diffs:
                byte_bad += 1
                if byte_bad <= 20:
                    print('%08X bytes ours: %-24s orig: %-24s (%s)' %
                          (g['addr'],
                           ' '.join('%02X' % x for x in o['bytes']),
                           ' '.join('%02X' % x for x in g['bytes']),
                           norm(o['mn'], o['ops'])))
        print('mismatching instruction bytes: %d' % byte_bad)

    text_mismatches = bad + text_bad
    failed = text_mismatches > args.allow_text_mismatches
    if args.bytes:
        failed = failed or (byte_bad > args.allow_byte_mismatches)
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
