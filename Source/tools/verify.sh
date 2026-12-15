#!/bin/sh
# Keep the build and tests in one WSL invocation: /tmp is cleared on WSL shutdown.
set -eu
cd "$(dirname "$0")/../.."
VENV="$HOME/.cache/epson-resetter-venv"
if [ ! -x "$VENV/bin/python" ]; then
    python3 -m venv "$VENV"
    "$VENV/bin/pip" install pillow playwright
fi
export PATH="$VENV/bin:$PATH"
python -m playwright install chromium
chmod +x Source/tests/engine/ewr Source/tests/fakebin/*
sh Source/tools/test_build.sh
/tmp/snmp_test
/tmp/collect_test
python Source/tests/test_host.py
python Source/tests/test_reset.py
python Source/tests/test_ui.py
python Source/tests/test_identity_ui.py
python Source/tools/build_win.py
