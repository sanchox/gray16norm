"""Summarize bench/run.sh element results.

Usage: summary.py RESULTS_CSV BASELINE_VARIANT

For each config and variant: median time per frame with a 95% confidence
interval (order statistics), and the median of the per-round ratios to the
baseline variant with its 95% confidence interval.
"""

import csv
import math
import sys

ORDER = ["simd", "c", "base"]


def median_ci(values):
    s = sorted(values)
    n = len(s)
    med = s[n // 2] if n % 2 else (s[n // 2 - 1] + s[n // 2]) / 2
    half = 0.98 * math.sqrt(n)
    lo = max(0, math.floor(n / 2 - half))
    hi = min(n - 1, math.ceil(n / 2 + half) - 1)
    return med, s[lo], s[hi]


def main():
    path, baseline = sys.argv[1], sys.argv[2]
    rows = list(csv.DictReader(open(path)))
    times = {}
    for r in rows:
        key = (r["config"], r["variant"])
        times.setdefault(key, {})[r["run"]] = float(r["ms_per_frame"])
    configs = list(dict.fromkeys(r["config"] for r in rows))
    seen = list(dict.fromkeys(r["variant"] for r in rows))
    variants = [v for v in ORDER if v in seen] + [v for v in seen if v not in ORDER]

    print("Time per 1920x1080 frame in ms: median (95% CI). "
          f"Ratio: time / {baseline}, paired by round.\n")
    print("| config | " + " | ".join(
        f"{v} ms | {v} / {baseline}" for v in variants) + " |")
    print("|---|" + "---|---|" * len(variants))
    for c in configs:
        base = times[(c, baseline)]
        cells = []
        for v in variants:
            t = times[(c, v)]
            med, lo, hi = median_ci(list(t.values()))
            ratios = [t[k] / base[k] for k in t if k in base]
            rmed, rlo, rhi = median_ci(ratios)
            cells.append(f"{med:.3f} ({lo:.3f}..{hi:.3f})")
            cells.append(f"{rmed:.3f} ({rlo:.3f}..{rhi:.3f})")
        print(f"| {c} | " + " | ".join(cells) + " |")


if __name__ == "__main__":
    main()
