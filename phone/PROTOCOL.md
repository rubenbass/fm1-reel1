# Phone mode: the protocol (step 2, a draft for the author)

The FM-1 and the companion app talk over the USB cable that already carries the audio: USB-MIDI SysEx, framed as the
full backup's (`app.c`, `tools/reel_backup.py`). Nothing here is built yet. Choices still open are marked **(open)**.

## Who owns what

| | Owner | The other side |
|---|---|---|
| Settings: `G` (`glob_t`, 804 B since 2026-12-02 (GLOBAL's MIDI page; 788 with the LFOs' OFFSET, 784 before)), each splice's own values (`splice[i].p`), `cur` | FM-1 (its knobs and pages write them, as now) | the phone gets every change |
| The splice table (`nsplice`, each splice's `start`, `rate`) | FM-1 (CUT, JOIN, a splice's ends, a delete: as now), from the phone's LAYOUT when the phone loads a reel or links (3e) | the phone gets every change (SET) |
| The reel's audio, `reel_len` | phone | the FM-1 gets the length (LAYOUT) and peaks (VIEW) |
| The sound (`eng_render`), the engine's state (steps, positions, envelopes, LFOs, the loop) | phone | the FM-1 gets ~30 a second, for the screen |
| Keys, PLAY, REC, the loop's buttons, SYNC, NUDGE | FM-1 (events) | the phone plays them |

The rule behind it: one writer for each field, as `engine.h` already has between `app.c` and `engine.c`. The cable takes
the place of the shared memory.

## Frames

As the backup: `F0 7D 52 4C cmd body F7`. Numbers are 5 bytes of 7 bits, low first (`bk_put32`). Binary data is
packed 8 bytes for 7 (a byte of high bits, then the 7 low parts: `bk_enc`). A frame stays at most 360 bytes (the FM-1
sends while `plat_sysex_room() >= 360`). The backup's commands (`01`, `12`, `13`, `21`..`2F`, `31`..`37`) stay as they are.
Phone mode uses `40`..`4F` from the FM-1 and `50`..`5F` from the phone.

| cmd | From | Name | Body |
|---|---|---|---|
| `50` | phone | HELLO | protocol version, the engine's build (a CRC of `engine.wasm`), reel capacity (samples), output rate, its session (a random number) |
| `40` | FM-1 | WELCOME | protocol version, `sizeof glob_t`, `sizeof splice_t`, `NSPLICE`, the session it answers (only that phone links) |
| `45` | FM-1 | BUSY | the session of a HELLO refused: linked to another phone (it keeps asking; linked once the other lets go) |
| `5A` | phone | KEY | the keys held on the phone's page, as the FM-1's keys' bits (C = key 7): played as its own keys |
| `51` / `41` | both | PING | a counter (the other side answers nothing: a PING is the "still here") |
| `42` | FM-1 | SET | region (one byte: 0 `G`, 1 the splice table, 2 `cur` and `nsplice`), offset, data (packed, a 32-byte block) |
| `43` | FM-1 | EVENT | events, each a type byte and its arguments (below) |
| `44` | FM-1 | ASK | a request id, what, 3 arguments (below) |
| `52` | phone | STATE | the engine's state (below), packed |
| `53` | phone | LAYOUT | flags (1: with the table), `nsplice`, `reel_len`; with the table each splice's `start` (5 bytes) and `rate` (1) |
| `54` | phone | VIEW | a request id (0 = the overview), the first sample, the samples, the columns, then each column's loudest (one 7-bit byte each, 232 at most) |
| `55` | phone | DONE | a request id, a result code (0 ok) |
| `57` | phone | MOD | with each STATE: the targets modulated now, packed (below) |
| `59` | phone | PLAY | on (1) or off (0): PLAY pressed on the phone's page, taken as the FM-1's own button |
| `58` | phone | LOOP | the note loop when it changes: its total bytes, this chunk's offset, the chunk (packed, 256 bytes at most) |
| `56` | phone | SETTINGS | a preset loaded on the phone: its `G` and splices' values, by blocks as SET (the FM-1 takes them as a restore's) |
| `4F` / `5F` | both | BYE | (going standalone on purpose: the app closed, the FM-1 asked) |

