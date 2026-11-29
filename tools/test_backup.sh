#!/bin/sh
# The full backup, end to end in the simulator: a backup taken (app/tests/backup.txt) and read by tools/reel_backup.py
# (the file, the WAVs); then onto a fresh simulated FM-1: restored (EDIT), refused (HOME), damaged (one byte): only
# the first changes anything, and it is kept over a reboot.
#   tools/test_backup.sh [PYTHON]        (after ./build.sh --host)
set -e
cd "$(dirname "$0")/.."
PY="${1:-python3}"
T="$(mktemp -d)"
app/build/host/reel_host app/tests/backup.txt "$T" >/dev/null
mv bk.log "$T/bk.log"
"$PY" tools/reel_backup.py backup "$T/test.reel" --from-log "$T/bk.log" --wav "$T/wav" | sed -n '2,5p'
"$PY" tools/reel_backup.py restore "$T/test.reel" --to-script "$T/frames.txt" >/dev/null
"$PY" - "$T" <<'PY'
import sys
d = sys.argv[1] + "/"
fr = open(d + "frames.txt").read()
open(d + "restore.txt", "w").write("wait 600\nexpect samples 0\n" + fr + "wait 4000\nexpect splices 2\nexpect samples 42240\n"
    "expect cur 2\nexpect size 33\nexpect rmix 25\nreboot\nwait 600\nexpect samples 42240\nexpect splices 2\nexpect rmix 25\n")
open(d + "refuse.txt", "w").write("wait 600\n" + fr.replace("tap EDIT", "tap HOME") + "wait 2000\nexpect samples 0\nexpect rmix 0\n")
lines = fr.split("\n")
k = [i for i, l in enumerate(lines) if l.startswith("sysex")][100]
b = lines[k].split()
b[20] = "%02x" % ((int(b[20], 16) ^ 0x05) & 0x7F)
lines[k] = " ".join(b)
open(d + "damaged.txt", "w").write("wait 600\n" + "\n".join(lines) + "\nwait 3000\nexpect samples 0\nexpect splices 1\nexpect rmix 0\n")
PY
fail=0
for t in restore refuse damaged; do
    out="$(app/build/host/reel_host "$T/$t.txt" "$T" 2>&1)"
    n_ok=$(printf '%s\n' "$out" | grep -c '^  ok' || true)
    n_bad=$(printf '%s\n' "$out" | grep -c '^FAIL' || true)
    echo "$t: $n_ok ok, $n_bad failed"
    [ "$n_bad" = 0 ] || fail=1
done
rm -rf "$T"
exit $fail
