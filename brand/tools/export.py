"""Write the final mark's vector files and the Atelier documents the PNGs
are rendered from. Usage (from brand/tools):

    python3 export.py <brand-dir> <atelier-designs-dir>

Then render the PNGs in Atelier (see README "Rebuilding") and run
`python3 export.py --pack <brand-dir>` to build favicon.ico and check sizes.
"""
from __future__ import annotations

import json
import os
import sys

import mark
from geom import Line, bbox, flatten, poly, svg_d
from sheet import path_nodes, write_doc

R, A = mark.R, mark.A


def silhouette(d):
    """Outline of the two hexagons together (for one-colour versions)."""
    ca, cb = A, A + d
    dd = d * R / (4 * A)
    mid = (ca + cb) / 2
    pts = [(ca, 0), (mid, dd), (cb, 0), (cb + A, R / 2), (cb + A, 3 * R / 2), (cb, 2 * R),
           (mid, 2 * R - dd), (ca, 2 * R), (0, 3 * R / 2), (0, R / 2)]
    return [poly(pts)]


def full_parts():
    pieces, W, H = mark.build(mark.FINAL)
    d, c, two, o = mark.layout(mark.FINAL)
    return pieces, W, H, d, c + two + o


def small_parts():
    pieces, W, H = mark.build_small()
    return pieces, W, H, mark.SMALL_D, dict((n, s) for n, s, _ in pieces)["C"]


def svg(W, H, paths, title):
    body = "\n  ".join(f'<path id="{n}" fill="{c}" fill-rule="evenodd" d="{svg_d(s)}"/>' for n, s, c in paths)
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W:.3f} {H:.3f}" role="img" '
            f'aria-label="{title}">\n  <title>{title}</title>\n  {body}\n</svg>\n')


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(text)


def mono(W, H, d, letters, colour):
    return [("mark", silhouette(d) + letters, colour)]


def square_doc(name, pieces, W, H, bg, fill=1.0):
    """1024 x 1024 canvas, the mark centred and `fill` of the width."""
    w = 1024 * fill
    h = w * H / W
    kids = path_nodes(pieces, W, H, (1024 - w) / 2, (1024 - h) / 2, w, "m")
    return {"assets": {}, "canvas": {"background": bg, "w": 1024, "h": 1024}, "format": 2, "name": name,
            "page": 0, "pages": [{"id": "page1", "layers": kids, "name": "Page 1"}],
            "tokens": {"palette": {}, "spacing": 8}}


def geometry(pieces, W, H, d):
    """Every region as polygons (the letters are all straight lines)."""
    out = {"units": "mark units, y down; hexagon circumradius R = 130", "width": round(W, 3),
           "height": round(H, 3), "hexagon_centres": [[round(A, 3), R], [round(A + d, 3), R]],
           "paint_order": [], "regions": {}}
    for n, s, c in pieces:
        assert all(isinstance(seg, Line) for ring in s for seg in ring), n
        out["paint_order"].append(n)
        out["regions"][n] = {"colour": c, "fill_rule": "evenodd",
                             "rings": [[[round(x, 3) + 0.0, round(y, 3) + 0.0] for x, y in ring] for ring in flatten(s)]}
    return out


def main(brand, designs):
    pieces, W, H, d, letters = full_parts()
    spieces, SW, SH, sd, sc = small_parts()
    write(f"{brand}/c2o-mark.svg", svg(W, H, pieces, "C2O"))
    write(f"{brand}/c2o-mark-small.svg", svg(SW, SH, spieces, "C2O"))
    write(f"{brand}/c2o-mark-mono.svg", svg(W, H, mono(W, H, d, letters, "#000000"), "C2O"))
    write(f"{brand}/c2o-mark-small-mono.svg", svg(SW, SH, mono(SW, SH, sd, sc, "#000000"), "C2O"))
    write(f"{brand}/web/favicon.svg", svg(SW, SH, spieces, "C2O"))
    geo = {"full": geometry(pieces, W, H, d), "small": geometry(spieces, SW, SH, sd)}
    write(f"{brand}/c2o-mark-geometry.json", json.dumps(geo, indent=1) + "\n")
    docs = {
        "C2O export full": square_doc("full", pieces, W, H, "#00000000"),
        "C2O export small": square_doc("small", spieces, SW, SH, "#00000000"),
        "C2O export icon": square_doc("icon", pieces, W, H, "#000000", 0.84),
        "C2O export mono black": square_doc("mono", mono(W, H, d, letters, "#000000"), W, H, "#00000000"),
        "C2O export mono white": square_doc("mono", mono(W, H, d, letters, "#FFFFFF"), W, H, "#00000000"),
        "C2O export small mono": square_doc("smono", mono(SW, SH, sd, sc, "#000000"), SW, SH, "#00000000"),
    }
    for name, doc in docs.items():
        write_doc(os.path.join(designs, name + ".atelier"), doc)
    print(mark.report(mark.FINAL))
    print("full", round(W, 3), "x", H, "small", round(SW, 3), "x", SH)


def pack(brand):
    import png
    for f in sorted(os.listdir(f"{brand}/png")) + ["../web/apple-touch-icon.png", "../web/icon-192.png",
                                                    "../web/icon-512.png"]:
        px = png.read(f"{brand}/png/{f}")
        print(f, f"{len(px[0])}x{len(px)}", "corner alpha", px[0][0][3])
    png.ico(f"{brand}/web/favicon.ico", [f"{brand}/png/c2o-mark-small-{s}.png" for s in (16, 32, 48)])
    print("favicon.ico written")


if __name__ == "__main__":
    if sys.argv[1] == "--pack":
        pack(sys.argv[2])
    else:
        main(sys.argv[1], sys.argv[2])
