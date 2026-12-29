#!/usr/bin/env python3
"""Summarize an xperf CPU profile by openbinkw32 module/kernel category.

Input is the text output of:
    xperf -i trace.etl -symbols -a profile -detail
with _NT_SYMBOL_PATH pointing at the folder that holds binkw32.pdb and
_NT_SYMCACHE_PATH pointing at a writable cache folder.

Usage:
    summarize_xperf.py <profile.txt> [--process bench_decode.exe]
                                  [--top N]
"""
import argparse
import re
import sys
from collections import defaultdict

ROW_RE = re.compile(r'^\s*(.*?)\s*\(\s*\d+\)\s*,\s*(\d+)\s*,\s*'
                    r'([0-9.]+)\s*,\s*(.*?)\s*$')


def categorise(module, func):
    m = module.lower()
    f = func.lower()
    if m != 'binkw32.dll':
        return 'system'
    if f.startswith('read_tree') or f.startswith('bink_huff'):
        return 'bink_huffman'
    if f.startswith('blit_') or f.startswith('bink_blit'):
        return 'bink_blit'
    if ('rdft' in f or f.startswith('bitrv2') or f.startswith('cft')
            or f.startswith('rftf') or f.startswith('rftb')
            or f.startswith('makewt') or f.startswith('makect')):
        return 'bink_rdft'
    if f.startswith('bink_audio') or 'audio' in f or f.startswith('pcm'):
        return 'bink_audio'
    if (f.startswith('read_') or f.startswith('copy_block')
            or f.startswith('copy_skip') or f.startswith('scale_block')
            or f.startswith('bink_idct') or f.startswith('unquantize')
            or f.startswith('bink_decode_plane')
            or f.startswith('bink_video_decoder')
            or f.startswith('bink_do_frame')
            or f in ('memcpy', 'memset', 'memmove')):
        return 'bink_video_decoder'
    return 'other_binkw32'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('profile')
    ap.add_argument('--process', default='bench_decode.exe')
    ap.add_argument('--top', type=int, default=25)
    args = ap.parse_args()

    data = open(args.profile, 'rb').read().decode('utf-8', 'ignore')
    cat_weight = defaultdict(int)
    func_weight = defaultdict(int)
    total = 0
    matched = 0

    for line in data.splitlines():
        m = ROW_RE.match(line)
        if not m:
            continue
        proc, weight, _usage, symbol = m.groups()
        if args.process and args.process.lower() not in proc.lower():
            continue
        weight = int(weight)
        if '!' in symbol:
            module, func = symbol.split('!', 1)
        else:
            module, func = symbol, '?'
        module = module.strip().strip('"')
        func = func.strip().strip('"')
        cat_weight[categorise(module, func)] += weight
        func_weight[(module, func)] += weight
        total += weight
        matched += 1

    if total == 0:
        print(f'no samples for process {args.process!r} in {args.profile}',
              file=sys.stderr)
        return 1

    order = ['bink_huffman', 'bink_video_decoder', 'bink_blit',
             'bink_rdft', 'bink_audio', 'other_binkw32', 'system']
    print(f'process={args.process} rows={matched} total_weight={total}')
    print(f'{"category":20s} {"weight":>12s} {"share":>8s}')
    for cat in order:
        w = cat_weight.get(cat, 0)
        print(f'{cat:20s} {w:12d} {100.0 * w / total:7.2f}%')
    if args.top:
        print(f'\ntop {args.top} functions:')
        for (module, func), w in sorted(func_weight.items(),
                                        key=lambda kv: -kv[1])[:args.top]:
            print(f'{100.0 * w / total:7.2f}% {w:12d}  {module}!{func}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