## Linked and standalone

1. The app sends HELLO every 500 ms until a WELCOME comes back.
2. The FM-1 checks the versions and the sizes. If they don't match, it shows `PHONE: UPDATE APP` (or `UPDATE FM-1`)
   and stays standalone.
3. Linked: the FM-1 sends the whole of `G` and the splices' values (SET, as many frames as it takes, ~1.5 KB packed),
   then `cur` and the events that hold state now (PLAY, the held keys). The phone sends LAYOUT and the overview. Then
   only changes go across.
4. Each side sends a PING every 500 ms (or any frame does the same job). If nothing arrives for 2 s, the link is gone:
   the FM-1 goes standalone and the phone fades out.

Going standalone, the FM-1 has its own reel and settings exactly as they were before it linked: nothing linked is
written to its flash, and its saved settings come back (decided 2026-11-30: a linked setup is the phone's, a preset). Its own engine is idle while linked (no
`eng_render`, so the CPU is free) and fades in on the way back. The screen shows `PHONE` in the header while linked.

## Settings: SET

The FM-1 doesn't track each write in `app.c` (there are hundreds). Instead it splits `G` and the splices' values into
32-byte blocks (25 + 16 blocks) and keeps a 16-bit sum of each (82 B of RAM). Each frame it checks a few blocks. A
block whose sum changed goes across whole. A turned knob shows up within a frame or two. A glide, COPY's fade or a
restore needs no special case: whatever changed is sent.

The phone writes the block into its copy of `G` / `splice[]`, and the engine reads it on its next render, as on the
FM-1. `cur`, `nsplice` and the splice shown are a 12-byte block of their own (region 2, three 32-bit numbers; 3e:
`nsplice` added; 2026-12-01: the splice shown, SELECT's on HOME's pages and ENVELOPE, whose settings the knobs edit).
SETTINGS region 2 at offset 8 scrolls the splice shown from the phone's page, as SELECT; at offset 0 it chooses what
plays (cur).

## Events: EVENT

What `engine.h` holds as requests rather than settings, in two kinds (built in 3c):

**State, as a snapshot whenever it changes** (the phone writes the same variables the engine reads, nothing to
reconstruct; sent again each second, mending a lost frame):

| type | Body | The engine's variables |
|---|---|---|
| 1 KEYS | `held`, `note` + 128, `note_seq`, then `held_n` (one byte) and `held_order` (a byte each) | the keys held, in the order pressed (ARP ORDER), the last note, its counter (a bump: a new note) |
| 2 TRANSPORT | `latched`, `loop_run`, `scrub_on`, `scrub_at`, `scrub_rate`, `fade_to`, `recording`, `rec_cursor`, `key_splices`, `arp_recording` | PLAY, the loop running, REEL's scrub, the output's fade, REC, the keys' modes |

**One-shots, sent where `app.c` makes them** (the engine clears these requests itself, so a watcher could miss them;
queued, 8 at most):

| type | Argument | Was |
|---|---|---|
| 3 LOOP | LC_REC / LC_CLEAR | `loop_cmd` |
| 4 SYNC | | `trk_sync` (SYNC ALL) |
| 5 NUDGE | the track, 1..4 | `trk_nudge` |
| 6 PANIC | | `eng_panic` |
| 7 GENES OFF | | `eng_genes_off` (a splice deleted, the reel cleared, a restore) |
| 8 LAYOUT TAKEN | | (3e) the FM-1 took the phone's table (a LAYOUT with flag 1): from here the phone takes `start`, `rate` and `nsplice` from SET (before it, the FM-1's own table's, which the phone keeps only `.p` of) |

Numbers are 5 x 7 bits, as everywhere. Each snapshot is hashed as SET's blocks are; the keys go out in the frame they
change in (`input()` runs before `ph_tick`).

## The engine's state: STATE (~30 a second)

