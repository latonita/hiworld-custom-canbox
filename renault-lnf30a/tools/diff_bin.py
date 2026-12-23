#!/usr/bin/env python3
"""Diff a built image against the stock reference; name the diverging functions.

  python tools/diff_bin.py build/jeep/app.bin reference/2782-H1N4LNF30A-230427.app.bin
  python tools/diff_bin.py ... --funcs      # per-function match table (worst first)
"""
import sys, os, bisect
BASE = 0x08002000
HERE = os.path.dirname(os.path.abspath(__file__))

def load_funcmap():
    p = os.path.join(HERE, 'funcmap.tsv')
    fm = []
    if os.path.exists(p):
        for ln in open(p, encoding='utf-8'):
            a, _, n = ln.partition('\t')
            try: fm.append((int(a, 16), n.strip()))
            except ValueError: pass
    fm.sort()
    return fm

def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    show_funcs = '--funcs' in sys.argv
    a = open(args[0], 'rb').read()
    b = open(args[1], 'rb').read()
    fm = load_funcmap()
    addrs = [x[0] for x in fm]
    def func_of(flash):
        i = bisect.bisect_right(addrs, flash) - 1
        return fm[i][1] if i >= 0 else '?'
    print("built : %6d bytes  %s" % (len(a), args[0]))
    print("stock : %6d bytes  %s" % (len(b), args[1]))
    n = min(len(a), len(b))
    diffs = [i for i in range(n) if a[i] != b[i]]
    if len(a) != len(b):
        print("!! SIZE DIFFERS by %+d bytes" % (len(a) - len(b)))
    if not diffs and len(a) == len(b):
        print("\n*** BYTE-IDENTICAL ***")
        return 0
    print("differing bytes: %d / %d  (%.3f%% match)" % (len(diffs), n, 100.0*(n-len(diffs))/n))
    if diffs:
        first = diffs[0]
        print("first diff: file 0x%X = flash 0x%08X  in  %s" % (first, BASE+first, func_of(BASE+first)))
        lo = max(0, first-8)
        print("  built:", a[lo:first+16].hex(' '))
        print("  stock:", b[lo:first+16].hex(' '))
    if show_funcs and fm:
        # per-function differing-byte counts
        from collections import Counter
        c = Counter(func_of(BASE+i) for i in diffs)
        print("\nfunctions with divergences (worst first):")
        for name, cnt in c.most_common(40):
            print("  %5d  %s" % (cnt, name))
    return 1

sys.exit(main())
