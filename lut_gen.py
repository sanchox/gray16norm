"""Generate the GRAY16 to RGB LUT headers from the palette tables.

palettes/NAME.txt holds the 256 colors of a palette (8-bit sRGB) and its
license. The LUT maps a 16-bit value v to the color min(v * 256 // 65535,
255): the color that matplotlib gives for v / 65535. Python 3 only; no
other package.

Usage:
  python3 lut_gen.py --all               write all headers
  python3 lut_gen.py --palette NAME      write one header
  python3 lut_gen.py --update-palettes   write the colors in palettes/ from
                                         matplotlib 3.3 or later (NumPy too)
"""

import argparse
import os

HERE = os.path.dirname(os.path.abspath(__file__))
PALETTE_DIR = os.path.join(HERE, "palettes")

# palette name -> (header file, C symbol)
PALETTES = {
    "turbo": ("gray16_to_rgb_lut.h", "gray16_to_rgb"),
    "viridis": ("gray16_to_rgb_lut_viridis.h", "gray16_to_rgb_viridis"),
    "magma": ("gray16_to_rgb_lut_magma.h", "gray16_to_rgb_magma"),
    "jet": ("gray16_to_rgb_lut_jet.h", "gray16_to_rgb_jet"),
    "prism": ("gray16_to_rgb_lut_prism.h", "gray16_to_rgb_prism"),
}


def palette_path(name, palette_dir=PALETTE_DIR):
    return os.path.join(palette_dir, name + ".txt")


def read_palette(name, palette_dir=PALETTE_DIR):
    """The 256 colors of a palette, a list of (r, g, b)"""
    path = palette_path(name, palette_dir)
    colors = []
    with open(path) as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            rgb = tuple(int(x) for x in line.split())
            if len(rgb) != 3 or not all(0 <= c <= 255 for c in rgb):
                raise SystemExit(f"{path}: bad color: {line}")
            colors.append(rgb)
    if len(colors) != 256:
        raise SystemExit(f"{path}: {len(colors)} colors, not 256")
    return colors


def lut(name):
    """The 65536 colors of the LUT"""
    colors = read_palette(name)
    return [colors[min(v * 256 // 65535, 255)] for v in range(65536)]


def generate_one(name, filename, symbol):
    rows = lut(name)
    with open(filename, "w") as f:
        f.write("#pragma once\n\n")
        f.write("#include <stdint.h>\n\n")
        f.write(f"static const uint8_t {symbol}[65536][3] = {{\n")
        for i, (r, g, b) in enumerate(rows):
            f.write(f"    /* {i:5d} */ {{ {r:3d}, {g:3d}, {b:3d} }},\n")
        f.write("};\n")


def matplotlib_palette(name):
    """The 256 colors of a matplotlib colormap, as 8-bit values"""
    import matplotlib
    import matplotlib.cm
    import numpy as np

    registry = getattr(matplotlib, "colormaps", None)
    cmap = registry[name] if registry is not None else \
        matplotlib.cm.get_cmap(name)
    if cmap.N != 256:
        raise SystemExit(f"matplotlib {name}: {cmap.N} colors, not 256")
    rgb = (cmap(np.arange(256))[:, :3] * 255.0 + 0.5).astype(np.uint8)
    return [tuple(int(c) for c in row) for row in rgb]


def update_palettes(palette_dir=PALETTE_DIR):
    """Write the colors of the palette files from matplotlib. The comment
    lines (license and source) stay."""
    for name in PALETTES:
        path = palette_path(name, palette_dir)
        with open(path) as f:
            comments = [line for line in f if line.startswith("#")]
        with open(path, "w") as f:
            f.writelines(comments)
            for r, g, b in matplotlib_palette(name):
                f.write(f"{r} {g} {b}\n")


def main():
    parser = argparse.ArgumentParser(
        description="Generate GRAY16->RGB LUT headers")
    parser.add_argument("--palette", "-p", default="turbo",
                        help="Palette name: turbo (default), viridis, magma, "
                        "jet, prism; alias: virdis->viridis")
    parser.add_argument("--all", action="store_true",
                        help="Generate headers for all palettes (turbo, "
                        "viridis, magma, jet, prism)")
    parser.add_argument("--update-palettes", action="store_true",
                        help="Write the colors in palettes/ from matplotlib")
    args = parser.parse_args()

    if args.update_palettes:
        update_palettes()
        return
    if args.all:
        for name, (filename, symbol) in PALETTES.items():
            generate_one(name, filename, symbol)
        return

    pal = (args.palette or "turbo").lower()
    if pal == "virdis":
        pal = "viridis"

    if pal not in PALETTES:
        raise SystemExit(f"Unknown palette: {args.palette}")
    generate_one(pal, *PALETTES[pal])


if __name__ == "__main__":
    main()