One record, `ph_state_t` in `app/phstate.h` (108 bytes, ~124 packed: ~3.7 KB/s at 30 a second), defined once for both
ends: the phone's engine fills it (`ph_state_fill`, exported from `phone/wasm/eng_wasm.c` as `state(cpu)`), the FM-1
writes it back into the same variables (`ph_state_apply`), so the screen's code reads what it always did:
`playhead`, `seq_step`, `trk_step[4]`, `trk_pos[4]`, `sounding`, `env_now`, `env_stage`, `lfo_phase[4]`, `lfo_out`,
`menv_now[2]`, `menv_stage[2]`, `loop_st`, `loop_len`, `loop_pos`, `loop_nev`, `loop_note`, `loop_wait`,
`loop_cycles`, `play_note`, `arp_at`, `keys_pitch`, `out_peak`, `in_peak`; the functions' values `eng_len_now` of
each track and `eng_genes_peak`; the phone's CPU; a version (1). The 0..1 and -1..1 values as 16 bits (x 32767).
Each STATE counts as a block for the meters (`renders`).

**MOD** (`57`, 3f), after each STATE: `mod_now[]` (90 targets: the modulated values the pages draw, the EQ's curve,
`mod_pitch` and the rest) as only the targets not at 0: a count, then each target (a byte) and its value x 16383 (16
bits). The FM-1 zeroes the others. `ph_mod_fill` / `ph_mod_apply` in `app/phstate.h`, both ends' code. Usually a few
bytes; 271 at most (every target moving).

**LOOP** (`58`, 3f): the phone's note loop, as `eng_loop_export` writes it (16 bytes, then 8 a note, 256 notes at
most: 2064 B; 4 zero bytes: none), sent whole when it changes (a recording's end, a dub, CLEAR; 4 a second at most
while dubbing), in chunks of 256. The FM-1 puts it into its own engine (idle while linked) with `eng_loop_import`, so
the LOOP page draws it as it always did; LOOP on or off stays the FM-1's (`loop_run`, an event). The FM-1's own loop
goes aside on linking (in the pool) and back on the way out; saving while linked (SAVE, the log) keeps the FM-1's
own, never the phone's.

## The reel: LAYOUT, VIEW, ASK (3e)

Linked, the reel's samples and `reel_len` are the phone's (its reel holds minutes: `reel_cap()` is its capacity from
HELLO), the splice table stays the FM-1's (SET). The FM-1's own reel is never touched while linked: its table goes
aside on linking (in the pool) and comes back on BYE or a lost link, with its own samples as they were.

- **LAYOUT** (`53`): flags, `nsplice`, `reel_len`. Without flag 1, the length only (recording, an ASK done). Flag 2:
  the phone's engine stopped REC itself (the FM-1's REC off too). With flag
  1, the phone's table too (each splice's start, 5 bytes, and rate, 1): on linking and after a reel loaded on the
  phone. The FM-1 checks it (in order, inside the reel, a rate there is), takes it, answers EVENT 8 (LAYOUT TAKEN)
  and sends the table back as SET from there on.
- **The overview** (VIEW, id 0): a column each `reel_cap() / 232` samples, as far as recorded (`reel_len` x 232 /
  `reel_cap()`, rounded up), into the REEL page's and the screensaver's columns (`ui.peak`). After each LAYOUT, and
  every second while recording.
- **A close view**: SPLICE and RECORD ASK for the splice with a sixth either side (`ASK 1`: the first sample, the
  samples, 232 columns), again when the splice or its ends change (10 a second at most) or after a second without an
  answer. The phone answers with a VIEW carrying the ASK's id. Where the close view doesn't reach (a zoom's way out
  and in), the overview's columns stand in. `wv_peak()` in `app.c` reads whichever holds the range.
- **ASK** (`44`): id, what, 3 numbers. An edit ASK goes after the table and `cur` (sent again first), so the phone has
  the table it's about. The phone answers DONE (`55`: the id, 0 ok) where the table says, and LAYOUT after a change.

