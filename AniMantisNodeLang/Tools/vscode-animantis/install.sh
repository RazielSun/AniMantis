#!/usr/bin/env bash
# Installs the AniMantis dialect profile for the NodeLang VS Code extension (Linux): installs NodeLang first, then links
# this data-only extension into ~/.vscode/extensions. Nothing to compile.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# NodeLang next to this plugin, or next to the repository that holds AniMantis/ and AniMantisNodeLang/.
NODELANG="${NODELANG_DIR:-$HERE/../../../UnrealNodeLang}"
[ -n "${NODELANG_DIR:-}" ] || [ -d "$NODELANG" ] || NODELANG="$HERE/../../../../UnrealNodeLang"
[ -f "$NODELANG/Source/ThirdParty/NodeLangLibrary/editors/vscode/install.sh" ] || { echo "install: no UnrealNodeLang plugin at $NODELANG (set NODELANG_DIR)" >&2; exit 2; }
bash "$NODELANG/Source/ThirdParty/NodeLangLibrary/editors/vscode/install.sh"
EXTENSIONS="${VSCODE_EXTENSIONS:-$HOME/.vscode/extensions}"
rm -f "$EXTENSIONS/local.animantis-vscode"  # the link name before the extension had a publisher
TARGET="$EXTENSIONS/razielsun.animantis-vscode"
mkdir -p "$EXTENSIONS"
ln -sfn "$HERE" "$TARGET"
echo "installed: $TARGET -> $HERE"
