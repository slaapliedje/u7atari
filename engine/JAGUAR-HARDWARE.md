# What the real Jaguar did that the emulator did not

Notes from bringing the Ultima VII engine up on a real Jaguar with a RetroHQ GameDrive. The
engine was developed mostly in the libretro Virtual Jaguar core, run without a window by a small
recorder, and taken to the console at milestones. Several things that ran cleanly in the
emulator failed on the console. This file lists them, says what was changed in Virtual Jaguar
so that it now reports them, describes the timing work, and ends with a plain statement of how
far the emulator can be trusted today.

Contents:

1. Faults seen only on the console
2. How they were found
3. Hazard checks added to Virtual Jaguar
4. Timing: making the emulator as slow as the console
5. How close is it?
6. Rules we now follow

---

## 1. Faults seen only on the console

Each of these ran without complaint in the emulator and failed on hardware.

### 1.1 GPU and DSP code

**a. Flags written in the delay slot of an interrupt handler's return jump.**

The music synthesiser is a DSP program: its main loop computes an OPL2's samples and an I2S
interrupt plays them. In the emulator it played every song. On the console it died a moment
into any song: the main loop ended up at a garbage address (`$FFC201` in one capture), and once
the screen went black with it.

The handler ended the way Atari's own manual example ends one: the jump back, with the store to
the flags register (which clears the interrupt mask and selects the main loop's register bank)
in the jump's delay slot. The Technical Reference, version 8, page 140 ("Lies and Damned Lies")
says of exactly this that the interrupted instruction "may not get the correct register bank".
It does not: on the console the first instruction after the return sometimes ran with the
handler's registers.

Fix: the flags are written *before* the jump, whole (not as read: the handler's own condition
codes must not leak into the main loop), the return address is kept in r30 of both banks
(`moveta r30,r30`), and the handler ends `jump (r30)` then `nop`.

**b. An indexed load or store (`r14+n`, `r15+n`) in a jump's delay slot with interrupts on.**

The same page of the manual warns of it. We removed every case after fault (a) and have not
seen it fail on its own, so it is listed as avoided, not as observed.

**c. r30 and r31 used by the main loop while interrupts run.**

The interrupt sequence itself pushes the return address through r31 and the handler needs r30.
On the console the push used the *main loop's* bank's r31, not the handler's. The main loop now
leaves both alone; the handler reads its return address from the fixed top of the stack
(`$F1CFFC`) and puts both banks' r31 back to `$F1D000`.

**d. Two entries of Atari's hardware bug sheet** ("Hardware Bugs & Warnings").

- Bug 1: an indexed store whose data comes from a long-latency instruction stores the wrong
  value.
- Bug 2: a write-only instruction straight after a write, with no read between, goes wrong.

Both are fixed by a `cmpq #0,rN` between the two (a read of the register that writes nothing).
`or rN,rN` looks equivalent and is what one reaches for first; it *writes* rN, so it is itself
a write-after-write, and it hung the console. The DSP source now has about twenty of these
`cmpq`s, each marked with the bug it answers.

### 1.2 GameDrive file calls

Four calls hang a real GameDrive. No error comes back, there is nothing to catch, and the
cartridge takes no uploads until it is power-cycled. The emulator's stand-in for the GameDrive
answered all four as if nothing were wrong.

| Call | What we do now |
|---|---|
| `GD_FRead` into a buffer not on a 4-byte boundary | reads that are not long-aligned go through an aligned bounce buffer |
| `GD_FRead` past the end of the file (seen with a 32 KB read) | every read is cut at the file's length, and at a fixed most per call |
| `GD_FOpen` with five files already open | at most five live; the least recently used is closed and opened again at its place when wanted |
| a second `GD_DebugString` with nothing reading the USB port | debug text only in debug builds, and sparingly |

### 1.3 Speed

**The SD card is slow.** Measured on the console (GDBIOS CPU reads; `probe-results/`): a read
costs 1.03 ms a call plus 3.27 us a byte, about 300 KB a second however it is cut up; a seek
3.7 ms; an open and close 7.3 ms. The GameDrive's GPU reads are no faster (302 KB a second for
1 MB, the data the same): the card's side sets the rate, not the 68000. What a GPU read gives
is the 68000 free meanwhile, not a shorter load. The engine keeps the shapes it draws in a ring of about 300 KB;
a walk through a town wants 330 to 620 KB of shapes a second, so the ring kept giving shapes up
and reading them again, and on the console the game froze for one to two seconds at a time. In
the emulator the same re-reading happened (its counters showed it) but cost nothing, because
the emulated card answered at once. Fix: the whole shape file (7.1 MB) is copied into the
GameDrive's 16 MB of cartridge RAM once at start-up and drawn from there; that is the
half-minute loading bar.