| what | Arguments | On the FM-1 (`app.c`) | The phone (`eng_wasm.c`) |
|---|---|---|---|
| 1 VIEW | first, samples, columns | `splice_zoom` | `peaks(first, n, cols)`, then VIEW with the id |
| 2 DELETE | the splice, its first sample, its end | `splice_delete`: the table, cur, the sequences' steps (as standalone); not the samples | `reel_cut(d, s0, s1)`: the samples and the note loop's notes; LAYOUT, VIEW 0 |
| 3 CLEAR | | `reel_clear` (FN_CLEARREEL, the last splice deleted): the table | `reel_clear()`; LAYOUT, VIEW 0 |
| 4 SAVE | | SAVE held: no fade, `SAVING ON PHONE`; DONE: `REEL SAVED ON PHONE` / `REEL SAVE FAILED` | a preset kept (the backup's `.reel`: `G`, the splices, the loop, the reel); DONE |
| 5 REVERT | | REVERT: `REVERT ON PHONE`; DONE: `REVERTED` / `REVERT FAILED` | the preset kept, loaded: SETTINGS (`56`) with its `G` and splices, LAYOUT (flag 1), VIEW 0, DONE |

SETTINGS (`56`) is SET's frame from the phone: region 0 (`G`: a block at offset 0 must start with `SET_MAGIC`, else
the frame is not taken), 1 (the splice table) or 2 (`cur`, 4 bytes at offset 0, below `nsplice`; `nsplice` stays the
FM-1's). A preset loaded on the phone's own screen sends the same, and so does a control turned on the phone's page.

**One set of settings (page 15):** the settings are one set that both sides turn. Linking asks whose to start from: the
FM-1's (its SETs into the engine, the page's controls follow) or the page's (the FM-1's SETs in first, then the page's
controls over them, or a preset loaded on the page whole; sent as SETTINGS). Until answered the FM-1's SETs wait. From
then: SET into the engine, counted; the page keeps the FM-1's copy as it knows it, and ~30 a second, once every SET
sent into the engine is in, sends what the engine has that the copy doesn't (`G` blocks; each splice's own values;
`cur`) as SETTINGS. The FM-1 sends it back as SET (its hash changed): the same bytes, nothing moves. The page's
controls follow the engine 5 a second, but one a hand is on. Linked, SPEED .. MORPH on the page change the current
splice's (as the FM-1's knobs), not every splice's. PLAY on the page sends `59`.

**The author's answers (page 17, 2026-11-30):** the page's keys play through the FM-1 (KEY); the FM-1 goes back to its
saved settings when the phone goes, as to its own reel (a linked setup is kept on the browser's side, a preset); one
phone at a time (sessions, BUSY); REC the phone's engine stopped by itself (its reel full, SOS>END at the end) clears
the FM-1's (LAYOUT flag 2). Test: `app/tests/phone_sync.txt`.

**Open: the FM-1 stuck linked (2026-11-30, twice, with the page-15 firmware and Chrome pages about):** it kept
sending SETs, EVENTs and PINGs but took nothing in (no answer to a BYE, the installer, the screen reader) and never went
standalone, as if one phone frame were read again every loop; unplugging it cleared it; no crash in its log. Not
reproduced with the page-17 firmware: 2 minutes of a page's frames (STATE and MOD 30 a second, the overview, LAYOUT, a
40-note LOOP, 232-column views 10 a second, PINGs), PLAY toggled each second, every toggle answered. Next time, before
unplugging: `tools/fm1_remote.py stats` and `log`, the pages open, what was done last.

**Blind spots closed (page 16):** the FM-1's WELCOME and EVENT 8 waited for room (a send waits up to 200 ms for the
computer to read; the main loop with it): now the WELCOME is skipped without room (the phone says HELLO again) and EVENT
8 goes from `ph_tick`, the table's SETs after it. A HELLO while linked (the phone started again, its copy empty):
everything across again at once, its table to give again. The page keeps only the newest of each block while it asks
whose settings; the FM-1's SAVE held keeps the reel in the browser (IndexedDB), so REVERT works after a reload.

Refused while the phone's reel is in (LAYOUT taken or an edit asked): the backup (`37`); while linked: a restore. A
backup would pair the FM-1's samples with the phone's table.

The modulation and the note loop come without asking (MOD, LOOP: 3f), so ASK 6 and 7 aren't used.

## The sound's way out (decided 2026-11-30: b, through the FM-1)

- **a. The phone's own output** (headphones, speaker). Simplest. Latency ~3 ms + the key's way over MIDI (measured:
  page 7 on the iPhone).
