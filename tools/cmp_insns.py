"""Compare instruction sequences: our .obj disassembly vs orig DLL range.

Calls/jumps are compared by target address (orig) vs target symbol (ours), so
we normalise both sides to a canonical text.
"""
import os
import re
import subprocess
import sys

OBJ = sys.argv[1]
LO = int(sys.argv[2], 16)
HI = int(sys.argv[3], 16)
SKIPS = []
for a in sys.argv[4:]:
    s, e = a.split('-')
    SKIPS.append((int(s, 16), int(e, 16)))

DUMPBIN = r"C:/Program Files/Microsoft Visual Studio/18/Enterprise/VC/Tools/MSVC/14.44.35207/bin/Hostx86/x86/dumpbin.exe"
line_re = re.compile(r'^\s*([0-9A-F]{8}):\s+((?:[0-9A-F]{2}\s)+)\s*([a-z][a-z0-9]*)\s*(.*)$')


def norm(mn, ops):
    ops = ops.replace('ds:[10037D30h]', 'flt_one').replace('[10037D30h]', 'flt_one')
    ops = re.sub(r'\s*,\s*', ', ', ops).strip()
    return mn + (' ' + ops if ops else '')


def parse_text(text):
    out = []
    for raw in text.splitlines():
        m = line_re.match(raw.rstrip())
        if m:
            out.append((int(m.group(1), 16), norm(m.group(3), m.group(4).strip())))
    return out


ours = parse_text(subprocess.run([DUMPBIN, '/nologo', '/disasm', OBJ],
                                 capture_output=True, text=True).stdout)
orig_dll = os.environ.get('BINK_ORIG_DLL', 'binkw32_1.0q.dll')
orig = [x for x in parse_text(subprocess.run([DUMPBIN, '/nologo', '/disasm',
                                              orig_dll],
                                             capture_output=True, text=True).stdout)
        if LO <= x[0] < HI and not any(s <= x[0] < e for s, e in SKIPS)]

print('ours=%d orig=%d' % (len(ours), len(orig)))
bad = 0
for i in range(min(len(ours), len(orig))):
    a, b = ours[i][1], orig[i][1]
    # normalise branch/call target addresses on the orig side to fn_XXXX
    def canon(s):
        mn = s.split(' ', 1)[0]
        if re.match(r'^(call|j\w+|loop\w*)$', mn):
            return mn
        s = re.sub(r'\b(?:fn_)?([0-9A-F]{8})\b', lambda m: 'T(' + m.group(1) + ')', s)
        return s
    if canon(a) != canon(b):
        bad += 1
        if bad <= 20:
            print('%08X ours: %-40s orig: %s' % (orig[i][0], a, b))
print('mismatching instructions: %d' % bad)
