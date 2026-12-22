#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
python3 "$ROOT/protocol/generate.py"
make -C "$ROOT/../../modules/mcp_usb/tests" test
if clang -fsanitize=address,undefined -x c -fsyntax-only /dev/null >/dev/null 2>&1; then
  make -C "$ROOT/../../modules/mcp_usb/tests" clean
  make -C "$ROOT/../../modules/mcp_usb/tests" SANITIZE=1 test
  ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
    python3 -m unittest discover -s "$ROOT/tests" -v
fi
make -C "$ROOT/../../modules/mcp_usb/tests" clean
make -C "$ROOT/../../modules/mcp_usb/tests" test
python3 -m unittest discover -s "$ROOT/tests" -v
make -C "$ROOT/../../modules/mcp_usb" build/module_complete
make -C "$ROOT/../../modules/mcphello" build/module_complete
# ML refuses to load a module whose imports the core does not export.
SYM="$ROOT/../../platform/5D4.133/build/5D4_133.sym"
if [ -f "$SYM" ]; then
  T="${TMPDIR:-/tmp}/mcp-imports.$$"
  awk '{print $2}' "$SYM" | sort > "$T.sym"
  for mod in mcp_usb/build/mcpusb mcphello/build/mcphello; do
    sort "$ROOT/../../modules/$mod.dep" > "$T.dep"
    missing=$(comm -23 "$T.dep" "$T.sym" | tr '\n' ' ')
    if [ -n "$missing" ]; then
      rm -f "$T.sym" "$T.dep"
      echo "unresolved imports in $mod.mo against 5D4_133.sym: $missing" >&2
      exit 1
    fi
  done
  rm -f "$T.sym" "$T.dep"
else
  echo "5D4_133.sym absent; module import check skipped" >&2
fi
# Record USB presence; blocked gates must not fail host CI.
python3 "$ROOT/hw_gates.py" --json "${TMPDIR:-/tmp}/mcp-hw-gates.json" >/dev/null
echo "ci ok"
