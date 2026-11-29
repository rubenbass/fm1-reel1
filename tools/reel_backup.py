#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""REEL-1's full backup, over USB-MIDI: the reel's audio, its splices, every setting, the sequences, the note loop.

    tools/reel_backup.py backup FILE.reel [--wav DIR] [--port NAME]   the FM-1's all, into FILE.reel (and WAVs)
    tools/reel_backup.py restore FILE.reel [--port NAME]              back onto the FM-1 (it asks: EDIT yes, HOME no)
    tools/reel_backup.py info FILE.reel                               what a backup holds
    tools/reel_backup.py wav FILE.reel DIR                            a WAV per splice (each at its own rate), and the
                                                                      whole reel at 44.1 kHz

The FM-1 sends a backup while it plays on (a recording going: it says busy). A restore it asks about on its screen
first; it takes the backup a frame at a time, checks it whole (CRC-32), and only then puts it in place and keeps it
(as SAVE held does). Cut short or damaged: the reel the FM-1 had kept comes back, nothing else changes.

FILE.reel: the backup's bytes as the FM-1 sent them (a header: "RLBK", version, the settings' size, splices, the
current splice, the reel's samples, the loop's bytes, the splices' bytes; then those), and a CRC-32 of them at the end.
For the simulator: backup --from-log FILE (its sysex_log), restore --to-script FILE (its sysex lines).
Needs mido with python-rtmidi (as base/tools/fm1_install.py)."""
import argparse
import os
import struct
import sys
import time
import wave
import zlib

ID = bytes([0x7D, 0x52, 0x4C])
CHUNK = 280
HDR = struct.Struct("<4sIIIIIII8x")      # magic, version, gsize, nsplice, cur, len, loop_n, spsize (rsv[2])
SPLICE = struct.Struct("<IB3x8x")        # start, rate (the rest: its settings)
RATES = [44100, 22050, 11025]


def put32(v):
    return bytes((v >> (7 * i)) & 0x7F for i in range(5))


def get32(b):
    return sum((b[i] & 0x7F) << (7 * i) for i in range(5))


def enc(raw):                            # 7 bytes as 8: their high bits first
    out = bytearray()
    for i in range(0, len(raw), 7):
        g = raw[i:i + 7]
        out.append(sum(((x >> 7) & 1) << k for k, x in enumerate(g)))
        out += bytes(x & 0x7F for x in g)
    return bytes(out)


def dec(s):
    out = bytearray()
    i = 0
    while i < len(s):
        hb = s[i]
        i += 1
        for k in range(7):
            if i >= len(s):
                break
            out.append(s[i] | (((hb >> k) & 1) << 7))
            i += 1
    return bytes(out)


def frame(cmd, body=b""):
    return b"\xF0" + ID + bytes([cmd]) + body + b"\xF7"


def ours(f):                             # (the bytes between F0 and F7 of one of REEL-1's frames, else None)
    if len(f) >= 6 and f[0] == 0xF0 and f[1:4] == ID:
        return f[4:-1] if f[-1] == 0xF7 else f[4:]
    return None


class Fail(Exception):
    pass


# ----------------------------------------------------------------------------------------------- the file
def parse(blob):
    if len(blob) < HDR.size + 4:
        raise Fail("not a REEL-1 backup (too short)")
    body, crc = blob[:-4], struct.unpack("<I", blob[-4:])[0]
    if zlib.crc32(body) & 0xFFFFFFFF != crc:
        raise Fail("the backup is damaged (its CRC does not match)")
    magic, ver, gsize, nspl, cur, length, loop_n, spsize = HDR.unpack_from(body)
    if magic != b"RLBK":
        raise Fail("not a REEL-1 backup")
    o = HDR.size
    sett = body[o:o + gsize]
    o += gsize
    spl = body[o:o + spsize]
    o += spsize
    loop = body[o:o + loop_n]
    o += loop_n
    samples = body[o:o + 2 * length]
    if len(samples) != 2 * length:
        raise Fail("the backup is short of its samples")
    splices = []
    for i in range(nspl):
        start, rate = SPLICE.unpack_from(spl, i * SPLICE.size)
        splices.append((start, rate))
    return dict(version=ver, settings=sett, splices=splices, cur=cur, length=length, loop=loop, samples=samples,
                body=body)


def info(b):
    secs = 0.0
    lines = [f"REEL-1 backup, version {b['version']}: {len(b['splices'])} splices, {b['length']} samples, settings "
             f"{len(b['settings'])} bytes, loop {len(b['loop'])} bytes"]
    for i, (s0, r, s1) in enumerate(bounds(b)):
        d = (s1 - s0) / RATES[min(r, 2)]
        secs += d
        lines.append(f"  splice {i + 1}: {s1 - s0} samples at {RATES[min(r, 2)]} Hz, {d:.2f} s")
    lines.append(f"  in all {secs:.2f} s")
    return "\n".join(lines)


def bounds(b):
    sp = b["splices"]
    out = []
    for i, (s0, r) in enumerate(sp):
        s1 = sp[i + 1][0] if i + 1 < len(sp) else b["length"]
        out.append((s0, r, max(s0, min(s1, b["length"]))))
    return out


def write_wav(path, rate, pcm):
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(pcm)


def wavs(b, d):
    os.makedirs(d, exist_ok=True)
    whole = bytearray()
    s = b["samples"]
    names = []
    for i, (s0, r, s1) in enumerate(bounds(b)):
        pcm = s[2 * s0:2 * s1]
        n = os.path.join(d, f"splice-{i + 1:02d}.wav")
        write_wav(n, RATES[min(r, 2)], pcm)
        names.append(n)
        rep = 1 << min(r, 2)             # (the whole reel at 44.1 kHz: a slower splice's samples repeated)
        for k in range(0, len(pcm), 2):
            whole += pcm[k:k + 2] * rep
    n = os.path.join(d, "reel.wav")
    write_wav(n, 44100, bytes(whole))
    names.append(n)
    return names


# --------------------------------------------------------------------------------------------- the link
class Link:
    def __init__(self, port):
        import mido
        outs = mido.get_output_names()
        ins = mido.get_input_names()
        want = port or "FM-1"
        o = [p for p in outs if want in p]
        i = [p for p in ins if want in p]
        if not o or not i:
            raise Fail(f"no FM-1 found among the MIDI ports ({', '.join(outs) or 'none'}): connect it, or --port NAME")
        self.out = mido.open_output(o[0])
        self.inp = mido.open_input(i[0])
        self.mido = mido
        for _ in self.inp.iter_pending():
            pass

    def send(self, f):
        self.out.send(self.mido.Message("sysex", data=list(f[1:-1])))

    def frames(self, secs):              # REEL-1's frames as they come, for secs (each: the bytes after the ID)
        end = time.time() + secs
        while time.time() < end:
            m = self.inp.receive(block=False)
            if m is None:
                time.sleep(0.001)
                continue
            if m.type == "sysex":
                d = bytes(m.data)
                if d[:3] == ID:
                    yield d[3:]
                    end = time.time() + secs   # (each frame: more time)


def backup(link=None, log=None, out=print):
    got = bytearray()
    total = crc = None
    if log:                              # (the simulator's sysex_log: frames one after another)
        raw = open(log, "rb").read()
        fr = []
        i = 0
        while True:
            a = raw.find(b"\xF0", i)
            if a < 0:
                break
            z = raw.find(b"\xF7", a)
            if z < 0:
                break
            p = ours(raw[a:z + 1])
            if p is not None:
                fr.append(p)
            i = z + 1
        source = iter(fr)
    else:
        link.send(frame(0x01))
        source = link.frames(3.0)
    t0 = time.time()
    for p in source:
        cmd = p[0]
        if cmd == 0x37:
            raise Fail("the FM-1 is busy (recording, or a backup going): try again")
        if cmd == 0x12:
            off = get32(p[1:6])
            if off != len(got):
                raise Fail(f"a piece of the backup went missing at {len(got)}: run this again")
            got += dec(p[6:])
            if not log and len(got) % (CHUNK * 64) < CHUNK:
                out(f"  {len(got) // 1024} KB")
        elif cmd == 0x13:
            total, crc = get32(p[1:6]), get32(p[6:11])
            break
    if total is None:
        raise Fail("the FM-1 stopped sending (no end): run this again")
    if total != len(got) or zlib.crc32(got) & 0xFFFFFFFF != crc:
        raise Fail("the backup arrived damaged: run this again")
    if not log:
        out(f"  {len(got)} bytes in {time.time() - t0:.1f} s")
    return bytes(got) + struct.pack("<I", crc)


def restore_frames(body):
    crc = zlib.crc32(body) & 0xFFFFFFFF
    fr = [frame(0x21, put32(len(body)) + put32(crc))]
    for o in range(0, len(body), CHUNK):
        fr.append(frame(0x22, put32(o) + enc(body[o:o + CHUNK])))
    fr.append(frame(0x23))
    return fr


def restore(link, body, out=print):
    fr = restore_frames(body)
    link.send(fr[0])
    asked = False
    for p in link.frames(5.0 if not asked else 35.0):
        if p[0] == 0x31:
            asked = True
            out("  the FM-1 asks: press EDIT on it to restore (HOME: no)")
            break
        if p[0] in (0x36, 0x37):
            raise Fail("the FM-1 cannot take it now (recording, saving, or the file is wrong for it)")
    if not asked:
        raise Fail("the FM-1 did not answer: is REEL-1 running on it?")
    go = None
    for p in link.frames(35.0):
        if p[0] in (0x32, 0x33, 0x36):
            go = p[0]
            break
    if go != 0x32:
        raise Fail("not restored: the FM-1 said no (or nobody answered)")
    t0 = time.time()
    for k, f in enumerate(fr[1:-1]):
        for attempt in range(3):         # each frame: its answer (the FM-1's pace)
            link.send(f)
            ok = False
            for p in link.frames(1.5):
                if p[0] == 0x34:
                    ok = True
                    break
                if p[0] == 0x36:
                    raise Fail("the FM-1 stopped the restore: its reel as kept is back, nothing else changed")
            if ok:
                break
        else:
            link.send(frame(0x2F))
            raise Fail("the FM-1 stopped answering: its reel as kept comes back")
        if k % 64 == 63:
            out(f"  {(k + 1) * CHUNK // 1024} KB")
    link.send(fr[-1])
    for p in link.frames(5.0):
        if p[0] == 0x35:
            out(f"  restored ({len(body)} bytes in {time.time() - t0:.1f} s); the FM-1 keeps it now (as SAVE held)")
            return
        if p[0] == 0x36:
            raise Fail("the FM-1 found the backup damaged: its reel as kept is back, nothing else changed")
    raise Fail("the FM-1 did not say it was done")


def main(argv=None):
    ap = argparse.ArgumentParser(description="REEL-1's full backup over USB-MIDI")
    sub = ap.add_subparsers(dest="cmd", required=True)
    a = sub.add_parser("backup")
    a.add_argument("file")
    a.add_argument("--wav")
    a.add_argument("--port")
    a.add_argument("--from-log")
    a = sub.add_parser("restore")
    a.add_argument("file")
    a.add_argument("--port")
    a.add_argument("--to-script")
    a = sub.add_parser("info")
    a.add_argument("file")
    a = sub.add_parser("wav")
    a.add_argument("file")
    a.add_argument("dir")
    args = ap.parse_args(argv)
    try:
        if args.cmd == "backup":
            print("backing up the FM-1's reel, splices and settings ...")
            blob = backup(None if args.from_log else Link(args.port), args.from_log)
            open(args.file, "wb").write(blob)
            b = parse(blob)
            print(info(b))
            print(f"written: {args.file}")
            if args.wav:
                for n in wavs(b, args.wav):
                    print(f"written: {n}")
        elif args.cmd == "restore":
            b = parse(open(args.file, "rb").read())
            print(info(b))
            if args.to_script:              # (the simulator: the frames as its script's sysex lines)
                with open(args.to_script, "w") as f:
                    fr = restore_frames(b["body"])
                    f.write("sysex " + fr[0].hex(" ") + "\nwait 50\n")
                    f.write("tap EDIT\nwait 50\n")
                    for x in fr[1:-1]:
                        f.write("sysex " + x.hex(" ") + "\nwait 2\n")
                    f.write("sysex " + fr[-1].hex(" ") + "\n")
                print(f"written: {args.to_script}")
            else:
                restore(Link(args.port), b["body"])
        elif args.cmd == "info":
            print(info(parse(open(args.file, "rb").read())))
        elif args.cmd == "wav":
            for n in wavs(parse(open(args.file, "rb").read()), args.dir):
                print(f"written: {n}")
    except Fail as e:
        print(f"reel_backup: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