- **b. Back into the FM-1** through the USB audio that's already there (`usb_audio_out`: the phone plays into the
  FM-1, `APP_USB_IN`, heard at the FM-1's output). One cable, the FM-1 stays the instrument's output. Costs the USB
  audio's buffering (to measure). The phone's output device is then "REEL-1 FM-1".

The FM-1's USB input takes 44.1 kHz only (an app at 48 kHz sounded metallic: README, Later): the app plays at 44.1 kHz
into it (AVAudioSession's preferred rate; the engine's own rate, no conversion), or the FM-1 gets the 48 kHz input
first.

The author's choice: b. The FM-1 already passes that audio through (MON), so the firmware side is a switch: linked,
the USB input goes to the output at full level. The app's audio output is the FM-1 ("REEL-1 FM-1"); the latency of
that way (the app's buffer + the FM-1's USB audio buffer) is measured in step 3.

## What REC records in phone mode (decided 2026-11-30)

The phone records; `rec_src` keeps its three choices, read there:
- `SRC_IN`: the phone's microphone (or a headset's). In phone mode, IN means the mic. The app asks for the mic once
  (iOS: the record permission; the audio session as play-and-record, routed to the FM-1 for output).
- `SRC_REVERB`, `SRC_OUT`: the engine's own reverb, its whole output, as on the FM-1.

Files loaded in the app (as the test page does) are a fourth way onto the reel, from the app's own screen. The input's
level goes to the FM-1 in STATE (`in_peak`), so the REC page's meter works as now. MON (the input to the output) is the
phone's mic into the engine's output. Leave it at 0 unless on headphones (the mic hears the speaker).

## On the FM-1 (2026-11-30, step 3c installed: FM-1_71900)

The Mac playing the phone (mido): HELLO answered by WELCOME (1, 784, 16, 32); all 42 SET blocks (~1.9 KB) in 180 ms
after it, so at least ~10 KB/s from the FM-1 (STATE needs ~3 KB/s); its PINGs every 500 ms, stopping ~2 s after the
Mac's did (standalone). macOS lists the FM-1's MIDI port as "AMB-1 FM-1": CoreMIDI keeps the first name it saw for
USB ID 1209:0001 (another firmware's); the device itself says "REEL-1 FM-1" (`system_profiler SPUSBDataType`).
`tools/reel_backup.py --port "AMB-1 FM-1"` (or any name with FM-1 in it: the default) works.

## On the FM-1 (2026-11-30, step 3f installed)

The phone to the FM-1, measured from the Mac playing the phone (mido): pairs of a STATE (130 B) and a HELLO (26 B, which
the FM-1 answers with a WELCOME even while linked), 3 s at each rate, the WELCOMEs counted. 15, 30, 60, 120 and 240
pairs a second (up to ~37 KB/s offered): every one answered. 480 a second (~75 KB/s): 1439 of 1440. So the FM-1
takes ten times what STATE needs (~3.7 KB/s at 30 a second), with MOD, VIEW and LOOP on top. (No PINGs from the FM-1
during it: each HELLO restarts its PING timer.)

## Load on the cable

From the phone ~3 KB/s (STATE), plus the overview (240 B, about 1 a second). From the FM-1, under 1 KB/s while
knobs turn. USB-MIDI at full speed carries far more, but the FM-1's SysEx ring and its main loop set the real limit:
measure it first in step 3 (a loop of STATE frames, counting what arrives).

## The companion app (step 4)

Safari has no Web MIDI. First on the iPhone (the author: cross-platform first): the page in a browser app that adds Web
MIDI, MIDIWeb Browser by 5of12 (`README.md`, step 4). Native (Swift: CoreMIDI for the frames, AVAudioEngine with the
engine compiled for arm64, or the WebAssembly in a WKWebView) only for what that can't do. On Android, Chrome with Web MIDI could run the test page as it
is, plus the frames. The test page's iPhone audio fixes (an audio session for playback) carry over.

## In the firmware (step 3)

**3a, done (2026-11-30):** the link. `app.c`'s `ph_*`: HELLO answered by WELCOME (also to a HELLO of another version,
which links nothing and says `PHONE UPDATE APP` / `UPDATE FM-1`), PHONE in the header while linked, a PING every
500 ms, 2 s without a frame from the phone or its BYE: standalone (`PHONE LOST` / `BYE`). RAM: 20 B. Test:
`app/tests/phone.txt`.

