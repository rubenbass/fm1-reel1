#!/bin/sh
# Phone mode in the simulator: the link (app/tests/phone.txt), the events (app/tests/phone_ev.txt), the reel's ASKs
# (app/tests/phone_reel.txt), the modulation and the note loop (app/tests/phone_loop.txt), and the settings a linked phone gets (SET frames,
# app/tests/phone_set.txt) rebuilt as a phone would and compared with a full backup taken after them
# (tools/phone_check.py); then the same log with one SET byte changed, which the check has to catch.
#   tools/test_phone.sh [PYTHON]        (after ./build.sh --host)
set -e
cd "$(dirname "$0")/.."
PY="${1:-python3}"
app/build/host/reel_host app/tests/phone.txt app/build/host >/dev/null
rm -f app/build/host/phone_set.log
app/build/host/reel_host app/tests/phone_set.txt app/build/host >/dev/null
"$PY" tools/phone_check.py app/build/host/phone_set.log
"$PY" - app/build/host/phone_set.log <<'PY'
import sys
raw = bytearray(open(sys.argv[1], "rb").read())
end = raw.find(b"\xF0\x7D\x52\x4C\x12")              # the backup's first frame
a = raw.rfind(b"\xF0\x7D\x52\x4C\x42\x00", 0, end)   # the last SET of the settings before it (an earlier one
k = a + 12                                             # the 4 s refresh mends); a data byte inside it (the
assert raw.index(b"\xF7", a) > k                       # last can be short: 804 B), still 7-bit
raw[k] ^= 0x01
open(sys.argv[1] + ".bad", "wb").write(raw)
PY
if "$PY" tools/phone_check.py app/build/host/phone_set.log.bad >/dev/null 2>&1; then
    echo "test_phone: a changed SET went unnoticed"; exit 1
fi
rm -f app/build/host/phone_ev.log
app/build/host/reel_host app/tests/phone_ev.txt app/build/host >/dev/null
"$PY" tools/phone_check.py events app/build/host/phone_ev.log > app/build/host/phone_ev.got
cat > app/build/host/phone_ev.want <<'EV'
KEYS order=[11] held=0x800 note=4 seq=1
TRANSPORT play=0 loop_run=1 scrub=0 scrub_at=0 scrub_rate=0 fade_to=1 rec=0 rec_cursor=0 key_splices=0 arp_rec=0
KEYS order=[11, 14] held=0x4800 note=7 seq=2
KEYS order=[14] held=0x4000 note=7 seq=2
KEYS order=[] held=0x0 note=7 seq=2
TRANSPORT play=1 loop_run=1 scrub=0 scrub_at=0 scrub_rate=0 fade_to=1 rec=0 rec_cursor=0 key_splices=0 arp_rec=0
TRANSPORT play=0 loop_run=1 scrub=0 scrub_at=0 scrub_rate=0 fade_to=1 rec=0 rec_cursor=0 key_splices=0 arp_rec=0
LOOP REC
LOOP REC
EV
if ! diff app/build/host/phone_ev.want app/build/host/phone_ev.got; then
    echo "test_phone: the events differ (want <, got >)"; exit 1
fi
app/build/host/reel_host app/tests/phone_loop.txt app/build/host >/dev/null
rm -f app/build/host/phone_reel.log
app/build/host/reel_host app/tests/phone_reel.txt app/build/host >/dev/null
"$PY" tools/phone_check.py asks app/build/host/phone_reel.log | grep -v "^ASK [0-9]* VIEW 83334" > app/build/host/phone_reel.got
cat > app/build/host/phone_reel.want <<'AS'
ASK 1 VIEW 0 116666 232
ASK 3 VIEW 0 116666 232
ASK 8 DELETE 1 100000 200000
ASK 11 SAVE 0 0 0
AS
if ! diff app/build/host/phone_reel.want app/build/host/phone_reel.got; then
    echo "test_phone: the ASKs differ (want <, got >)"; exit 1
fi
"$PY" tools/phone_check.py events app/build/host/phone_reel.log | grep -q "^LAYOUT_TAKEN$" ||
    { echo "test_phone: no LAYOUT_TAKEN after the phone's table"; exit 1; }
app/build/host/reel_host app/tests/phone_fade.txt app/build/host >/dev/null
"$PY" - app/build/host/phone_fade.wav <<'FADE'
import sys, wave, struct
w = wave.open(sys.argv[1]); n = w.getnframes(); ch = w.getnchannels()
d = struct.unpack('<%dh' % (n * ch), w.readframes(n)); L = d[0::ch]
peak = max(abs(x) for x in L); jump = max(abs(L[i] - L[i - 1]) for i in range(1, len(L)))
if not peak or jump > 0.25 * peak:     # (a 440 Hz sine's own steps: ~6 %; a cut: up to the whole peak)
    sys.exit(f"test_phone: the phone's sound cut, not faded (a jump of {jump}, the peak {peak})")
FADE
echo "test_phone: ok (link, SETs match the backup, a changed one caught, the events in order, the reel's ASKs, the sound faded)"
