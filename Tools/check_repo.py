#!/usr/bin/env python3
# Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.
"""Static checks of the repository that need no engine (CI runs them on every push).

    python3 Tools/check_repo.py

  - every C++ and C# file starts with the MIT copyright line;
  - in a header with a .generated.h include, that include is the last one;
  - each plugin's descriptor has its user-facing fields, and its VersionName heads its CHANGELOG.md with a date;
  - every relative link in a Markdown file resolves, and every image is a real file (not a Git LFS pointer);
  - every example and corpus graph is well-formed XML, every corpus .xml has its .anim.ng;
  - no graph says it is a port of an Epic template or sample AnimBlueprint (those cannot ship under MIT).

Exit codes: 0 clean; 1 a finding (each printed as path:line: message).
"""
import json
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PLUGINS = ("AniMantis", "AniMantisNodeLang")
COPYRIGHT = "// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE."
FIELDS = ("Version", "VersionName", "FriendlyName", "Description", "Category", "CreatedBy", "CreatedByURL", "DocsURL",
          "SupportURL")
LINK = re.compile(r"\]\(([^)#\s]+)(#[^)]*)?\)|<img src=\"([^\"]+)\"")
PORT = re.compile(r"\b(port(ed)? (of|from)|follows)\b[^\n]{0,40}\b(ABP_|AnimBlueprint|/Game/(Variant_|FirstPerson|ThirdPerson|TopDown))", re.I)


def own_files(*patterns):
    for pattern in patterns:
        for path in sorted(ROOT.rglob(pattern)):
            rel = path.relative_to(ROOT)
            if any(part in ("Binaries", "Intermediate", "Saved", ".git", "node_modules") for part in rel.parts):
                continue
            yield path, rel


def check_sources(found):
    for path, rel in own_files("*.h", "*.cpp", "*.cs"):
        lines = path.read_text(encoding="utf-8").splitlines()
        if not lines or lines[0] != COPYRIGHT:
            found.append(f"{rel}:1: missing the copyright line")
        includes = [i for i, line in enumerate(lines) if line.startswith("#include")]
        generated = [i for i in includes if lines[i].rstrip().endswith('.generated.h"')]
        if generated and generated[-1] != includes[-1]:
            found.append(f"{rel}:{generated[-1] + 1}: .generated.h is not the last include")


def check_descriptors(found):
    for plugin in PLUGINS:
        path = ROOT / plugin / f"{plugin}.uplugin"
        descriptor = json.loads(path.read_text(encoding="utf-8"))
        missing = [key for key in FIELDS if not descriptor.get(key)]
        if missing:
            found.append(f"{plugin}/{path.name}:1: missing {', '.join(missing)}")
        log = (ROOT / plugin / "CHANGELOG.md").read_text(encoding="utf-8").splitlines()
        heading = next((l for l in log if l.startswith("## ")), "")
        if not re.fullmatch(rf"## {re.escape(str(descriptor.get('VersionName')))} — \d{{4}}-\d\d-\d\d", heading):
            found.append(f"{plugin}/CHANGELOG.md:1: the first heading '{heading}' is not '## {descriptor.get('VersionName')} — <date>'")
        if not (ROOT / plugin / "Resources/Icon128.png").is_file():
            found.append(f"{plugin}/Resources/Icon128.png:1: missing")


def check_links(found):
    for path, rel in own_files("*.md"):
        for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            for match in LINK.finditer(line):
                target = match.group(1) or match.group(3)
                if "://" in target or target.startswith("mailto:"):
                    continue
                file = path.parent / target
                if not file.exists():
                    found.append(f"{rel}:{number}: broken link {target}")
                elif file.is_file() and file.read_bytes().startswith(b"version https://git-lfs"):
                    found.append(f"{rel}:{number}: {target} is a Git LFS pointer, not the file")


def check_graphs(found):
    graphs = list(own_files("*.xml")) + list(own_files("*.anim.ng"))
    for path, rel in graphs:
        text = path.read_text(encoding="utf-8")
        if path.suffix == ".xml":
            try:
                ET.fromstring(text)
            except ET.ParseError as error:
                found.append(f"{rel}:{error.position[0]}: not well-formed: {error}")
        for number, line in enumerate(text.splitlines(), 1):
            if PORT.search(line):
                found.append(f"{rel}:{number}: says it is a port of an Epic AnimBlueprint")
    corpus = ROOT / "AniMantisNodeLang/Tests/Corpus"
    for xml in sorted(corpus.glob("*.xml")):
        if not xml.with_name(xml.name[:-4] + ".anim.ng").is_file():
            found.append(f"{xml.relative_to(ROOT)}:1: no .anim.ng beside it")


def main():
    found = []
    check_sources(found)
    check_descriptors(found)
    check_links(found)
    check_graphs(found)
    for line in found:
        print(line)
    print(f"check_repo: {len(found)} finding(s)")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
