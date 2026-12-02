# REEL-1

A tape-reel sampler for the M-VAVE FM-1, after the idea of a microsound reel: audio from a phone or computer, played
into the FM-1 over USB, is recorded into a reel, cut into splices and played back as overlapping genes, on four tracks
that can drift apart. New in 5.0: a **MIDI page** (clock in and out, tracks that follow it, notes in and out, over USB
and the TRS jack) and, as a beta, **phone mode**: a web page, **https://rubenbass.github.io/fm1-reel1/**, runs
REEL-1's own sound engine (the same code) on a phone or computer with a reel of three minutes, and the FM-1 becomes
its controls and its screen, with the sound coming out of the FM-1 ([how](#phone-mode-beta)). Built on [fm1-base](https://github.com/charlesvestal/fm1-base) (`base/`, a git submodule, with
felucca-bsp inside).

![REEL-1](docs/card.png)

**Status: 5.0** (4.0 the first public release): four tracks that drift apart (TAPE or GRAIN pitch), a sequencer and a
note loop, COPY between tracks, ARP and chords, delay, reverb with freeze, a graphic EQ, LFOs (with OFFSET) and mod
envelopes, macros, undo, a full backup to the computer, a MIDI page, and phone mode (beta). Unofficial firmware, free and without
warranty: install it at your own risk (your FM-1 can always go back, see Install).

## Install

1. Download `reel-5.0.fwsc` from this repository's
   [Releases](https://github.com/rubenbass/fm1-reel1/releases).
2. Install it as any FM-1 firmware package: with the updater you use for FM-1 firmwares (a web installer or
   M-Flasher), or from a computer with Python 3 and `mido` + `python-rtmidi`:
   `python3 base/tools/fm1_install.py reel-5.0.fwsc` (the FM-1 on USB). The update loader is inside the package; an
   install cut off finishes the next time.
3. To go back: install M-VAVE's own firmware (V15) or any other FM-1 firmware the same way.

Your reel and settings live in the FM-1's flash: another firmware may overwrite them, so take a backup first
(`tools/reel_backup.py`, below). Works on both flash chips the FM-1 has shipped with.

## Getting started: the FM-1 on its own

1. **Sound in.** Connect a phone or a computer to the FM-1's USB-C port. The FM-1 appears as an audio output called
   `REEL-1 FM-1` (a Mac may show an older name, "AMB-1 FM-1"). Choose it as the output and play something. Set the
   phone or computer to 44.1 kHz. Lightning iPhones need Apple's Lightning to USB 3 Camera Adapter, USB-C iPhones a
   USB-C data cable.
2. **Record.** Press REC to start and REC again to stop: the recording becomes a splice on the reel. Record a few
   splices. The reel holds 2.7 s at 44.1 kHz (5.4 s at 22 kHz, 10.9 s at 11 kHz: GLO, part 3 PITCH, REC RATE).
3. **Play.** The keys play the splices (on HOME's pages from C4, one a key, at their own pitch; an octave up or down
   pitched). PLAY plays the reel on its own. K1..K4 on HOME's REEL page shape the genes: SPEED, SIZE, SLIDE, MORPH.
4. **Shape it.** SELECT scrolls which splice's settings you see and edit (it never changes what plays). On SPLICE,
   K1/K2 move its start and end; ALGO and EDIT do CUT, JOIN, DELETE. ENV shapes each splice's envelope.
5. **Sequence and tracks.** SEQ, SEQUENCE: program the steps with the keys, PLAY runs them. TRACKS: four tracks, each
   its own sequence, drift and pitch. LOOP records what you play on the keys and plays it round.
6. **Effects and movement.** FX: reverb (with freeze), delay, EQ. LFO and ENV's MOD ENV move almost any value
   (TARGET, DEPTH, OFFSET); GLO, MOD lists every modulation and turns each source on or off.
7. **Keep it.** SAVE keeps the settings and the note loop; SAVE held a second keeps the reel too. They come back at
   power on.

Every control and page is in [The panel](#the-panel-v3) below.

**MIDI.** GLO, its third page (PRESET): MIDI, over USB and the TRS jack (in only; REEL-1 has no Bluetooth). SELECT
picks one of five parts, the knobs its settings; all off at first, so REEL-1 keeps its own tempo (SEQ's BPM) and
plays no incoming MIDI until you turn something on:

| Part | K1 | K2 | K3 |
|---|---|---|---|
| CLOCK IN | USB on/off | TRS on/off | DIV: its tempo x 1/4, 1/2, 1, 2, 4 |
| FOLLOW | TRACKS that follow it (ALL, or any of 1 .. 4) | START: Start / Stop run PLAY (ON/OFF) | RESET: Start sends them to step 1 (ON/OFF) |
| CLOCK OUT | USB on/off | DIV | START: Start / Stop sent with PLAY |
| NOTES IN | USB on/off | TRS on/off | CHANNEL: ALL or 1 .. 16 |
| NOTES OUT | USB on/off | CHANNEL 1 .. 16 | SEND: BOTH, KEYS, SEQ (track 1's sequence) |

- **Following a clock:** the tracks chosen run at its tempo (their DRIFT still on top) and are kept on its beats
  (pulled up to 5 %; half a beat off or more, after a pause or another DIV, they take its count from there). The
  others, and everything when the clock stops for 0.6 s, run on SEQ's BPM. Track 1 following: its ARP and synced
  LFOs go with it. The graph shows the clock's tempo (x DIV), or NO CLOCK.
- **RESET** (ALGO, EDIT): the following tracks from step 1, now; MIDI Start does it too (RESET on).
- **Clock out:** 24 ticks a beat at track 1's tempo (SEQ's BPM, or the clock it follows) x DIV.
- **Notes in** play as the keys (C4 = MIDI 60, OCT counted); **notes out:** the keys you play (not MIDI's own),
  and track 1's sequence (its steps' notes, C4 = 60), velocity 100.
- Whatever isn't turned on is read and let go. (Before 5.0 it was left waiting, and a clock filled the FM-1's MIDI
  queue within a second: the computer's USB-MIDI stopped getting through, the installer and the backup too, until
  the FM-1 was switched off and on; a replug was not enough.)

## Phone mode (beta)

The FM-1 links to a web page that runs REEL-1's sound engine. The page has a reel of 3 minutes (the FM-1 holds 2.7 s),
loads WAV files and keeps presets. The FM-1 is its controls and its screen: knobs, keys, pages, the waveform, the
meters all work as usual, and the page's sound plays out of the FM-1. Unlink, and the FM-1 is exactly as it was: its
own reel, its own saved settings.

**What you need:** REEL-1 5.0 on the FM-1 (the page and the firmware go together: with 4.x it doesn't link), and the
page **https://rubenbass.github.io/fm1-reel1/** in a browser with Web MIDI:
- a computer or an Android phone: Chrome or Edge;
- an iPhone: [MIDIWeb Browser](https://apps.apple.com/app/midiweb-browser/id6757226617) (free; Safari has no Web
  MIDI).

**Link:**
1. Connect the FM-1 to the phone or computer by USB.
2. Open the page and press **Start sound**.
3. Press **Link to FM-1** and allow MIDI when the browser asks. The FM-1 shows `PHONE` in its header.
4. Answer **Whose settings?**: *The FM-1's* (the page takes the FM-1's settings) or *This page's* (the FM-1 takes the
   page's sliders, or a preset you loaded there). From then on there is one set of settings: a knob on the FM-1
   moves the page's slider, and the page's slider changes the FM-1.
5. **The sound out of the FM-1:** on a computer, choose the FM-1 under *Output device* (press *Show the devices'
   names* if the list has no names; the page switches to the FM-1 by itself when it can). On a phone, the phone sends
   its sound to the FM-1 once it's connected.

**While linked:**
- REC records into the page's reel; SOURCE IN is the page's input (switch the microphone on in *Input*), REVERB and
  OUT as usual. DELETE, CLEAR REEL, SAVE held (`REEL SAVED ON PHONE`) and REVERT act on the page's reel.
- The page's *Save preset* keeps the whole setup (the settings, the splices, the note loop, the reel) as a file; load
  it again with *Load WAV or preset*. Linked, it goes to the FM-1 too.
- The page's keys, PLAY and Splice slider act as the FM-1's own.
- A backup or a restore of the FM-1 waits until it's unlinked.

**Unlink:** press *Unlink*, close the page, or pull the cable. The FM-1 lets go within 2 seconds and fades the
page's sound out (no click), then plays its own reel with its own saved settings again: a setup made while linked is
kept on the page's side, as a preset.

**Known limits (beta):**
- iPhone: with the iPhone's own microphone chosen, iOS plays the sound through the iPhone, not the FM-1. Use the mic
  to record, then switch it off to hear the FM-1 again.
- One page at a time: a second page gets "linked to another page" and waits.
- A Bluetooth speaker as the page's output may crackle; the *Buffer* setting helps.
- The FM-1's USB audio takes 44.1 kHz.

How the link works: `phone/README.md` and `phone/PROTOCOL.md`. Running the page from this repository on a computer:
`python3 phone/serve.py`, then http://localhost:8765.

## Versions

Each kept as a tag and a package in `releases/` (install one with `base/tools/fm1_install.py releases/NAME.fwsc`):

| Version | Tag | Package | What it is |
|---|---|---|---|
| v1 | `v1` | `reel-1-v1.fwsc` | the first: record from USB, splices, genes |
| v2 | `v2-final` | `reel-1-v2.fwsc` | effects, envelopes, ARP, sequence, loop, the reel saved, the old panel |
| v3 | `v3` | `reel-1-v3.fwsc` | the panel made over, LFOs, mod envelopes, MACRO, the save log, the SAVE scene |
| 4.0 | `v4.0` | `reel-4.0.fwsc` (a GitHub release) | the first public release: four tracks, drift, TAPE / GRAIN, the full backup, and everything since v3 |
| 4.1 | `v4.1` | `reel-4.1.fwsc` (a GitHub release) | COPY (a track's steps, locks, settings to another or all, now or fading over 3 s); the TRACKS page as double helices; LFOs and mod envelopes on/off, the MOD page (DEPTH 0 .. 200 %, ALL MOD); new targets: each track's LENGTH, each step's splice |
| 5.0 | `v5.0` | `reel-5.0.fwsc` (a GitHub release) | phone mode (beta): the FM-1 linked to a web page running its engine (three minutes of reel, presets, WAV files), one set of settings both sides turn; the GLOBAL page (MIXER, GLOBAL, PITCH in one) and the MOD page (a route's DEPTH, its LFO's OFFSET, its source on/off); LFO OFFSET; FINE as a modulation target; SELECT scrolls the splice shown, never what plays; the DELAY page shows both rows; GLOBAL's MIDI page (clock in and out, tracks that follow it, notes in and out, USB and TRS); a chord at one note's cost; the CPU guard reacts to clicks |

## The full backup to the computer

`tools/reel_backup.py backup FILE.reel --wav DIR` takes everything from the FM-1 over USB-MIDI while it plays on: the
reel's audio, its splices, every setting, the four tracks' sequences, the note loop (a CRC-32 over it all), and writes
a WAV for each splice (at its own rate) and one of the whole reel. `tools/reel_backup.py restore FILE.reel` puts it
back: the FM-1 asks on its screen (EDIT yes, HOME no), takes it frame by frame, checks it whole, and only then puts it
in place and keeps it (as SAVE held); a cut or damaged transfer leaves the reel it had kept. `tools/test_backup.sh`
runs a backup and its restore, refusal and damage in the simulator.

## The source

This repository (`rubenbass/fm1-reel1`, MPL-2.0), its `base/` (`rubenbass/fm1-base`, branch `reel-usb-in`: fm1-base
with the APP_USB_IN hook) and that one's `bsp/` (`rubenbass/felucca-bsp`, branch `reel-sinc`: felucca-bsp with the
USB input's sinc resampler). The bsp change is also kept here as `patches/felucca-bsp-uac-sinc.patch` (one commit on
hugelton/felucca-bsp's main: `git am` it there). A fresh copy:
`git clone --recurse-submodules https://github.com/rubenbass/fm1-reel1`.

## Credits

Built on [fm1-base](https://github.com/charlesvestal/fm1-base) by Charles Vestal and felucca-bsp, from Felucca by Leo
Kuroshita (Hügelton Instruments). The wrestler in the SAVE scene is the 19-Zoll Stammtisch's mascot, used with their
permission. Made by Ruben Bass, with Claude (Anthropic) writing much of the code.

## The panel (v3)

One rule for each control:

- **The section buttons** (HOME, ENV, LFO, FX, GLO, ARP, SEQ, SEL) open their section at the page last used there;
  pressed again, they go back to HOME's page last used (HOME again: REEL).
- **PRESET** turns the pages within the section (the header shows which: 2/3).
- **SELECT** moves within the page: the splice whose settings are shown (HOME's pages, ENVELOPE), the sequence's step (SEQUENCE, STEP,
  STEP ENV: past a track's last step on into the next track's first, track 1 .. 4, the header saying which), the route (an LFO's, a mod envelope's: K3 and K4), or, on MACRO, every value there is.
  On HOME's pages and ENVELOPE, SELECT scrolls whose settings the knobs show and edit (and SPLICE's ends, CURSOR,
  DELETE, JOIN, RECORD's sound on sound); it never changes what plays. The keys, the sequence and the note loop choose
  what plays. The splice shown stays where you left it: the sequence and the loop never move it; a splice chosen to
  play (a key, a linked phone, a new recording, CUT, JOIN, DELETE) is shown at once.
- **K1..K4** are the page's values.
- **ALGO** goes through the page's functions (shown on the screen); **EDIT** does the one shown. A delete, a revert,
  a reset or a clear asks first: EDIT again within 5 s. A page with one function: ALGO turned does it (once a turn;
  one that asks: ALGO turned again).
- **EDIT held + OCT- / OCT+**: undo / redo (six changes back: values, splices, steps, switches; a change is what moved
  until the controls rest; a recording, a delete, a clear, a revert or a restore starts the history again, the audio
  not being in it). EDIT alone does its function when let go. The values glide back (about half a second), as they
  do for EQ's FLAT and MACRO's REVERT; a choice (a shape, a target) changes at once.
- **The CPU**: at 90 % or more (near where the sound may click), shown in red at the screen's bottom for 2 s (its highest of the last 2 s), on any page.
- **PLAY** plays / stops; **REC** records (RECORD's MODE and SOURCE); **SAVE** keeps the settings and the note loop
  (held a second: the reel too); **OCT- / OCT+** the keys' octave (-4 .. +4); **SEL** the MACRO section.

| Section | Page (PRESET) | K1 | K2 | K3 | K4 | SELECT | ALGO's functions (EDIT) |
|---|---|---|---|---|---|---|---|
| HOME | REEL | SPEED (-2x .. 2x, backwards below 0) | SIZE | SLIDE | MORPH | splice | KEYS (splices / pitch), CUT (at the play position), JOIN (to the splice before) |
| | SPLICE (zoomed on the splice; another chosen: out to the reel, back in) | START (64 samples a slow detent, heard from as it turns) | END | | CURSOR (where SOS starts; green) | splice | CUT, JOIN, DELETE (asks; the reel closes up, the time freed) |
| | RECORD (zoomed as SPLICE; the play position dim, the CURSOR green) | MODE (NEW splice; SOS: into the splice from the CURSOR, round and round; SOS>END: from the CURSOR to its end, then stop) | SOURCE (input, reverb, output) | SOS (the new sound's share; 100 %: replaces) | CURSOR (as SPLICE's) | splice | REVERT (asks; crossfades into the reel saved), CLEAR REEL (asks) |
| ENV | ENVELOPE (the splice's) | ATTACK | DECAY | SUSTAIN | RELEASE | splice | RESET (asks) |
| | STEP ENV (the sequence step's own) | ATTACK | DECAY | SUSTAIN | RELEASE | step | CLEAR STEP (asks) |
| | MOD ENV 1, 2 (AD, from each note or step) | ATTACK | DECAY | TARGET | DEPTH (-100 .. 100) | route 1 / 2 | ON/OFF (ALGO turned; its settings kept) |
| LFO | LFO 1 .. 4 | RATE (Hz, or synced a length: 8 bars .. 1/32) | SHAPE | TARGET, or OFFSET (SELECT's third) | DEPTH (-100 .. 100) | route 1 / 2 / OFFSET | SYNC (free / BPM), RETRIG (from each note), ON/OFF (its settings kept) |
| FX | REVERB (the room drawn: deeper with SIZE, duller with DAMP, more echoes with MIX, grains in the air with MORPH, icy when frozen) | SIZE | DAMP | MIX | MORPH (added to every splice's own) | | FREEZE (the live sound over it), FREEZE ONLY |
| | DELAY (after the Mimeophone; the wrestler and Claude pulling the tape loop: as fast as the time is short, white when held; the other row's values below it, dim) | ZONE / SKEW | RATE / COLOR | REPEATS / HALO | MIX / HOLD | the knobs: TIME or TONE (the row orange) | HOLD |
| | EQ (graphic, at the end of the chain; its curve drawn) | 63 / 1K / LOW | 125 / 2K / HIGH | 250 / 4K | 500 / 8K (each +-12 dB, 0.5 dB a step) | the bank: 63 .. 500, 1K .. 8K, or LOW + HIGH (each four bands moved together: for MACRO) | FLAT (asks; glides to 0) |
| GLO | GLOBAL: MIXER, GLOBAL and PITCH in one. At the top each track's fader, and with PITCH chosen its pitch beside it (a reel or grains, its TUNE); a level turned in MIXER: the faders alone, the whole place, a moment. Below it the three parts, 1 MIXER, 2 GLOBAL, 3 PITCH (SELECT: the one the knobs turn, marked), then the knobs' row of that part. The ALGO row: TAIL, the room left, the CPU, the battery | MIXER: TRACK 1 level (turned fast, further) / GLOBAL: PITCH (glides) / PITCH: MODE (TRACKS: each its own; ALL TAPE; ALL GRAIN) | TRACK 2 / FINE / GRAIN (20 .. 320 ms) | TRACK 3 / LEVEL / REC RATE (the next recording's: 44.1, 22, 11 kHz) | TRACK 4 / MON (the input heard) / KEYS TO (the tracks the keys' pitch moves: 1 .. 4, any of them) | the part: MIXER, GLOBAL, PITCH | ALGO turned: TAIL (a new note: the sound before fades over 5 ms .. 5 s, or RING: it rings out, layered) |
| | MOD (every modulation route: its target, how far it moves now; a source off dim, OFF; the route chosen marked) | DEPTH (the route's) | OFFSET (its LFO's; a MOD ENV: none) | ON/OFF (its source: as its own page's) | ALL (every route's depth x 0 .. 200 %, 100 % as set) | a route (those with a target) | ALL MOD on/off (ALGO turned) |
| | MIDI (each part's settings in a row, the chosen one bright, the clock in's tempo; below, the five parts, SELECT's marked) | the part's (see [MIDI](#getting-started-the-fm-1-on-its-own)) | | | | the part: CLOCK IN, FOLLOW, CLOCK OUT, NOTES IN, NOTES OUT | RESET (the following tracks to step 1) |
| ARP | ARP | DIV | PATTERN (up, down, up-down, random, order, REC) | OCTAVES | GATE | | ARP on/off, REC NOTES (from the keys), CLEAR NOTES |
| | CHORD | CHORD | INVERT | SPREAD | | | |
| | SCALE (the ARP's notes) | SCALE | ROOT | | | | |
| SEQ | TRACKS (four playheads, each a double helix, reaching below the graph: a SEQ track a twist a step (its lobes count its steps; breathing in place), its base pairs in each lobe, the one playing lit, a rest empty; a HOLD track flowing, its base pairs its splice's waveform, PAN the side filled; the track chosen orange; at the right its drift, a symbol for its pitch's way (two tape reels: TAPE; a few grains: GRAIN) and its pitch) | MODE (SEQ: its sequence; HOLD: its first step's splice on and on, its own pitch) | DRIFT (-5.00 .. 5.00 %: SEQ its clock, HOLD its speed) | PITCH (TAPE: the speed with it; GRAIN: the time kept), or TUNE (-24 .. 24 semitones: ALGO's K3) | PAN | track 1 .. 4 (the one the SEQ pages edit) | TRACK on/off, SYNC ALL, NUDGE (a step on), K3: PITCH MODE / TUNE |
| | SEQUENCE (the track chosen's; in the reel's place a column a step: its splice, SPEED, PITCH, SIZE, envelope, its own bright) | SPLICE (of the step, or REST) | LENGTH | ADVANCE (END: the splice once; 1/16 .. 2 bars) | BPM | step | MODE (SEQ / HOLD), CLEAR STEP (asks), CLEAR TRACK (asks) |
| | STEP (the track's step's own, over its splice's) | SPEED | SIZE | PITCH | | step | CLEAR STEP (asks) |
| | LOOP (its notes drawn as recorded, a bar each; where it is) | SEND (notes, or the sequence's pitch) | SYNC (whole patterns) | TO (the tracks it plays on: 1 .. 4, any of them) | LOOP on/off | | REC LOOP (rec, end, dub), CLEAR LOOP (asks) |
| | COPY (FROM's track as a double helix, an arrow down, TO's below (ALL: the others named); FROM green, TO pink, what goes bright) | FROM (track 1 .. 4: at first the one the SEQ pages edit) | TO (track 1 .. 4, or ALL the others) | WHAT (STEPS: splices, LENGTH, ADVANCE; LOCKS: the steps' own ENV, SPEED, SIZE, PITCH; SETTINGS: MODE, DRIFT, PITCH, TUNE, LEVEL, PAN; or any of them together) | MODE (NOW; FADE 3S: the target out over 1.5 s, copied, in over 1.5 s) | | COPY (asks: ALGO again; undo takes it back) |

The loop on track 1 while its sequence plays (SEND NOTES or PITCH): the sequence's pitch, its splices its own. On tracks 2..4: their pitch. The LFOs' and the mod envelopes' targets now include EQ LOW and EQ HIGH (the four low bands, the four high, +-12 dB); PAN moves every track's. A value modulated shows where it is now in pink (moving) and where it was set in green (its figure, a marker under it).
| SEL | MACRO (one page: eight knobs in two rows, PRESET the row the knobs are on, orange) | the value put on K1 | on K2 | on K3 | on K4 | find one (values, then functions): a knob takes a value, one of the top four keys a function | CLEAR MACROS (asks; the row's), REVERT TO SAVED (every macro's value as last saved, gliding back: a splice's as the reel kept) |

MACRO's top four keys: a function put there (FREEZE, HOLD, ARP, REC LOOP...) is done from any page by its key, which
blinks slowly (lit while the function is on) and no longer plays.

An LFO's OFFSET (-100 .. 100, SELECT's third on its page, K3) moves its wave up or down, kept within -1 .. 1: at +100 it
runs 0 .. 1 and never through 0 (a target moved one way only), at -100 0 .. -1, at 0 as before.

The LFOs' and the mod envelopes' targets: SPEED, PITCH, FINE (+-100 cents at a full depth; right after PITCH), SIZE, SLIDE, MORPH, LEVEL, PAN, the delay's TIME, REPEATS and
MIX, HALO, COLOR, the reverb's SIZE and MIX, the ARP's GATE, and the LFOs' own rates. On the LFO and envelope pages
the reel's place shows the wave (a dot where it is) or the envelope (a dot on the curve where it is now). Also each track's LENGTH (T1 LEN .. T4 LEN: up to +-8 steps from its own; the SEQUENCE page and the helices show the length as modulated, the steps past its own LENGTH with their splice in grey) and each step's splice (T1S1 .. T4S16: moved over the reel's splices, full depth all of them; a rest stays a rest), taken at the step's start. TARGET offers only the steps a track plays (within its LENGTH; a HOLD track: its first; track 1 held: none).

Phasing, after Reich: two tracks on the same steps, one with a little DRIFT (+0.50 % say), start together and slide
apart a step at a time (at +5.00 %, a step every 20; tests/tracks.txt measures it); two tracks HOLDing the same splice
at slightly different speeds phase as two tape machines do. PLAY starts every track that is on; the keys, the ARP and
the loop stay with track 1. MACRO can hold any track's MODE, DRIFT, LEVEL or PAN.

PITCH, TAPE or GRAIN: as a tape, a note up plays faster and shorter (a HOLD or END track's loop shortens and slides away
from the others); in GRAIN a track goes through its splice (SLIDE .. SIZE) at its speed alone and plays grains from where
it is at the pitch, so tracks at different pitches stay together (tests/grain.txt). A little grainier; about twice the
genes. Above 95 % CPU, or at the first click (the sound late: the CPU's reading is an average and misses the peaks),
fewer genes play at once (the sound thins rather than crackles); back below 85 % and after 3 s without a click,
but not up to where it clicked until 20 s without one (tests/xrun.txt). A CHORD costs what one note does: its tones
share the note's genes, each one as many times less often as the chord has tones, so ARP off never costs more than
ARP on (it was a gene set for each tone: MAJ7 four times a note's, clicks at 98 %, 2026-12-02; tests/chordcost.txt).
A chord's tones are a little sparser at a low MORPH, and struck one after another, at most 10 ms apart (too short
to hear as a strum), so they never all start at once: no CPU peak on each step. A track's new
gene still starts on time and its oldest fades out instead, so the tracks keep their time (tests/genecap.txt). RECORD's SOS
from the REVERB or the OUTPUT (the reel itself in them) is held near -6 dB peaks, so it no longer builds up to full
scale. HOME's SPLICE shows its splice zoomed (an eighth either side); ARP, CHORD and SCALE draw their notes.

Track 1 keeps the pitch of the key played last (a key, the ARP, the loop): every page's header shows it in pink
(+7 next to SPLICE), and track 1's TRACKS lane too. In TAPE that pitch is its speed as well, so a transposed track 1
runs away from tracks 2..4 (its key at its own pitch, C4 lit, brings it back; or GRAIN keeps it in time).

The keys: on HOME's pages the splices (up to 12 from C4 at their own pitch, lit; an octave up and down pitched,
glowing; the chosen one blinking; more than 12: a key each), or with KEYS the current splice's pitch; on SEQUENCE
the step's splice (then the next step); with REC NOTES the ARP's notes; with REC LOOP the loop's; elsewhere the
pitch (C4 as recorded, its key lit). A sequence's steps play as notes (each one's envelope, released before its
end). A minute untouched: the screensaver (a globe, a cloud a splice).

The reel: 120,000 samples: 2.7 s at 44.1 kHz, 5.4 s at 22 kHz, 10.9 s at 11 kHz (each splice keeps its rate, with
half-band filters on the way in and out).

SAVE held a second keeps the reel, its splices, each splice's settings and the global settings in flash (the data
area, 0x97000..0xD2xxx, below the panel's calibration; an update leaves it alone), and the FM-1 loads them at power
on. The sound fades out over a second, stops while it saves (a few seconds for a full reel; the
screen counts up), then fades back in over a second; PLAY keeps running, a recording stops. The header goes in last:
a save cut short by the power leaves no reel to load rather than half of one. A short SAVE keeps the settings and the note loop (LOOP page) alone, with no gap in the sound: they go into a log in
the data area (0xD3000..0xDAFFF), written one record after another (page programs, a fraction of a millisecond each);
the log is erased (the sound stops ~50 ms a sector) only when it is full, else at a start with it half full; the loop
comes back at power on, still (LOOP on plays it). A sequence's steps play as notes: each one's envelope from its
start, released before its end.

After SAVE, a little scene in the reel's place for 1.8 s (`docs/img/save-scene.png`): the 19-Zoll Stammtisch's
wrestler cranks the FM-1's big knob while Claude, an orange spark, brings it a floppy; the screen fills, SAVED.

A minute untouched, the screensaver: a globe turning, a cloud for each splice (its latitude by its place on the
reel and SLIDE, its drift by its SPEED, backwards the other way; its puffs by its length, SIZE and MORPH, their shapes
by its waveform; the splice playing white, swelling with the output). A button or a knob wakes the screen and does
nothing else; the keys wake it and play.

## The platform change

`base/` carries one addition to fm1-base: the `APP_USB_IN` hook (`include/plat.h`, `device/main_fm1.c`,
`device/uac_mix.h`): an app that defines it gets the computer's audio in `app_usb_in()` just before each render,
and the platform mixes none of it in. And in felucca-bsp (`base/bsp`): `uac_play` reads the USB audio ring through a
16-tap windowed sinc (`chip/uac_out_fir.h`, `tools/gen_uac_out_fir.py`) instead of linear interpolation, which, at the
FM-1's 44,117.6 Hz I2S clock, left errors of -27 dB at 5 kHz and -15 dB at 10 kHz (now -91 and -88 dB). The host simulator plays a WAV file or a tone into it (`usbplay FILE.wav`,
`usbplay tone HZ`, `usbplay stop`). These changes live in the submodule's working tree: commit them to your own
fork of fm1-base (and point `.gitmodules` at it) to keep them.

## Build

For the FM-1, everything runs in one linux/amd64 container (`tools/Dockerfile`: the JieLi toolchain natively,
Pillow with libraqm for the fonts). The Mac needs a container runtime (OrbStack or Docker Desktop), plus, once:

```
base/tools/get_toolchain.sh                    # the JieLi Linux toolchain, in ~/.jieli
git clone --depth 1 --branch AC79NN_SDK_V1.2.1_2023-12-13 \
    https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK.git ~/fw-AC79_AIoT_SDK
```

```
tools/docker-build.sh # app/build/reel.fwsc, for the FM-1 (a dev build: identity FM-1_71900)
tools/docker-build.sh --release 5.0   # a release: app/build/reel-5.0.fwsc, identity FM-1_719050000
./build.sh --host     # the simulator (Python 3 with Pillow): app/build/host/reel_host
app/build/host/reel_host app/tests/basic.txt app/build/host
app/build/host/reel_host app/tests/file.txt app/build/host
app/build/host/reel_host app/tests/quality.txt app/build/host
```

`tools/fm1_cpu.py [SECONDS]` reads the FM-1's load over USB-MIDI while it runs (SysEx `F0 7D 52 4C 60 F7`: the CPU
now, its highest since the last ask, the page, audio dropouts), for comparing settings and builds on the device.

## Later

- **48 kHz from the phone.** The FM-1's USB input takes 44.1 kHz only: set the app to 44.1 kHz (an app sending
  48 kHz sounded metallic). To offer 48 kHz too, for apps that cannot change their rate: a second rate in the output
  stream's format descriptor (`base/bsp/chip/usb.c`, `D_ASO`), SET_CUR for endpoint 0x04, `uac_play` stepping at
  48000 / 44117.6 through a second, lower-cut sinc table (`tools/gen_uac_out_fir.py`). The CPU per output frame
  stays as now.
