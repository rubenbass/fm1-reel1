#!/bin/sh
# REEL-1 on this Mac: the tools a working session needs, inside the repo (git-ignored), so nothing lives in temp folders.
#   tools/dev-setup.sh        -> .venv (mido, python-rtmidi, Pillow: the installer, the backup tool, the host build),
#                                app/build/upd/ota_test, ldr_test (the update-safety tests)
# Then:  PYTHONPATH=tools/pyshim PYTHON=.venv/bin/python ./build.sh --host
#        .venv/bin/python base/tools/fm1_install.py app/build/reel.fwsc --yes
set -e
cd "$(dirname "$0")/.."
[ -x .venv/bin/python ] || python3 -m venv .venv
.venv/bin/pip install -q mido python-rtmidi Pillow
mkdir -p app/build/upd
(cd base && cc -w -o ../app/build/upd/ota_test tests/ota_test.c && cc -w -o ../app/build/upd/ldr_test tests/ldr_test.c)
echo "ready: .venv, app/build/upd/ota_test, app/build/upd/ldr_test"
