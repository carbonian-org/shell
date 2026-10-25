#!/usr/bin/python3 -I
"""compare.py REF.png NEW.png [--threshold PCT] [--mask X,Y,W,H]... [--diff OUT.png]
Exit 0 when at most PCT percent of the pixels (outside the masks) differ by more than 24 in any channel."""
import sys
from PIL import Image, ImageChops

def main(argv):
    ref, new = argv[0], argv[1]
    thr, masks, diff_out = 1.0, [], None
    i = 2
    while i < len(argv):
        if argv[i] == "--threshold": thr = float(argv[i + 1]); i += 2
        elif argv[i] == "--mask": masks.append([int(v) for v in argv[i + 1].split(",")]); i += 2
        elif argv[i] == "--diff": diff_out = argv[i + 1]; i += 2
        else: print("compare.py: bad argument", argv[i]); return 2
    a, b = Image.open(ref).convert("RGB"), Image.open(new).convert("RGB")
    if a.size != b.size:
        print(f"size differs: {a.size} vs {b.size}"); return 1
    d = ImageChops.difference(a, b).convert("L").point(lambda v: 255 if v > 24 else 0)
    for x, y, w, h in masks:
        d.paste(0, (x, y, x + w, y + h))
    if diff_out: d.save(diff_out)
    bad = sum(1 for v in d.getdata() if v)
    pct = 100.0 * bad / (a.size[0] * a.size[1])
    print(f"{pct:.3f}% of pixels differ (threshold {thr}%)")
    return 0 if pct <= thr else 1

sys.exit(main(sys.argv[1:]))
