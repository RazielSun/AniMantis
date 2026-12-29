#!/usr/bin/env python3
"""Readable digest of an AniMantis.ExportAnimBlueprint folder: one block per node with its settings and pin links.

Usage: abp_digest.py <export folder>/<AnimBlueprint> [--out FILE]

The .t3d files are what the editor copies to the clipboard: every node twice (declaration, then definition), anim node
settings in `Node=(...)`, pins as `CustomProperties Pin (...)` with `LinkedTo=(<node> <pin id>,...)`. The digest keeps
per node: the class (short), the comment, the non-pin properties (GUIDs and positions dropped), and per pin its
direction, name, default value and the nodes it links to. Graphs come in the summary's order.
"""
import argparse
import os
import re


def read_text(path):
    """Exports are UTF-8; older ones (non-ASCII comments) were written as UTF-16 with a BOM."""
    with open(path, "rb") as handle:
        data = handle.read()
    if data[:2] in (b"\xff\xfe", b"\xfe\xff"):
        return data.decode("utf-16")
    return data.decode("utf-8", errors="replace").lstrip("\ufeff")
import sys

SKIP_PROPS = re.compile(r"^(NodeGuid|NodePosX|NodePosY|NodeWidth|NodeHeight|ErrorType|ErrorMsg|bCommentBubble\w*|"
                        r"ExportPath|NodeComment|ShowPinForProperties|bHasCompilerMessage|AdvancedPinDisplay|Binding|SaveCachedPoseNode)\b")
BINDING = re.compile(r'\("([^"]+)", \((?:(?!\("[^"]+", \().)*?PropertyPath=\(([^)]*)\)')
PIN_FIELD = re.compile(r'(\w+)=("(?:[^"\\]|\\.)*"|\((?:[^()]|\([^()]*\))*\)|[^,()]*)')


def short(cls):
    name = cls.rsplit(".", 1)[-1]
    for prefix in ("AnimGraphNode_", "K2Node_"):
        if name.startswith(prefix):
            return name[len(prefix):]
    return name


def short_node(name):
    return name.replace("AnimGraphNode_", "").replace("K2Node_", "")


def parse(path):
    """Nodes of a .t3d: list of (name, class, props, pins, comment), definitions only."""
    nodes, current, depth = {}, None, 0
    order = []
    for raw in read_text(path).splitlines(keepends=True):
        line = raw.rstrip("\n")
        if line.startswith("Begin Object"):
            match = re.search(r'Name="([^"]+)"', line)
            cls = re.search(r"Class=(\S+)", line)
            name = match.group(1) if match else "?"
            if name not in nodes:
                nodes[name] = {"class": cls.group(1) if cls else "", "props": [], "pins": [], "comment": ""}
                order.append(name)
            elif cls and not nodes[name]["class"]:
                nodes[name]["class"] = cls.group(1)
            current, depth = nodes[name], 0
            continue
        if current is None:
            continue
        stripped = line.strip()
        if stripped.startswith("Begin Object"):
            depth += 1
            continue
        if stripped == "End Object":
            if depth == 0:
                current = None
            else:
                depth -= 1
            continue
        if depth > 0:
            # The node's own binding object (depth 1) says which pins read a property ("Alpha := Weight").
            if depth == 1 and stripped.startswith("PropertyBindings="):
                for pin, path in BINDING.findall(stripped):
                    names = [part.strip().strip('"') for part in path.split(",") if part.strip()]
                    current["props"].append(f"bind {pin.replace('__CustomProperty_', '').rsplit('_', 1)[0] if pin.startswith('__CustomProperty_') else pin} := {'.'.join(names)}")
            continue
        if stripped.startswith("CustomProperties Pin "):
            current["pins"].append(stripped[len("CustomProperties Pin "):])
        elif stripped.startswith("NodeComment="):
            current["comment"] = stripped[len("NodeComment="):].strip('"')
        elif stripped and not SKIP_PROPS.match(stripped) and not stripped.startswith("CustomProperties"):
            if stripped not in current["props"]:
                current["props"].append(stripped)
    return [(name, nodes[name]) for name in order]


def pin_line(text):
    fields = dict(PIN_FIELD.findall(text.strip("()")))
    name = fields.get("PinName", "?").strip('"')
    if fields.get("bHidden") == "True" and "LinkedTo" not in fields:
        return None
    direction = "out" if fields.get("Direction", "").strip('"') == "EGPD_Output" else "in"
    default = fields.get("DefaultValue", "").strip('"')
    if default.startswith("(LinkID="):
        default = ""
    obj = fields.get("DefaultObject", "").strip('"')
    links = fields.get("LinkedTo", "")
    linked = [short_node(part.split()[0]) for part in links.strip("()").split(",") if part.strip()]
    if not linked and not default and not obj:
        return None
    text = f"  {direction} {name}"
    if default:
        text += f" = {default}"
    if obj and obj != "None":
        text += f" = {obj}"
    if linked:
        text += (" -> " if direction == "out" else " <- ") + ", ".join(linked)
    return text


def digest_graph(path, title):
    lines = [f"## {title}"]
    for name, node in parse(path):
        if not node["class"]:
            continue
        cls = short(node["class"])
        if cls.startswith("AnimGraphNodeBinding") or cls.startswith("EdGraphPin"):
            continue
        header = f"[{short_node(name)}] {cls}"
        if node["comment"]:
            header += f'  # {node["comment"]}'
        lines.append(header)
        for prop in node["props"]:
            lines.append("  . " + (prop if len(prop) <= 700 else prop[:700] + " ..."))
        for pin in node["pins"]:
            text = pin_line(pin)
            if text:
                lines.append(text)
    return lines


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("folder")
    parser.add_argument("--out")
    args = parser.parse_args()
    summary_path = os.path.join(args.folder, "_summary.txt")
    out = []
    graphs = []
    with open(summary_path, encoding="utf-8") as handle:
        in_graphs = False
        for line in handle:
            out.append(line.rstrip("\n"))
            if line.startswith("== Graphs"):
                in_graphs = True
            elif in_graphs and " -> " in line:
                title, file_name = line.rstrip("\n").rsplit(" -> ", 1)
                graphs.append((title, file_name))
    for title, file_name in graphs:
        path = os.path.join(args.folder, file_name)
        if os.path.exists(path):
            out.append("")
            out.extend(digest_graph(path, title))
    text = "\n".join(out) + "\n"
    if args.out:
        with open(args.out, "w", encoding="utf-8") as handle:
            handle.write(text)
    else:
        sys.stdout.write(text)


if __name__ == "__main__":
    main()
