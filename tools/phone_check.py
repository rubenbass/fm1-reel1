#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Phone mode, steps 3b to 3e: what the FM-1 sends a phone, read as the phone would (SET, EVENT and ASK frames); the
frames a phone sends, for the simulator's scripts.

    tools/phone_check.py LOG             the settings: the SETs against the backup in the same log
    tools/phone_check.py state K=V ..    a STATE frame (52) as a phone sends it, for a simulator script (fields: app/
                                         phstate.h's; the x 32767 ones as 0..1)
    tools/phone_check.py events LOG      the events (EVENT frames) as a phone takes them, one a line (a snapshot only
                                         when it changed: the 1 s resends left out)
    tools/phone_check.py asks LOG        the ASKs (44) as a phone takes them, one a line: id, what, its arguments
    tools/phone_check.py layout LEN [START:RATE ..]
                                         a LAYOUT frame (53): the reel's length; with the splices (start:rate), the
                                         phone's table too (flag 1)
    tools/phone_check.py view ID FIRST N COLS LEVEL
                                         a VIEW frame (54): COLS columns over N samples from FIRST, each LEVEL (0..127;
                                         or a list a,b,c..)
    tools/phone_check.py done ID RC      a DONE frame (55)
    tools/phone_check.py settings REGION OFF HEX
                                         a SETTINGS frame (56): bytes (hex) at OFF in region 0 G, 1 the splice
                                         table, 2 cur
    tools/phone_check.py mod TARGET=V ..  a MOD frame (57): targets (engine.h's TGT_ numbers) and values (-2 .. 2)
    tools/phone_check.py loop LEN T:NOTE:ON:SPLICE ..
                                         a note loop as LOOP frames (58), one a line (none given: no loop)

LOG: the simulator's sysex_log (app/tests/phone_set.txt) holding a link's SET frames and, after them, a full backup.
The settings (G), the splice table and cur are rebuilt from the SETs as a phone would, then compared with the
backup's own. Exit 0 when they are the same, byte for byte."""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from reel_backup import HDR, Fail, backup, dec, frame, get32, ours, parse  # noqa: E402


def frames(raw):
    i = 0
    while True:
        a = raw.find(b"\xF0", i)
        z = raw.find(b"\xF7", a) if a >= 0 else -1
        if z < 0:
            return
        p = ours(raw[a:z + 1])
        if p is not None:
            yield p
        i = z + 1


LOOP = {1: "REC", 2: "CLEAR"}
TRANSPORT = ("play", "loop_run", "scrub", "scrub_at", "scrub_rate", "fade_to", "rec", "rec_cursor", "key_splices",
             "arp_rec")


def events(log):
    last = {}
    for p in frames(open(log, "rb").read()):
        if p[0] != 0x43 or len(p) < 2:
            continue
        t, b = p[1], p[2:]
        if t == 1:                       # KEYS: held, note, note_seq, held_n, held_order
            n = b[15]
            line = (f"KEYS order={list(b[16:16 + n])} held={get32(b[0:5]):#x} note={get32(b[5:10]) - 128} "
                    f"seq={get32(b[10:15])}")
        elif t == 2:                     # TRANSPORT
            line = "TRANSPORT " + " ".join(f"{k}={get32(b[5 * i:5 * i + 5])}" for i, k in enumerate(TRANSPORT))
        else:
            a = get32(b[0:5])
            line = {3: f"LOOP {LOOP.get(a, a)}", 4: "SYNC", 5: f"NUDGE {a}", 6: "PANIC", 7: "GENES_OFF",
                    8: "LAYOUT_TAKEN"}.get(t, f"? {t} {a}")
        if t in (1, 2):
            if last.get(t) == line:
                continue
            last[t] = line
        print(line)


# app/phstate.h's ph_state_t, little-endian, padded as C pads it (108 bytes)
STATE_FMT = "<8I9i13h12B2x"
STATE_FIELDS = ("playhead loop_len loop_pos loop_nev loop_cycles out_peak in_peak genes "
                "seq_step loop_note play_note arp_at keys_pitch trk_step0 trk_step1 trk_step2 trk_step3 "
                "trk_pos0 trk_pos1 trk_pos2 trk_pos3 env_now lfo_phase0 lfo_phase1 lfo_phase2 lfo_phase3 lfo_out "
                "menv_now0 menv_now1 out_fade "
                "sounding env_stage menv_stage0 menv_stage1 loop_st loop_wait len_now0 len_now1 len_now2 len_now3 cpu "
                "version").split()
Q15 = {"trk_pos0", "trk_pos1", "trk_pos2", "trk_pos3", "env_now", "lfo_phase0", "lfo_phase1", "lfo_phase2", "lfo_phase3",
       "lfo_out", "menv_now0", "menv_now1", "out_fade"}


def state_frame(kv):                     # a STATE frame (52) as a phone sends it, hex for a simulator script
    v = dict.fromkeys(STATE_FIELDS, 0)
    v.update(seq_step=-1, trk_step0=-1, trk_step1=-1, trk_step2=-1, trk_step3=-1, version=1)
    for a in kv:
        k, x = a.split("=")
        if k not in v:
            sys.exit(f"phone_check: no field {k}")
        v[k] = int(round(float(x) * 32767)) if k in Q15 else int(x)
    from reel_backup import enc
    body = struct.pack(STATE_FMT, *(v[k] for k in STATE_FIELDS))
    return " ".join(f"{b:02X}" for b in frame(0x52, enc(body)))


ASK = {1: "VIEW", 2: "DELETE", 3: "CLEAR", 4: "SAVE", 5: "REVERT"}


def asks(log):
    for p in frames(open(log, "rb").read()):
        if p[0] == 0x44 and len(p) >= 26:
            v = [get32(p[1 + 5 * i:6 + 5 * i]) for i in range(5)]
            print(f"ASK {v[0]} {ASK.get(v[1], v[1])} {v[2]} {v[3]} {v[4]}")


def put32(v):
    return bytes((v >> (7 * i)) & 0x7F for i in range(5))


def hexf(cmd, body):
    return "sysex " + " ".join(f"{b:02X}" for b in frame(cmd, body))


def main():
    a = sys.argv[1:]
    if a and a[0] == "asks" and len(a) == 2:
        asks(a[1])
        return
    if a and a[0] == "layout" and len(a) >= 2:
        sp = [tuple(int(x) for x in s.split(":")) for s in a[2:]]
        body = put32(1 if sp else 0) + put32(len(sp)) + put32(int(a[1]))
        for st, r in sp:
            body += put32(st) + bytes([r])
        print(hexf(0x53, body))
        return
    if a and a[0] == "view" and len(a) == 6:
        cols = int(a[4])
        lv = [int(x) for x in a[5].split(",")]
        pk = bytes(lv[i] if i < len(lv) else lv[-1] for i in range(cols))
        print(hexf(0x54, b"".join(put32(int(x)) for x in a[1:5]) + pk))
        return
    if a and a[0] == "mod":
        from reel_backup import enc
        kv = [x.split("=") for x in a[1:]]
        body = bytes([len(kv)]) + b"".join(struct.pack("<Bh", int(k), int(round(float(v) * 16383))) for k, v in kv)
        print(hexf(0x57, enc(body)))
        return
    if a and a[0] == "loop" and len(a) >= 2:
        from reel_backup import enc
        ev = [tuple(int(x) for x in e.split(":")) for e in a[2:]]
        raw = (struct.pack("<4I", 0x504F4F4C, int(a[1]), len(ev), 0) +
               b"".join(struct.pack("<IbBBx", t, nt, on, sp) for t, nt, on, sp in ev)) if ev else bytes(4)
        for off in range(0, len(raw), 256):
            print(hexf(0x58, put32(len(raw)) + put32(off) + enc(raw[off:off + 256])))
        return
    if a and a[0] == "settings" and len(a) == 4:
        from reel_backup import enc
        print(hexf(0x56, bytes([int(a[1])]) + put32(int(a[2])) + enc(bytes.fromhex(a[3]))))
        return
    if a and a[0] == "done" and len(a) == 3:
        print(hexf(0x55, put32(int(a[1])) + put32(int(a[2]))))
        return
    if len(sys.argv) >= 2 and sys.argv[1] == "state":
        print("sysex " + state_frame(sys.argv[2:]))
        return
    if len(sys.argv) == 3 and sys.argv[1] == "events":
        events(sys.argv[2])
        return
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    log = sys.argv[1]
    raw = open(log, "rb").read()
    g, sp, cur = bytearray(2048), bytearray(1024), bytearray(12)   # (region 2: cur, nsplice, the splice shown)
    sets = 0
    for p in frames(raw):
        if p[0] == 0x12:                 # (the backup began: the settings as they were then)
            break
        if p[0] != 0x42:
            continue
        region, off, data = p[1], get32(p[2:7]), dec(p[7:])
        dst = (g, sp, cur)[region]
        dst[off:off + len(data)] = data
        sets += 1
    try:
        b = parse(backup(None, log, out=lambda *_: None))
    except Fail as e:
        sys.exit(f"phone_check: the backup in {log}: {e}")
    gs, sps = len(b["settings"]), struct.calcsize("<IB3x8x") * 32
    spl = b["body"][HDR.size + gs:HDR.size + gs + sps]
    bad = []
    if bytes(g[:gs]) != b["settings"]:
        k = next(i for i in range(gs) if g[i] != b["settings"][i])
        bad.append(f"settings differ from byte {k} (block {k // 32})")
    if bytes(sp[:sps]) != spl:
        k = next(i for i in range(sps) if sp[i] != spl[i])
        bad.append(f"the splice table differs from byte {k} (splice {k // 16 + 1})")
    if struct.unpack("<I", cur[:4])[0] != b["cur"]:
        bad.append(f"cur {struct.unpack('<I', cur[:4])[0]}, the backup's {b['cur']}")
    if struct.unpack("<I", cur[4:8])[0] != len(b["splices"]):
        bad.append(f"nsplice {struct.unpack('<I', cur[4:8])[0]}, the backup's {len(b['splices'])}")
    if bad:
        sys.exit("phone_check: " + "; ".join(bad) + f" ({sets} SET frames)")
    print(f"phone_check: the phone's copy matches the FM-1's ({sets} SET frames, settings {gs} B, splices {sps} B)")


if __name__ == "__main__":
    main()
