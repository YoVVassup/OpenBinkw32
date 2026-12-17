"""Generate src/cft_old.asm from dumpbin /disasm output.

Usage:
    python tools/dumpbin_to_masm.py dis.txt src/cft_old.asm LO HI [SKIP-SKIP ...]

LO and HI are hex addresses (inclusive start, exclusive end). Each SKIP is a
hex address range "start-end" excluded from the output. Calls to the excluded
bitrv2 and cftb1st ranges are mapped to the hand-written MASM symbols.
"""
import re
import sys

LINE_RE = re.compile(
    r'^\s*([0-9A-F]{8}):\s+((?:[0-9A-F]{2}\s)+)\s*([a-z][a-z0-9]*)\s*(.*?)\s*$'
)
TARGET_RE = re.compile(r'^([0-9A-F]{8})$')

FUNC_NAMES = {
    0x10024510: 'cftfsub',
    0x10024640: 'cftbsub',
    0x10024A40: 'cftmdl1',
    0x10024D50: 'cftf040',
    0x10024E40: 'cftmdl2',
    0x10024F80: 'cftx020',
    0x10024FE0: 'bitrv216',
    0x10025070: 'cftf1st',
    0x10026280: 'cftexp1',
    0x10026320: 'cftexp2',
    0x100263C0: 'cftrec1',
    0x10026630: 'cftrec2',
    0x10026900: 'cftrec3',
    0x10026D10: 'cftrec4',
    0x100272A0: 'cftrec0',
    0x10027340: 'cftfx41',
    0x100273E0: 'cftf161',
    0x100279E0: 'cftf162',
    0x100280E0: 'cftf081',
    0x10028310: 'cftf082',
    0x10028580: 'cftf040b',
    0x10028630: 'cftx020b',
    0x100286E0: 'bitrv216b',
}

PUBLIC_NAMES = {
    0x10024510: 'cftfsub_masm',
    0x10024640: 'cftbsub_masm',
}

SYMBOLS = {
    0x10024770: 'bitrv2_masm',
    0x10025970: 'cftb1st_masm',
}

BRANCH_MNEMONICS = re.compile(r'^(?:call|j[a-z]+|loop[a-z]*)$')


def parse_disasm(path):
    out = []
    with open(path, 'r', encoding='utf-8', errors='replace') as f:
        for raw in f:
            m = LINE_RE.match(raw.rstrip('\n'))
            if not m:
                continue
            addr = int(m.group(1), 16)
            mn = m.group(3)
            ops = re.sub(r',\s*', ', ', m.group(4).strip())
            out.append((addr, mn, ops))
    return out


def parse_range_arg(text):
    if '-' in text:
        lo, hi = text.split('-', 1)
        return int(lo, 16), int(hi, 16)
    v = int(text, 16)
    return v, v + 1


def main():
    if len(sys.argv) < 5:
        sys.exit('usage: dumpbin_to_masm.py dis.txt out.asm LO HI [SKIP-SKIP ...]')
    dis_path, out_path = sys.argv[1], sys.argv[2]
    lo, hi = int(sys.argv[3], 16), int(sys.argv[4], 16)
    skips = [parse_range_arg(a) for a in sys.argv[5:]]

    all_insns = parse_disasm(dis_path)
    insns = [
        (addr, mn, ops)
        for addr, mn, ops in all_insns
        if lo <= addr < hi and not any(s <= addr < e for s, e in skips)
    ]

    selected = {addr for addr, _, _ in insns}
    labels = set(FUNC_NAMES) & selected

    for _, mn, ops in insns:
        if not BRANCH_MNEMONICS.match(mn):
            continue
        m = TARGET_RE.match(ops)
        if m:
            target = int(m.group(1), 16)
            if target in selected:
                labels.add(target)

    def rewrite_ops(ops, mn):
        if BRANCH_MNEMONICS.match(mn):
            m = TARGET_RE.match(ops)
            if m:
                target = int(m.group(1), 16)
                if target in SYMBOLS:
                    return SYMBOLS[target]
                return 'fn_%08X' % target
        ops = ops.replace('ds:[10037D30h]', 'flt_one')
        ops = ops.replace('[10037D30h]', 'flt_one')
        return ops

    body = []
    for addr, mn, ops in insns:
        if addr in FUNC_NAMES:
            body.append('')
            body.append('; ---- %s (orig %08X) ----' % (FUNC_NAMES[addr], addr))
            if addr in PUBLIC_NAMES:
                body.append('PUBLIC %s' % PUBLIC_NAMES[addr])
                body.append('%s:' % PUBLIC_NAMES[addr])
        ops = rewrite_ops(ops, mn)
        if addr in labels:
            body.append('fn_%08X:' % addr)
        line = '    ' + mn.ljust(8)
        if ops:
            line += ' ' + ops
        body.append(line)

    args = ' '.join(sys.argv[3:])
    header = [
        '; ============================================================================',
        '; cft_old.asm - GENERATED, do not edit by hand',
        ';',
        '; Old-Ooura rdft butterfly kernels transcribed from binkw32 1.0q:',
        '; cftfsub/cftbsub and everything they recurse into (cftmdl1, cftf1st,',
        '; cftrec1-4, cftexp1/2, cftfx41, cftf081/082/161/162, small kernel bit-reversals).',
        '; Calls to 0x10024770 (bitrv2) and 0x10025970 (cftb1st) go to the hand',
        '; written src/bitrv2.asm and src/cftb1st.asm.',
        ';',
        '; Regenerate:',
        ';   dumpbin /nologo /disasm binkw32_1.0q.dll > dis.txt',
        ';   python tools/dumpbin_to_masm.py dis.txt src/cft_old.asm \\',
        ';          %s' % args,
        ';',
        '; Labels are fn_<address>; the comment above each entry names the routine',
        '; (FUNC_NAMES in the generator). Only cftfsub_masm / cftbsub_masm are public.',
        '; Check a regeneration with tools/cmp_insns.py (expect %d instructions).' % len(insns),
        '; ============================================================================',
        '.586',
        '.model flat, c',
        '',
        'EXTERN bitrv2_masm:PROC',
        'EXTERN cftb1st_masm:PROC',
        '',
        '.data',
        'ALIGN 4',
        'flt_one DD 3F800000h',
        '',
        '.code',
    ]
    text = '\n'.join(header + body + ['', 'END']) + '\n'
    with open(out_path, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)


if __name__ == '__main__':
    main()
