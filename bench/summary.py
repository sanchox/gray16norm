import csv
import statistics
import sys

ORDER = ["predma", "orig", "cur", "nodma", "q8", "norm16"]


def main():
    rows = list(csv.DictReader(open(sys.argv[1])))
    data = {}
    for r in rows:
        data.setdefault(r["config"], {}).setdefault(r["variant"], []).append(
            float(r["ms_per_frame"]))
    seen = list(dict.fromkeys(r["variant"] for r in rows))
    variants = [v for v in ORDER if v in seen] + [v for v in seen if v not in ORDER]
    print("Median ms per frame (1920x1080), min..max in brackets\n")
    print("| config | " + " | ".join(variants) + " |")
    print("|---|" + "---|" * len(variants))
    for config, per_variant in data.items():
        cells = []
        for v in variants:
            x = per_variant[v]
            cells.append(f"{statistics.median(x):.3f} ({min(x):.2f}..{max(x):.2f})")
        print(f"| {config} | " + " | ".join(cells) + " |")


if __name__ == "__main__":
    main()
