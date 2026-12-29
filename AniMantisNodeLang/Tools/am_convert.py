"""AniMantis XML  <->  NodeLang 0.3, and a lossless round-trip check over every AniMantis graph.

    python am_convert.py roundtrip <base-dir> <file-list.txt> <out-dir> <nodelang_cli.exe>
    python am_convert.py to-ng <graph.xml>                    (prints NodeLang)

Mapping (1:1 on the element tree the AniMantis compiler consumes — FAniMantisXmlDocument):
    <animantis version="2">               ->  animantis(version: 2)                 header statement
    <inputs> / <resources> / <graph ..>   ->  inputs { } / resources { } / graph(output: X) { }
    <kind id="X" a="1" source="Y"/>       ->  X = kind(Y, a: 1)                     pose ports positional
    <state_machine id="M" entry="I"> ...  ->  M = state_machine(entry: I) { ... }   children = block
    <transition from="A" to="B" when=..>  ->  A -> B (when: "...", blend: 0.2)
    <!-- comment -->                      ->  # comment                             (one way: XML -> NodeLang)
Values: identifiers (incl. dotted pawn.ground_speed) and numbers stay bare, everything else is quoted.
The reverse direction parses with the nodelang library (nodelang_cli JSON dump) — the same parser the UE plugin uses.
"""
import json, os, re, subprocess, sys, xml.etree.ElementTree as ET

# pose inputs per node kind, in positional order (AniMantis docs/xml_v1.md + xml_v2.md)
POSE_PORTS = {
    "slot": ["source"], "inertialize": ["source"], "control_rig": ["source"], "look_at": ["source"], "aim_weapon": ["source"], "steady_bone": ["source"], "cache": ["source"],
    "stride_warp": ["source"], "orientation_warp": ["source"], "leg_ik": ["source"], "two_bone_ik": ["source"],
    "rotate_root": ["source"], "rigid_body": ["source"], "mirror": ["source"], "layer": ["source"],
    "layered": ["base", "layer"], "additive": ["base", "additive"], "aim_offset": ["base"], "blend2": ["a", "b"],
    "foot_placement": ["source"], "modify_bone": ["source"], "copy_bone": ["source"], "hand_ik_retarget": ["source"],
    "state": ["pose"],
}
SECTIONS = {"inputs", "resources", "graph"}
IDENT = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*(\.[A-Za-z_][A-Za-z0-9_]*)*$")
NUMBER = re.compile(r"^-?(\d+\.?\d*|\.\d+)([eE][-+]?\d+)?$")
KEYWORDS = {"true", "false", "output", "input", "param", "_"}


def lit(v: str) -> str:
    if (IDENT.match(v) and v not in ("output", "input", "param", "_")) or NUMBER.match(v):
        return v
    return '"' + v.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n").replace("\t", "\\t") + '"'


def xml_to_ng(text: str, problems: list) -> str:
    root = ET.fromstring(text, parser=ET.XMLParser(target=ET.TreeBuilder(insert_comments=True)))
    out = []
    # comments before the root element are lost by ElementTree; keep the leading XML comment block by regex
    lead = text[: text.find("<" + root.tag)]
    for c in re.findall(r"<!--(.*?)-->", lead, re.S):
        out += ["# " + l.strip() for l in c.strip().splitlines()]
    out.append(f"{root.tag}(" + ", ".join(f"{k}: {lit(v)}" for k, v in root.attrib.items()) + ")")

    def emit(el, ind):
        pad = "  " * ind
        if el.tag is ET.Comment:
            for l in (el.text or "").strip().splitlines():
                out.append(f"{pad}# {l.strip()}")
            return
        attrs = dict(el.attrib)
        kids = list(el)
        block = " {" if kids else ""
        if el.tag == "transition" and "from" in attrs and "to" in attrs:
            a, b = attrs.pop("from"), attrs.pop("to")
            args = ", ".join(f"{k}: {lit(v)}" for k, v in attrs.items())
            out.append(f"{pad}{a} -> {b}" + (f" ({args})" if args else "") + block)
        elif "id" in attrs and el.tag not in SECTIONS:
            name = attrs.pop("id")
            if not IDENT.match(name) or "." in name or name in KEYWORDS:
                problems.append(f"id '{name}' is not a NodeLang identifier")
            pos = []
            for port in POSE_PORTS.get(el.tag, []):
                if port in attrs and IDENT.match(attrs[port]) and len(pos) == POSE_PORTS[el.tag].index(port):
                    pos.append(attrs.pop(port))
            args = ", ".join(pos + [f"{k}: {lit(v)}" for k, v in attrs.items()])
            out.append(f"{pad}{name} = {el.tag}({args}){block}")
        else:
            args = ", ".join(f"{k}: {lit(v)}" for k, v in attrs.items())
            out.append(f"{pad}{el.tag}" + (f"({args})" if args else "") + (block or ("" if args else " {}")))
        if el.text and el.text.strip():
            problems.append(f"<{el.tag}> has text content (not representable)")
        for k in kids:
            emit(k, ind + 1)
        if kids:
            out.append(f"{pad}}}")

    for child in root:
        emit(child, 0)
    return "\n".join(out) + "\n"