**The 68000 is slower than its datasheet, and slower than emulators assume.** Measured on an
NTSC console with probe programs (`probe-results/2026-12-03-ntsc-console.txt`):

- **Code in cartridge ROM is much slower than code in RAM.** The same register-only loop takes
  56% longer from ROM (16370 against 10470). The BIOS leaves the cartridge at the slowest of
  four speeds (MEMCON1 `$1865`: 10 clocks an access). An earlier note of ours said ROM and RAM
  were within 1%; this measurement replaces it.
- Even from RAM that loop takes about 23% longer than its cycle count, and a loop that reads or
  writes RAM each turn about 60% longer.
- Each full-screen 8-bit bitmap the object processor shows costs the 68000 about 9% more, from
  ROM or RAM alike. Three hung the object processor.
- **The blitter holds the 68000 off the bus while it runs, in ordinary code.** A fill costs 2.2
  clocks a phrase (8- and 16-bit alike; 2.1 a pixel when it goes a pixel at a time), a copy
  11.4 a phrase, a copy that reads its destination too 13.7; a bitmap shown adds 11 to 14%.
  Atari's bus priority table puts a normal-priority blitter above the CPU but *below* "CPU under
  interrupt", so a 68000 that is servicing an interrupt is not held off. We have measured the
  first case, not the second.
- A GPU or DSP looping in its own RAM costs the 68000 nothing measurable. One that reads main
  RAM every turn slows it: the GPU by 31%, the DSP by 88%, both together by 98%. Per access
  that is about 7 clocks taken from the 68000 for a GPU load and about 19 for a DSP load. (The
  same table has the DSP above the GPU at normal priority.) The loads cost the RISC side too: a
  four-instruction loop is 7 clocks a turn in local RAM, 30 with a main-RAM load on the GPU, 41
  on the DSP.

For scale: an early test in BigPEmu had the real 68000 doing about 40% less per frame than the
emulated one, and for code in ROM the stock Virtual Jaguar runs the 68000 about twice as fast as
the console.

**The cartridge's speed setting.** Summing 16 KB of ROM from code in RAM, at each of MEMCON1's
ROM speeds: 10, 8 and 6 clocks an access read right, each step two clocks an access faster; 5
clocks read wrong. But a build of the game that set 8 clocks before loading stopped a fifth of
the way through the load, where the card's data is written into the GameDrive's memory. A
second build set it only after that load was done, and stopped as soon as it was set (black
and silent from then on). So plain reads of the cartridge keep up at the faster settings and
the game as a whole does not. The likeliest cause, not yet tested, is the GameDrive's own file
calls, which the game goes on making after the load and which go through the cartridge port:
if so the setting could only be used between them.

### 1.4 Smaller things

- The GameDrive's cartridge RAM takes word and long writes only (it has no byte strobes). The
  emulator accepts byte writes. We knew this from the GameDrive's maker, so it was never hit,
  but code that works in the emulator can fail here.
- Left and right audio are swapped between the console and Virtual Jaguar: the console's left
  channel is `RTXD` (`$F1A14C`), as the netlist has it; the emulator plays it on the right.
- The emulated GameDrive keeps eight files open, the real one five (see 1.2).
- After one of our ROMs has run with files left open, the GameDrive's upload tool reboots the
  console but the next upload stalls; the console has to be power-cycled to the GameDrive's
  menu first. A three-instruction ROM does not do this, nor does ours stopped before it opens
  its files, and nor do the probes, which close what they open: three uploads in a row went
  through. So open files are the cause. Not fixed in the game: we power-cycle.
- A debug build that logs dozens of lines a frame makes the *emulated* GameDrive stall, which
  looks like a hang that moves when code moves. That one is the emulator misleading in the
  other direction.

---

## 2. How they were found

Nobody was at the console with a debugger. The method was:

- **Stage cells.** A test build draws a row of coloured cells from values the DSP and the 68000
  leave in fixed places (which stage start-up reached, the handler's count, both banks' r31).
  The screen was photographed or captured and the cells read off. That is how the stray
  program counter and the wrong-bank return were pinned down.
