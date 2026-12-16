"""Summarize bench/layout.sh results.

Usage: layout_summary.py LAYOUT_CSV BUILDS_TXT

For each config: one row per ref, one column per pad, median time per
frame. The last columns give the spread over pads (max / min of the
medians) and the identical-code check (one object hash per ref).
"""

import csv
import statistics
import sys


def main():
    rows = list(csv.DictReader(open(sys.argv[1])))
    builds = [l.split() for l in open(sys.argv[2]).read().splitlines()[1:]]
    md5 = {b[0].rsplit("-p", 1)[0]: b[3] for b in builds}
    addr = {(b[0], b[1]): int(b[2]) for b in builds}

    med = {}
    for r in rows:
        med.setdefault((r["config"], r["variant"]), []).append(
            float(r["ms_per_frame"]))
    med = {k: statistics.median(v) for k, v in med.items()}
    refs = list(dict.fromkeys(v.rsplit("-p", 1)[0] for _, v in med))
    pads = sorted({int(v.rsplit("-p", 1)[1]) for _, v in med})
    configs = list(dict.fromkeys(c for c, _ in med))

    for c in configs:
        print(f"### {c}: median ms per frame by pad (bytes)\n")
        print("| ref | " + " | ".join(str(p) for p in pads) +
              " | max/min over pads | objects md5 |")
        print("|---|" + "---|" * (len(pads) + 2))
        for ref in refs:
            vals = [med[(c, f"{ref}-p{p}")] for p in pads]
            print(f"| {ref} | " + " | ".join(f"{v:.3f}" for v in vals) +
                  f" | {max(vals) / min(vals):.3f} | {md5[ref]} |")
        print()

    print("### transform_frame address mod 64 by pad\n")
    print("| ref | " + " | ".join(str(p) for p in pads) + " |")
    print("|---|" + "---|" * len(pads))
    for ref in refs:
        cells = [str(addr.get((f"{ref}-p{p}", "gst_gray16norm_transform_frame"),
                              "-")) for p in pads]
        print(f"| {ref} | " + " | ".join(cells) + " |")


if __name__ == "__main__":
    main()
