#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
python3 "$ROOT/protocol/generate.py"
make -C "$ROOT/../../modules/mcp_usb/tests" test
python3 -m unittest discover -s "$ROOT/tests" -v
make -C "$ROOT/../../modules/mcp_usb" build/module_complete
make -C "$ROOT/../../modules/mcphello" build/module_complete
echo "ci ok"