- **Probe ROMs.** One change at a time, numbered, each uploaded and listened to. The return
  sequence that works was the tenth.
- **The manual, late.** Page 140 and the bug sheet were read *after* the fault, looking for
  anything that matched. Both described it exactly. The bug sheet is a scanned image, so it
  cannot be searched; it has to be read.
- **Scanners.** Three small programs go over the assembled DSP and GPU code for the bug-sheet
  patterns (write after write with no read, an indexed store's data from a long-latency
  instruction, a branch hazard), since no emulator flags them.
- **Bisection for the upload stall.** A build that stops after a chosen step of start-up, to
  see after which step the next upload fails.

---

## 3. Hazard checks added to Virtual Jaguar

A developer option, `virtualjaguar_hw_hazards`, with three values: off (the default), warn,
strict. With it off nothing in the core changes, so existing games behave exactly as before;
that matters because some commercial code relies on the lenient behaviour (Doom ends a routine
with a jump and a flags store, and must land in the new bank).

| Check | Warn | Strict | Upstream |
|---|---|---|---|
| A flags store in a taken jump's delay slot that switches register bank (1.1a) | logs the place once | also runs the jump's target once in the *old* bank, still masked, as the manual describes | PR #1233, merged |
| An indexed load or store in a jump's delay slot with interrupts on (1.1b) | logs | logs | PR #1233, merged |
| The four GameDrive calls (1.2) | logs each kind once | also halts the 68000 in the call, as the console does | PR #1235, merged |

The log lines begin `[hazard]`, name the processor and the address, and are bounded (64 places,
then one note that further ones are not logged).

