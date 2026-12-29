#!/usr/bin/env python3
"""Blueprint functions of an AniMantis.ExportAnimBlueprint folder as pseudocode (one statement per executed node).

Usage: abp_pseudo.py <export folder>/<AnimBlueprint> [graph name ...] [--out FILE]

Follows the exec pins from each function's entry; pure nodes print as nested expressions. Branches print as
if / else, sequences as numbered blocks, select nodes as a choice over their options. Anim graphs (no exec flow) are
skipped: abp_digest.py reads those. Good enough to port the logic by hand; not a compiler (macros, latent nodes and
some K2 node kinds print by their class name).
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

FIELD = re.compile(r'([\w.]+)=("(?:[^"\\]|\\.)*"|\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\)|[^,()]*)')
SHORT_FUNCS = {
    "Multiply_VectorVector": "*", "Add_DoubleDouble": "+", "Subtract_DoubleDouble": "-", "Multiply_DoubleDouble": "*",
    "Divide_DoubleDouble": "/", "Greater_DoubleDouble": ">", "Less_DoubleDouble": "<", "GreaterEqual_DoubleDouble": ">=",
    "LessEqual_DoubleDouble": "<=", "EqualEqual_DoubleDouble": "==", "NotEqual_DoubleDouble": "!=", "BooleanAND": "and",
    "BooleanOR": "or", "Subtract_VectorVector": "-", "Add_VectorVector": "+", "Multiply_VectorFloat": "*",
}


class Node:
    def __init__(self, name, cls):
        self.name, self.cls, self.props, self.pins = name, cls, {}, []


def parse(path):
    nodes, order, current, depth = {}, [], None, 0
    for raw in read_text(path).splitlines(keepends=True):
        line = raw.strip()
        if raw.startswith("Begin Object"):
            name = re.search(r'Name="([^"]+)"', raw).group(1)
            cls = re.search(r"Class=(\S+)", raw)
            if name not in nodes:
                nodes[name] = Node(name, cls.group(1).rsplit(".", 1)[-1] if cls else "")
                order.append(name)
            current, depth = nodes[name], 0
            continue
        if current is None:
            continue
        if line.startswith("Begin Object"):
            depth += 1
            continue
        if line == "End Object":
            if depth == 0:
                current = None
            else:
                depth -= 1
            continue
        if depth:
            continue
        if line.startswith("CustomProperties Pin "):
            fields = dict(FIELD.findall(line[len("CustomProperties Pin ("):-1]))
            links = [part.split() for part in fields.get("LinkedTo", "").strip("()").split(",") if part.strip()]
            current.pins.append({
                "id": fields.get("PinId", ""), "name": fields.get("PinName", "").strip('"'),
                "out": fields.get("Direction", "").strip('"') == "EGPD_Output",
                "exec": fields.get("PinType.PinCategory", "").strip('"') == "exec",
                "default": fields.get("DefaultValue", "").strip('"'),
                "object": fields.get("DefaultObject", "").strip('"'),
                "links": [(link[0], link[1]) for link in links if len(link) == 2],
                "hidden": fields.get("bHidden") == "True",
            })
        elif "=" in line:
            key, value = line.split("=", 1)
            current.props.setdefault(key, value)
    return nodes, order


def member(value):
    found = re.search(r'MemberName="([^"]+)"', value or "")
    return found.group(1) if found else ""


class Printer:
    def __init__(self, nodes):
        self.nodes = nodes
        # Pin ids repeat across nodes (copies of a node keep them): a link is resolved by node name and pin id.
        self.pin_owner = {(node.name, pin["id"]): (node, pin) for node in nodes.values() for pin in node.pins}

    def source(self, pin):
        """The expression feeding an input pin (its link, else its default)."""
        if pin["links"]:
            node_name, pin_id = pin["links"][0]
            owner = self.pin_owner.get((node_name, pin_id))
            if owner:
                return self.expr(owner[0], owner[1])
            return f"{node_name}?"
        if pin["object"] and pin["object"] != "None":
            return pin["object"].rsplit(".", 1)[-1].strip("'")
        return pin["default"] if pin["default"] != "" else "_"

    def inputs(self, node):
        return [pin for pin in node.pins if not pin["out"] and not pin["exec"] and pin["name"] not in ("self",)
                and not (pin["hidden"] and not pin["links"])]

    def expr(self, node, out_pin, depth=0):
        if depth > 12:
            return "..."
        cls, props = node.cls, node.props
        args = lambda: [f"{p['name']}={self.sub(p, depth)}" for p in self.inputs(node)]
        if cls == "K2Node_VariableGet":
            var = member(props.get("VariableReference"))
            split = out_pin["name"]
            return var if split in (var, "", "Output_Get") or not split.startswith(var) else f"{var}.{split[len(var) + 1:].split('_')[0]}"
        if cls == "K2Node_PropertyAccess":
            return ".".join(v.strip('"') for k, v in sorted(props.items()) if k.startswith("Path("))
        if cls == "K2Node_FunctionEntry":
            return out_pin["name"]
        if cls in ("K2Node_CallFunction", "K2Node_CommutativeAssociativeBinaryOperator", "K2Node_PromotableOperator"):
            func = member(props.get("FunctionReference")) or props.get("OperationName", "?").strip('"')
            ins = [self.sub(p, depth) for p in self.inputs(node)]
            op = SHORT_FUNCS.get(func)
            if op and len(ins) >= 2:
                return "(" + f" {op} ".join(ins) + ")"
            if func == "Not_PreBool" and ins:
                return f"not {ins[0]}"
            outs = [p for p in node.pins if p["out"] and not p["exec"]]
            call = f"{func}({', '.join(a for a in args())})"
            return call if len(outs) <= 1 or out_pin["name"] == "ReturnValue" else f"{call}.{out_pin['name']}"
        if cls == "K2Node_Select":
            ins = self.inputs(node)
            index = next((p for p in ins if p["name"] == "Index"), None)
            options = [f"{p['name']}: {self.sub(p, depth)}" for p in ins if p is not index]
            return f"select({self.sub(index, depth) if index else '?'}; {', '.join(options)})"
        if cls in ("K2Node_EnumEquality", "K2Node_EnumInequality"):
            ins = [self.sub(p, depth) for p in self.inputs(node)]
            return f"({' == ' if cls == 'K2Node_EnumEquality' else ' != '.join(ins) if False else ' != '}".join([]) if False else (
                f"({ins[0]} {'==' if cls == 'K2Node_EnumEquality' else '!='} {ins[1]})" if len(ins) >= 2 else "enum?")
        if cls == "K2Node_Knot":
            first = next((p for p in node.pins if not p["out"]), None)
            return self.source(first) if first else "?"
        if cls == "K2Node_DynamicCast":
            obj = next((p for p in self.inputs(node)), None)
            return f"Cast<{props.get('TargetType', '?').rsplit('.', 1)[-1].strip(chr(39))}>({self.sub(obj, depth) if obj else '?'})"
        if cls == "K2Node_VariableSet":
            return member(props.get("VariableReference"))
        if cls == "K2Node_MacroInstance":
            return f"{member(props.get('MacroGraphReference')) or 'macro'}({', '.join(args())}).{out_pin['name']}"
        return f"{cls.replace('K2Node_', '')}({', '.join(args())}).{out_pin['name']}"

    def sub(self, pin, depth):
        if pin["links"]:
            owner = self.pin_owner.get(tuple(pin["links"][0]))
            if owner:
                return self.expr(owner[0], owner[1], depth + 1)
        return self.source(pin)

    def next_exec(self, node, pin_name=None):
        for pin in node.pins:
            if pin["out"] and pin["exec"] and (pin_name is None or pin["name"] == pin_name) and pin["links"]:
                owner = self.pin_owner.get(tuple(pin["links"][0]))
                if owner:
                    return owner[0]
        return None

    def walk(self, node, indent, lines, seen):
        while node is not None and node.name not in seen:
            seen.add(node.name)
            cls, pad = node.cls, "  " * indent
            if cls == "K2Node_VariableSet":
                value = next((p for p in self.inputs(node) if p["name"] != "Output_Get"), None)
                lines.append(f"{pad}{member(node.props.get('VariableReference'))} = {self.sub(value, 0) if value else '?'}")
            elif cls == "K2Node_IfThenElse":
                cond = next((p for p in self.inputs(node) if p["name"] == "Condition"), None)
                lines.append(f"{pad}if {self.sub(cond, 0) if cond else '?'}:")
                self.walk(self.next_exec(node, "then"), indent + 1, lines, set(seen))
                other = self.next_exec(node, "else")
                if other:
                    lines.append(f"{pad}else:")
                    self.walk(other, indent + 1, lines, set(seen))
                return
            elif cls == "K2Node_ExecutionSequence":
                for pin in [p for p in node.pins if p["out"] and p["exec"]]:
                    lines.append(f"{pad}[{pin['name']}]")
                    self.walk(self.next_exec(node, pin["name"]), indent + 1, lines, set(seen))
                return
            elif cls == "K2Node_SwitchEnum":
                sel = next((p for p in self.inputs(node) if p["name"] == "Selection"), None)
                lines.append(f"{pad}switch {self.sub(sel, 0) if sel else '?'}:")
                for pin in [p for p in node.pins if p["out"] and p["exec"]]:
                    lines.append(f"{pad}  case {pin['name']}:")
                    self.walk(self.next_exec(node, pin["name"]), indent + 2, lines, set(seen))
                return
            elif cls == "K2Node_FunctionResult":
                outs = [f"{p['name']}={self.sub(p, 0)}" for p in self.inputs(node)]
                lines.append(f"{pad}return {', '.join(outs)}")
            elif cls != "K2Node_FunctionEntry":
                outs = [p for p in node.pins if p["out"] and not p["exec"] and p["links"]]
                call = self.expr(node, outs[0] if outs else {"name": "ReturnValue"})
                lines.append(f"{pad}{call}")
            node = self.next_exec(node, "then") or self.next_exec(node)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("folder")
    parser.add_argument("graphs", nargs="*")
    parser.add_argument("--out")
    args = parser.parse_args()
    files = sorted(f for f in os.listdir(args.folder) if f.endswith(".t3d"))
    out = []
    for file_name in files:
        name = file_name[:-4]
        if args.graphs and name not in args.graphs:
            continue
        nodes, order = parse(os.path.join(args.folder, file_name))
        entries = [nodes[n] for n in order if nodes[n].cls in ("K2Node_FunctionEntry", "K2Node_Event", "K2Node_CustomEvent")]
        printer = Printer(nodes)
        # A transition rule graph: its result's expression.
        for result in [nodes[n] for n in order if nodes[n].cls == "AnimGraphNode_TransitionResult"]:
            pin = next((p for p in result.pins if not p["out"] and p["name"] == "bCanEnterTransition"), None)
            if pin:
                out.append(f"rule {name}: {printer.sub(pin, 0)}")
        if not entries:
            continue
        for entry in entries:
            params = [p["name"] for p in entry.pins if p["out"] and not p["exec"]]
            locals_ = re.findall(r'VarName="([^"]+)"', entry.props.get("LocalVariables(0)", "") + "".join(
                v for k, v in entry.props.items() if k.startswith("LocalVariables(")))
            out.append(f"def {name}({', '.join(params)}):" + (f"  # locals: {', '.join(sorted(set(locals_)))}" if locals_ else ""))
            lines = []
            printer.walk(entry, 1, lines, set())
            out.extend(lines or ["  pass"])
            out.append("")
    text = "\n".join(out) + "\n"
    if args.out:
        with open(args.out, "w", encoding="utf-8") as handle:
            handle.write(text)
    else:
        sys.stdout.write(text)


if __name__ == "__main__":
    main()
