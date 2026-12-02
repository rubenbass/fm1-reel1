#!/usr/bin/env python3
"""REEL-1's load, read from the FM-1 over USB-MIDI (SysEx 0x60): CPU now, its highest since the last ask, the page,
xruns since the start. For comparing pages, settings and builds on the device itself.
    tools/fm1_cpu.py [SECONDS] [EVERY_MS]       (default 10 s, every 500 ms; prints each reading, then the summary)"""
import sys, time
import mido

def main():
    secs = float(sys.argv[1]) if len(sys.argv) > 1 else 10.0
    every = float(sys.argv[2]) / 1000 if len(sys.argv) > 2 else 0.5
    name = next(n for n in mido.get_output_names() if "FM-1" in n)
    i, o = mido.open_input(name), mido.open_output(name)
    for _ in i.iter_pending():
        pass
    now, hi, x0, x1, page, end, miss = [], 0, None, None, None, time.time() + secs, 0
    while time.time() < end:
        o.send(mido.Message("sysex", data=[0x7D, 0x52, 0x4C, 0x60]))
        t = time.time() + 1.0
        got = None
        while time.time() < t and not got:
            for m in i.iter_pending():
                d = list(m.data) if m.type == "sysex" else []
                if d[:4] == [0x7D, 0x52, 0x4C, 0x60] and len(d) >= 10:
                    got = d[4:]
            time.sleep(0.005)
        if not got:
            miss += 1
            print(f"{time.strftime('%H:%M:%S')} no answer")
            if not now and miss >= 3:
                print("no answer (a build without the readout?)")
                return 1
            continue
        c, h, page, x = got[0], got[1], got[2], got[3] | got[4] << 7 | got[5] << 14
        x0 = x if x0 is None else x0
        x1 = x
        now.append(c)
        hi = max(hi, h)
        print(f"{time.strftime('%H:%M:%S')} cpu {c:3d} %  highest {h:3d} %  page {page}  xruns {x}")
        time.sleep(every)
    print(f"summary: cpu avg {sum(now) / len(now):.1f} %, min {min(now)}, max {max(now)}, highest seen {hi} %, "
          f"xruns +{x1 - x0}, page {page}, unanswered {miss}")
    return 0

if __name__ == "__main__":
    sys.exit(main())
