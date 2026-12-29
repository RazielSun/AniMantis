#!/usr/bin/env python3
# Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.
"""Draws an AniMantis XML graph as a picture: the file on the left, its pose graph on the right.

    python3 Tools/draw_graph.py <graph.xml> <out.png> [--font-dir <dir with DejaVuSans*.ttf>]

The README pictures are made with it from the example graphs (needs Pillow). A node is a child of <graph>; an edge
is any attribute whose value names another node (source, base, layer, a, b, pose of a state, ...), drawn from the
node that reads the pose to the node that makes it. Nothing is evaluated: it is the file's structure, not a pose.
"""
import argparse
import re
import xml.etree.ElementTree as ET
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

BG, PANEL, TEXT, DIM, EDGE = (24, 28, 36), (32, 37, 48), (225, 230, 238), (140, 150, 168), (120, 136, 160)
KIND = {"state_machine": (214, 160, 86), "sequence": (86, 156, 214), "blendspace": (86, 156, 214),
        "aim_offset": (86, 156, 214), "motion_matching": (78, 201, 176), "slot": (176, 132, 214),
        "control_rig": (214, 110, 110), "layer": (176, 132, 214)}
SHOWN = ("asset", "name", "bone", "x", "y", "alpha", "database", "mode", "speed", "angle", "vars")


def fonts(folder):
    def load(name, size):
        for base in ([Path(folder)] if folder else []) + [Path("/usr/share/fonts/truetype/dejavu"), Path("C:/Windows/Fonts")]:
            if (base / name).is_file():
                return ImageFont.truetype(str(base / name), size)
        return ImageFont.load_default()
    return load("DejaVuSansMono.ttf", 15), load("DejaVuSans-Bold.ttf", 16), load("DejaVuSans.ttf", 13)


def graph(root):
    nodes = list(root.find("graph"))
    ids = {n.get("id") for n in nodes}
    edges = []
    for n in nodes:
        refs = [v for k, v in n.attrib.items() if k != "id" and v in ids]
        refs += [s.get("pose") for s in n.findall("state") if s.get("pose") in ids]
        edges += [(n.get("id"), r) for r in dict.fromkeys(refs)]
    depth = {root.find("graph").get("output"): 0}
    for _ in nodes:  # longest path from the output
        for a, b in edges:
            if a in depth and depth.get(b, -1) < depth[a] + 1:
                depth[b] = depth[a] + 1
    return nodes, edges, depth


def label(n):
    lines = [n.get("id"), n.tag]
    lines += [f"{k}: {n.get(k)}" for k in SHOWN if n.get(k) is not None]
    if n.tag == "state_machine":
        lines += [f"state {s.get('id')}" for s in n.findall("state")]
        lines += [f"{t.get('from')} -> {t.get('to')}: {t.get('when')}" for t in n.findall("transition")]
    return [l if len(l) <= 34 else l[:33] + "…" for l in lines]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("graph")
    parser.add_argument("out")
    parser.add_argument("--font-dir")
    args = parser.parse_args()
    text = Path(args.graph).read_text(encoding="utf-8")
    mono, bold, small = fonts(args.font_dir)
    source = [l for l in re.sub(r"<!--.*?-->\n?", "", text, flags=re.S).splitlines() if l.strip()]
    source = [l if len(l) <= 78 else l[:77] + "…" for l in source]
    nodes, edges, depth = graph(ET.fromstring(text))

    box_w, gap_x, gap_y, line_h = 260, 50, 22, 18
    columns = {}
    for n in nodes:
        columns.setdefault(depth.get(n.get("id"), max(depth.values()) + 1), []).append(n)
    sizes = {n.get("id"): (box_w, 14 + line_h * len(label(n))) for n in nodes}
    left_w = 40 + max(mono.getlength(l) for l in source)
    col_h = [sum(sizes[n.get("id")][1] + gap_y for n in col) for col in columns.values()]
    height = int(max(80 + line_h * len(source), 80 + max(col_h)))
    width = int(left_w + 60 + len(columns) * (box_w + gap_x))
    img = Image.new("RGB", (width, height), BG)
    d = ImageDraw.Draw(img)
    d.rounded_rectangle([16, 16, left_w, height - 16], radius=10, fill=PANEL)
    d.text((32, 26), Path(args.graph).name, font=small, fill=DIM)
    for i, line in enumerate(source):
        d.text((32, 50 + i * line_h), line, font=mono, fill=TEXT)

    where = {}
    for c, col in enumerate(sorted(columns)):
        y = 50
        for n in columns[col]:
            w, h = sizes[n.get("id")]
            x = left_w + 50 + c * (box_w + gap_x)
            where[n.get("id")] = (x, y, w, h)
            y += h + gap_y
    for a, b in edges:
        ax, ay, aw, ah = where[a]
        bx, by, bw, bh = where[b]
        start, end = (ax + aw, ay + ah / 2), (bx, by + bh / 2)
        if bx <= ax:
            start, end = (ax + aw / 2, ay + ah), (bx + bw / 2, by)
        d.line([start, end], fill=EDGE, width=2)
        d.ellipse([end[0] - 4, end[1] - 4, end[0] + 4, end[1] + 4], fill=EDGE)
    for n in nodes:
        x, y, w, h = where[n.get("id")]
        d.rounded_rectangle([x, y, x + w, y + h], radius=8, fill=PANEL, outline=KIND.get(n.tag, DIM), width=2)
        for i, line in enumerate(label(n)):
            d.text((x + 10, y + 7 + i * line_h), line, font=bold if i == 0 else small,
                   fill=KIND.get(n.tag, DIM) if i == 1 else TEXT)
    img.save(args.out, optimize=True)
    print(f"{args.out}: {width}x{height}, {len(nodes)} nodes, {len(edges)} edges")


if __name__ == "__main__":
    main()
