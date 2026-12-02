#!/bin/sh
# SELECT on HOME scrolls whose settings the knobs edit, never what is heard (README: SELECT). basic.txt up to its sequence, then PLAY and 4 s recorded twice: SELECT turned four times, and the same time
# with no turn (a turn takes 80 ms here). The two recordings have to be the same, byte for byte.
#   tools/test_hold.sh        (after ./build.sh --host)
set -e
cd "$(dirname "$0")/.."
T=app/build/host/hold
rm -rf "$T"; mkdir -p "$T/turns" "$T/none"
n=$(grep -n "^shot sequence.png" app/tests/basic.txt | cut -d: -f1)
head -n "$n" app/tests/basic.txt | grep -v "^expect\|^shot" > "$T/turns.txt"
cat >> "$T/turns.txt" <<'S'
tap HOME
wait 30
tap PLAY
wav hold.wav
wait 700
turn SELECT 1
wait 400
turn SELECT 1
wait 900
turn SELECT -1
wait 1200
turn SELECT -1
wait 800
wavstop
S
w=$(grep -n "^wav hold.wav" "$T/turns.txt" | cut -d: -f1)
head -n "$w" "$T/turns.txt" > "$T/none.txt"
tail -n +$((w + 1)) "$T/turns.txt" | sed 's/^turn SELECT -\{0,1\}1$/wait 80/' >> "$T/none.txt"
app/build/host/reel_host "$T/turns.txt" "$T/turns" >/dev/null
app/build/host/reel_host "$T/none.txt" "$T/none" >/dev/null
if ! cmp -s "$T/turns/hold.wav" "$T/none/hold.wav"; then
    echo "test_hold: SELECT during the sequence changed what is heard"; exit 1
fi
echo "test_hold: ok (SELECT during the sequence: the same sound, byte for byte)"