Also merged upstream, found on the way: the JERRY timers at `$F10036`-`$F1003D` read back their
live counts (PR #1226). Before, a read returned the value last written, so a timer never
appeared to move, and any program that timed itself with one measured nothing. With it came two
fixes to where in an emulated time slice a GPU or DSP read is placed, and to how a timer
rewritten in mid-slice is rescheduled.

A second option, `virtualjaguar_jgd_sd_timing` (off by default; PR #1242, open), makes the
GameDrive's file calls take the time measured above, with interrupts running during a call as
on the console. With it on the emulator's reads are within about 1% of the console's and its
seeks within 3.5%, and the game's loading bar crawls as it does there.

What the checks do **not** cover:

- the two bug-sheet cases (1.1d): our own scanners do that, on our own code only;
- r30/r31 use by a main loop (1.1c);
- byte writes to cartridge RAM;
- the swapped audio channels;
- the cartridge's speed setting, which the core ignores.

The issue describing the wrong-bank return (#1232) is still open upstream as a report: the
manual says "may", we saw it happen, and nobody has yet characterised exactly when.

---

## 4. Timing: making the emulator as slow as the console

This part is on a branch (`feat/measured-timing`) and is **not upstream yet**.

Virtual Jaguar has a "DRAM timing" option whose costs come from the manual's tables. The branch
adds a third value, `measured`, whose costs come from probe programs run on a real NTSC Jaguar.
Its first two versions were fitted to earlier, coarser probes; against the console's probes of
2026-12-03 they turned out wrong in several places (code in ROM 44% fast, plain blitter copies
at 40% of their cost, GPU and DSP traffic charged several times too heavily). The mode was
reworked the same day against those numbers. It now charges:

- the 68000's wait on each bus cycle by where the cycle goes: cartridge ROM by the speed set
  in MEMCON1 (so code in ROM is slower than code in RAM, and the faster settings are faster),
  main RAM by kind of access (fetch, read, write) plus a cost when the cycle changes RAM row;
- the extra fetch a taken branch, jump, call or return costs the 68000;
- the bus time each GPU and DSP access to main RAM takes from the 68000, and what the access
  costs the GPU or DSP itself;
- the blitter by what it does each step: write, read source, read destination;
- the object processor's use of the bus.

Each constant can be overridden from the environment for calibration runs.

Against the console (half lines; all 39 timed rows are in `probe-results/`):

| Measure | Console | Measured mode | Before the rework | Stock |
|---|---|---|---|---|
| register loop in ROM | 16370 | 16397 | 9146 | 8368 |
| ROM loop reading RAM | 25897 | 25905 | 18293 | 13897 |
| register loop in RAM | 10470 | 10473 | 9155 | 8375 |
| RAM loop writing RAM | 20905 | 20802 | 19554 | 13901 |
| ROM loop, one bitmap shown | 17829 | 17648 | 11677 | 8369 |
| ROM loop while the GPU reads main RAM | 21378 | 21622 | 37317 | 8374 |
| ROM loop while the DSP reads main RAM | 30785 | 29945 | 37315 | 8375 |
| 32 fills of 320x100 | 637 | 644 | 482 | - |
| 16 copies of 320x100 | 1015 | 1042 | 437 | - |
| 16 copies reading the destination | 1187 | 1218 | 1039 | - |
| 256 copies of 320x1 | 2533 | 2454 | 1479 | - |

36 of the 39 rows are within 7% of the console and 25 within 3%. What is left:

- the GPU does not slow down when the DSP is loading from main RAM at the same time (it gets
  56% more done than on the console in that test);
- a GPU or DSP loop that stays in its own RAM runs about 12% slow;
- the mode still freezes the 68000 for the whole of a blit, where the priority table says an
  interrupt handler should still run (not measured on the console yet);
- turning it on switches off the core's idle-loop fast-forward, so it runs several times
  slower than real time on a desktop;
- all of it is one NTSC console with one GameDrive.

The engine's own speed figures in the README ("timing core") were taken with the mode before
the rework, when code in ROM ran too fast: they are comparisons between builds, not figures
for the console, and want taking again.

---

## 5. How close is it?

**For the correctness of our own code: good, with the hazard option on.** Checked with the
current fork's core under strict checking: the game's opening (the moongate, two conversations
answered by pad), the Pause menu's save and load lists including a save to the card, and the
saved games from sixteen points of the story each loaded and shown. No hazard was reported.
A build made to trip a check (debug text with nobody listening) does trip it, so the silence
means something.

**A correction to our own record.** For part of this work the emulator build in daily use
predated the hazard option, and an option a libretro core does not know is ignored without a
word. Runs that were described as "no hazard warnings" in that period had no checking behind
them. They have been repeated with a current build (above). The lesson is in section 6.

**For correctness in general: partial.** The checks cover the documented cases we met. They do
not cover every hardware bug, and the fork's errata notes list others still unmodelled (object
processor and bus-timing cases among them).

**For speed: close, in the measured mode, for what the probes cover.** 68000 code in ROM and
in RAM, with and without a bitmap on screen, blitter fills and copies of several shapes, and
the cost to the 68000 of GPU and DSP loads are within 7% of the console, most within 3%
(section 4). Card access is right with its own option on. Not covered: the cases listed in
section 4, and anything the probes did not time. The measured mode is not upstream yet and is
not what a stock Virtual Jaguar does: stock, the 68000 runs code in ROM about twice as fast as
the console. A speed claim about the game still wants one run on the console to back it.

**For sound:** the synthesiser's samples are bit for bit the C reference's in the emulator, and
it plays on the console, but the emulator resamples its output and swaps the channels, so what
is heard is judged on the console.

**So:** the emulator is now a sound first test for logic and for the hazards in section 1. It
does not replace a run on the console for speed, for sound, or for anything new in GPU or DSP
code.

---

## 6. Rules we now follow

- New GPU or DSP code with interrupts follows 1.1 from the start. A pass in the emulator proves
  nothing about it.
- Every emulator run for a result states the core's version, and a run that relies on the
  hazard option first shows the option is live (a build that must trip it).
- GameDrive reads: long-aligned buffers, never past the end, at most five files open.
- Whatever the GPU or the DSP `load`s a long at a time from the 68000's data is declared
  `aligned(8)` (or comes from the store, which is). A long's address has no low two bits
  there, and the 68000's compiler aligns to 2 bytes, so without the attribute the link
  decides. The sound rings had none: 2 bytes on in three builds of four, each pair of samples
  was read 2 bytes early: clicks under every sound (README, "Sounds"). The emulator reads
  as the console does, so a wrong picture shows it at once; the sound showed it only when its
  samples were compared.
- Cartridge RAM: words and longs only.
- Speed is measured in the measured-timing build for comparisons and on the console for claims.
- A probe closes every file it opens, and shows its numbers as block digits read from the
  capture: no card to pull, no power-cycle between uploads.
- A setting tried on the console is tried with the whole game, not only with a probe: the
  cartridge's faster speed passed its read test and stopped the game's load.
- The console is power-cycled to the GameDrive's menu before each upload.