def ng_json_to_xml(doc: dict) -> ET.Element:
    sts = doc["statements"]
    assert sts and sts[0]["kind"] == "anon", "first statement must be the header, e.g. animantis(version: 2)"
    root = ET.Element(sts[0]["type"], {a["key"]: a["value"]["text"] for a in sts[0]["args"]})

    def build(parent, st):
        if st["kind"] == "edge":
            el = ET.SubElement(parent, "transition", {"from": st["name"], "to": st["to"]})
        elif st["kind"] == "anon":
            el = ET.SubElement(parent, st["type"])
        else:
            el = ET.SubElement(parent, st["type"], {"id": st["name"]})
        ports = list(POSE_PORTS.get(st["type"], []))
        for a in st["args"]:
            if a["key"]:
                el.set(a["key"], a["value"]["text"])
            else:
                el.set(ports.pop(0) if ports else f"_{len(el.attrib)}", a["value"]["text"])
        for c in st["children"]:
            build(el, c)

    for st in sts[1:]:
        build(root, st)
    return root


def canon(el) -> tuple:
    """element tree without comments; attributes as a sorted map (the compiler looks them up by name)."""
    return (el.tag, tuple(sorted(el.attrib.items())), tuple(canon(c) for c in el if c.tag is not ET.Comment))


def tokens(s: str) -> int:
    return len(re.findall(r'"(?:[^"\\]|\\.)*"|[A-Za-z_][\w.]*|-?\d+\.?\d*|[^\s\w]', s))


def strip_comments_xml(t: str) -> str: return re.sub(r"<!--.*?-->", "", t, flags=re.S)
def strip_comments_ng(t: str) -> str: return re.sub(r"#[^\n]*", "", t)


def roundtrip(base, list_file, out_dir, cli):
    """list_file: graph paths relative to base, one per line."""
    files = [l.strip() for l in open(list_file, encoding="utf8") if l.strip()]
    os.makedirs(out_dir, exist_ok=True)
    tot = dict(files=0, ok=0, xl=0, nl=0, xb=0, nb=0, xt=0, nt=0, problems=0)
    rows = []
    for f in files:
        text = open(os.path.join(base, f), encoding="utf8").read()
        problems = []
        ng = xml_to_ng(text, problems)
        name = f.replace("\\", "/").replace("/", "__").replace(".xml", ".anim.ng")
        path = os.path.join(out_dir, name)
        open(path, "w", encoding="utf8", newline="\n").write(ng)
        dump = subprocess.run([cli, path, "--messages"], capture_output=True, text=True, encoding="utf8")
        doc = json.loads(dump.stdout)
        diags = [d["message"] for d in doc["diags"]]
        same = not diags and canon(ng_json_to_xml(doc)) == canon(ET.fromstring(text))
        xc, nc = strip_comments_xml(text), strip_comments_ng(ng)
        xl = sum(1 for l in xc.splitlines() if l.strip()); nl = sum(1 for l in nc.splitlines() if l.strip())
        xb, nb = len(xc.encode()), len(nc.encode())
        xt, nt = tokens(xc), tokens(nc)
        tot["files"] += 1; tot["ok"] += same; tot["problems"] += len(problems)
        for k, v in (("xl", xl), ("nl", nl), ("xb", xb), ("nb", nb), ("xt", xt), ("nt", nt)): tot[k] += v
        rows.append(f"{'OK ' if same else 'BAD'} {f:<70} lines {xl:4} -> {nl:4}  bytes {xb:6} -> {nb:6}  tokens {xt:5} -> {nt:5}" + (f"  diags {diags[:2]}" if diags else "") + (f"  problems {problems[:2]}" if problems else ""))
    rep = "\n".join(rows)
    rep += (f"\n\nTOTAL {tot['files']} files, lossless round trip {tot['ok']}/{tot['files']}, problems {tot['problems']}\n"
            f"non-comment lines {tot['xl']} -> {tot['nl']} ({100 * tot['nl'] / tot['xl']:.0f}%), "
            f"bytes {tot['xb']} -> {tot['nb']} ({100 * tot['nb'] / tot['xb']:.0f}%), tokens {tot['xt']} -> {tot['nt']} ({100 * tot['nt'] / tot['xt']:.0f}%)\n")
    open(os.path.join(out_dir, "_roundtrip.txt"), "w", encoding="utf8").write(rep)
    print(rep[-2000:])


if __name__ == "__main__":
    if sys.argv[1] == "to-ng":
        probs = []
        sys.stdout.reconfigure(encoding="utf-8")
        print(xml_to_ng(open(sys.argv[2], encoding="utf8").read(), probs), end="")
        for p in probs: print("# PROBLEM:", p)
    else:
        roundtrip(sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5])