**3b, done (2026-11-30):** the settings (SET, `42`: region 0 `G`, 1 the splice table, 2 `cur`; the offset; the
block's bytes packed). 42 blocks of 32 bytes, a 16-bit hash each (a CRC-32's low half) of what went across; 8 hashed a
frame, a changed one sent whole, and one every 100 ms anyway (all in about 4 s), so a change the hash missed is mended.
On linking all 42 go (~1.9 KB). The splice table goes whole; the phone takes each splice's `.p` (bytes 8..15) and keeps
its own start and rate. RAM: ~110 B. Test: `tools/test_phone.sh` (`app/tests/phone_set.txt`: knobs on HOME, FX, GLO and
another splice while linked, then a backup; `tools/phone_check.py` rebuilds the settings from the SETs as a phone
would and compares them with the backup's, byte for byte; a changed SET has to fail it).

**3c, done (2026-11-30):** the events as above. RAM: ~70 B. Test: `app/tests/phone_ev.txt` (two keys held and let
go out of order, PLAY on and off, the loop's REC twice); `tools/phone_check.py events` reads them as a phone would,
and `tools/test_phone.sh` checks them against the expected list.

**3d, done (2026-11-30):** linked, the FM-1's own engine is idle (`app_render` doesn't call `eng_render`): the
phone's sound, its USB audio into the FM-1, goes to the output at the engine's own level (in / 256 x 128 x MASTER: the
same tone measured -24.1 dBFS through the engine and through the link); STATE as above. On BYE or a lost link the
engine runs again from silence (its genes off). RAM: ~100 B. Test: `app/tests/phone_state.txt` (silence when linked,
the phone's tone through, STATE's step, sounding, fade and meter on the screen, the FM-1's own sound after BYE).

**3e, done (2026-11-30):** the reel as above (LAYOUT, VIEW, ASK 1..5, DONE, SETTINGS, EVENT 8; region 2 with
`nsplice`). RAM: 128 B (and 848 B of the pool: the FM-1's table aside, the close view, 4 ASKs waiting). Test:
`app/tests/phone_reel.txt` (the phone's table and overview, SPLICE's close view drawn, a DELETE and a SAVE as ASKs,
the backup refused, BYE: the FM-1's own reel back); `tools/test_phone.sh` checks the ASKs in the log; the engine's
half (`peaks`, `reel_cut`, `reel_clear`) checked in node.

**3f, done (2026-11-30):** MOD and LOOP as above; `eng_loop_empty()` in the engine (LC_CLEAR's, callable with the
engine idle). RAM: 16 B (and 2.4 KB of the pool: the FM-1's own loop aside, a MOD frame; the phone's comes in through
`lbuf`, the loop's buffer for saving). Test: `app/tests/phone_loop.txt` (the phone's modulation into `mod_now`, a loop
of 2 notes and one of 40 in two chunks on the LOOP page, SAVE while linked, BYE and a reboot: the FM-1's own loop of 4
notes back). The engine's half: `mod_frame()` / `mod_ptr()` exported, `loop_out()` as before.

The firmware's side of phone mode is complete, installed and measured on the FM-1 (above). Next: the companion app
(step 4), starting with Web MIDI in Chrome on the test page: page 10 does it (`README.md`, step 3).
Open: a reel full on the phone (its REC stops; the FM-1's `recording` doesn't know yet); settings changed while
linked kept or not.

Roughly, as planned:

- `app_sysex`: the `50`..`5F` commands; a `phone` state (off, linked) with the 2 s timer in `bk_tick`'s place.
- The block sums and SET, EVENT where `app.c` writes the event variables now, STATE into the variables the screen
  reads, LAYOUT into the splice table, VIEW into a 240-byte overview the waveform views draw from in phone mode.
- RAM: about 82 B (sums) + 240 B (overview) + a 360 B frame buffer (the backup's `f[400]` can be shared: they never run
  at once). Today 3.2 KB is free (95068 of 98304).
- The simulator: a script command that plays the phone (sends HELLO, STATE, LAYOUT, VIEW), so the tests run without
  one.
