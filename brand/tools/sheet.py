"""Write an Atelier document (a contact sheet of mark variants) and an SVG
per variant. Usage: python3 sheet.py <atelier-dir> <svg-dir> [variant ...]"""
from __future__ import annotations

import json
import os
import sys

from geom import contrast, svg_d
import mark


def path_nodes(pieces, W, H, x, y, w, prefix):
    h = w * H / W
    return [{"id": f"{prefix}-{name}", "type": "path", "x": x, "y": y, "w": w, "h": h,
             "viewBox": [0, 0, W, H], "d": svg_d(shape), "fill": colour, "fillRule": "evenodd"}
            for name, shape, colour in pieces]


def sheet(variants, name, tile=(416, 336), cols=3, gap=16, margin=48):
    tw, th = tile
    rows_v = (len(variants) + cols - 1) // cols
    W = 2 * margin + cols * tw + (cols - 1) * gap
    H = 2 * margin + rows_v * 2 * th + (rows_v * 2 - 1) * gap
    layers = []
    for k, (key, p) in enumerate(variants):
        pieces, mw, mh = p[:3] if isinstance(p, tuple) else mark.build(p)
        col, row = k % cols, (k // cols) * 2
        for b, (bg, fg) in enumerate(((mark.BLACK, "#8A96A6"), ("#FFFFFF", "#56657B"))):
            gx = margin + col * (tw + gap)
            gy = margin + (row + b) * (th + gap)
            mwid = min(288, 222 * mw / mh)
            kids = [{"id": f"v{key}{'kw'[b]}-bg", "type": "rect", "x": 0, "y": 0, "w": tw, "h": th, "fill": bg}]
            kids += path_nodes(pieces, mw, mh, (tw - mwid) / 2, 40 + (222 - mwid * mh / mw) / 2, mwid, f"v{key}{'kw'[b]}")
            kids.append({"id": f"v{key}{'kw'[b]}-label", "type": "text", "x": 24, "y": th - 44, "w": tw - 48,
                         "h": 20, "text": p[3] if isinstance(p, tuple) else p.label, "font": "Space Grotesk", "size": 15, "weight": 500,
                         "color": fg, "tracking": 1.5, "transform": "upper"})
            layers.append({"id": f"v{key}{'kw'[b]}", "type": "group", "x": gx, "y": gy, "w": tw, "h": th,
                           "children": kids})
    return {"assets": {}, "canvas": {"background": "#E6EAF0", "w": W, "h": H}, "format": 2, "name": name,
            "page": 0, "pages": [{"id": "page1", "layers": layers, "name": "Page 1"}],
            "tokens": {"palette": {"steel": mark.STEEL, "blue": mark.BLUE, "navy": mark.NAVY,
                                   "ink": mark.INK, "paper": "#F5F7FA", "muted": "#56657B"}, "spacing": 8}}


def write_svg(pieces, W, H, path, bg=None):
    body = []
    if bg:
        body.append(f'<rect width="{W:.3f}" height="{H:.3f}" fill="{bg}"/>')
    for name, shape, colour in pieces:
        body.append(f'<path id="{name}" fill="{colour}" fill-rule="evenodd" d="{svg_d(shape)}"/>')
    with open(path, "w") as f:
        f.write(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W:.3f} {H:.3f}">\n  '
                + "\n  ".join(body) + "\n</svg>\n")


def export_doc(variants, name, width=330):
    """One mark per group, no background, for exact-size PNG exports."""
    layers, x = [], 32
    for key, p in variants:
        pieces, mw, mh = p if isinstance(p, tuple) else mark.build(p)
        h = width * mh / mw
        kids = path_nodes(pieces, mw, mh, 0, 0, width, f"m{key}")
        layers.append({"id": f"m{key}", "type": "group", "x": x, "y": 32, "w": width, "h": h, "children": kids})
        x += width + 32
    return {"assets": {}, "canvas": {"background": "#000000", "w": x, "h": 32 * 2 + 260}, "format": 2,
            "name": name, "page": 0, "pages": [{"id": "page1", "layers": layers, "name": "Page 1"}],
            "tokens": {"palette": {}, "spacing": 8}}


def write_doc(adir, doc):
    os.makedirs(os.path.join(adir, "assets"), exist_ok=True)
    with open(os.path.join(adir, "document.json"), "w") as f:
        json.dump(doc, f, indent=1)


def main():
    adir, sdir = sys.argv[1], sys.argv[2]
    table = {"refined": mark.REFINED, "final": {"F": mark.FINAL}}.get(sys.argv[3] if sys.argv[3:] else "", mark.VARIANTS)
    keys = list(table)
    variants = [(k, table[k]) for k in keys]
    if table is not mark.VARIANTS:
        write_doc(adir.replace(".atelier", " exports.atelier"),
                  export_doc(variants + [("S", mark.build_small())], "x"))
    name = os.path.basename(adir.rstrip("/")).removesuffix(".atelier")
    os.makedirs(os.path.join(adir, "assets"), exist_ok=True)
    with open(os.path.join(adir, "document.json"), "w") as f:
        if table is not mark.VARIANTS:
            small = mark.build_small() + ("S  Small mark, under 48 px",)
            json.dump(sheet(variants + [("S", small)], name, cols=len(variants) + 1), f, indent=1)
        else:
            json.dump(sheet(variants, name), f, indent=1)
    os.makedirs(sdir, exist_ok=True)
    for k, p in variants:
        pieces, W, H = mark.build(p)
        write_svg(pieces, W, H, os.path.join(sdir, f"variant-{k}.svg"), "#000000")
    for a, b in [(mark.NAVY, mark.STEEL), (mark.INK, mark.STEEL), (mark.WHITE, mark.STEEL),
                 (mark.WHITE, mark.NAVY), (mark.WHITE, mark.BLUE), (mark.NAVY, mark.BLUE),
                 (mark.STEEL, mark.BLACK), (mark.BLUE, mark.BLACK), (mark.NAVY, mark.BLACK),
                 (mark.STEEL, mark.WHITE), (mark.BLUE, mark.WHITE)]:
        print(f"contrast {a} on {b}: {contrast(a, b):.2f}")


if __name__ == "__main__":
    main()
