# u7atari: Ultima VII for the Atari Jaguar, TT030 and Falcon030

This repository holds two programs that play Ultima VII from the original game's own data files.
Neither ships any of the game: you need your own copy (GOG, Steam or the DOS original).

| | The engine (`engine/`) | The decompilation port (this page) |
|---|---|---|
| Machines | **Atari Jaguar** with a RetroHQ GameDrive; TT030 and Falcon030 | TT030 and Falcon030 |
| Games | The Black Gate (with Forge of Virtue) | The Black Gate and Serpent Isle |
| What it is | A new engine written for the Jaguar, reading the original's data | The original's own code (decompiled) with an Atari platform layer |
| Releases | [0.4.0 onwards](https://github.com/slaapliedje/u7atari/releases/latest) | 0.1.0–0.3.0 (test releases) |
| Read | [engine/README.md](engine/README.md) | below |

## Ultima VII on the Atari Jaguar

The engine plays The Black Gate on a Jaguar from start to finish: the world and its people on
their schedules, conversations, quests, magic, combat, the gumps, music, sound effects and speech,
the intro, the menu, the ending, and saved games on the card. It is built so the Jaguar's GPU,
blitter and DSP do the drawing and the sound, leaving the 68000 little to do each frame. A
Jaguar mouse adapter works as well as the pad (tested with an Atari ST mouse).

It needs:

- **An Atari Jaguar with a RetroHQ GameDrive** and an SD card with
  64 MB free. The game is read from the card and kept in the GameDrive's memory, and games are
  saved to the card, so a Jaguar CD can't run it.
- **Your own copy of Ultima VII: The Black Gate** for DOS.
- **A PC** (Linux, macOS or Windows) once, to run `u7jaginstall`, which converts the game's files
  and writes them to the card. Download it with the ROM from the
  [latest release](https://github.com/slaapliedje/u7atari/releases/latest).

The same engine also runs on a TT030 or Falcon030 as `U7TOS.PRG` (made by `u7jaginstall --tos`),
with mouse and keyboard controls like the PC original, the AdLib music pre-recorded or MIDI to an
MT-32 or General MIDI synth. A Falcon without an FPU runs it. It has been played on the MiSTer's
TT030 and Falcon cores.

Everything about the engine (making the card, the controls, how it draws, what is not done yet)
is in [engine/README.md](engine/README.md).

### Thanks

Many thanks to **42bs** and **CryanoJ** on AtariAge for being awesome and so generous with their
Jaguar advice.

## The decompilation port (TT030 and Falcon030)

The rest of this page is about the first program, which runs Ultima VII: The Black Gate and
Ultima VII Part Two: Serpent Isle natively on the Atari TT030 and Falcon030.

It is built on the decompilation of Ultima VII by Jamie Blanks (Kitrinx),
[Kitrinx/Ultima7_Decomp](https://github.com/Kitrinx/Ultima7_Decomp): the games' own code,
recovered from the DOS executables and checked to compile byte for byte with the compiler Origin
used, and its `ultima7-portable` build, which gathers each game into one program behind a small
platform layer. u7atari adds an Atari platform layer and the changes the code needed to run on a
big-endian 68030 (in the fork, `slaapliedje/Ultima7_Decomp`, branch `atari`). The game logic is
the decompilation's, and all the credit for recovering it is theirs.

## Target machines

| | TT030 | Falcon030 (accelerated) |
|---|---|---|
| CPU | 68030 @ 32 MHz, 68882 | 68030 @ 50 MHz |
| ST RAM | 4 MB | 14 MB |
| Fast RAM | 256 MB TT-RAM | 128 MB fast RAM |
| Memory needed | 6 MB, fast RAM preferred | 6 MB, fast RAM preferred |
| 256-colour mode | TT low, 320x480, 8 planes | VIDEL 320x200 (VGA line-doubled), 8 planes |
| Music | MIDI port → real MT-32, or a GM synth with `--gm` | MIDI port → real MT-32, or a GM synth with `--gm` |
| Speech | 8-bit mono DMA, 25033 Hz | 8-bit mono DMA, 24585 Hz (49170 Hz with `--line-in`) |

A stock 16 MHz Falcon with 14 MB and no FPU runs both games from ST RAM under Hatari, but it is
not a target: nothing has been tuned for it, and it runs noticeably slower. A TT needs TT-RAM, since 4 MB of ST
RAM is not enough.

## Layout

```
upstream/            git submodule: Kitrinx/Ultima7_Decomp, pinned
cmake/               m68k-atari-mint toolchain file
platform/atari/      the backend: implements upstream's platform/plat.h
  main.c             main(), program runner (setjmp/longjmp in place of threads), exit
  timer.c            60 Hz ticks from _hz_200, game timers, sound tick (MFP Timer B) and lock
  video.c            chunky-to-planar present, palette, retrace, the text-mode screen
  input.c            keys from the BIOS buffer as PC key words, mouse from the IKBD mousevec,
                     the Falcon's Jaguar pads
  ikbd.S             the mousevec wrapper and the Alt-Help screen-dump stub
  timerint.S         the Timer B interrupt that runs the sound tick on its own stack
  c2p.S              chunky-to-planar for the frame, converting only the 16-pixel groups that changed
  shapes.S           shape drawing in copy mode, the game's hottest path (called from the fork)
  sound.c            MIDI out, DMA speech; AdLib reported absent
  c2p.h              chunky-to-planar for 16 pixels in C, the reference for c2p.S (tests/c2p_test.c)
  resample.h         speech resampling into the DMA ring (tests/resample_test.c checks it)
platform/common/     shared by the Atari backend and the PC reference
  files.c            file access for the game's DOS names
  console.c          the game's printf and conio text: 8x8 in graphics mode, 80x25 text mode
  inputq.c           the key queue and the mouse as the game sees them
  pad.c              a Jaguar pad as the game's mouse and keys
  gm.c               --gm: the game's MT-32 MIDI translated for a General MIDI synth (tests/gm_test.c)
  script.c           --script: scripted keys and mouse (debug builds)
  lockstep.c         --lockstep: the virtual clock and checksums (debug builds)
  game.h             what differs between The Black Gate and Serpent Isle builds
platform/host/       u7host, the PC lockstep reference
release/README.TXT   the instructions shipped with a release (tools/make-release.sh)
CMakeLists.txt       builds upstream's u7_game library + this backend → ULTIMA7.PRG or SERPENT.PRG
```

Upstream already separates the game from the host: game code calls only `plat_*`
functions (`upstream/ultima7-portable/Black Gate/platform/plat.h`), and the libmatoya
backend is just one implementation. This repo adds a second backend and links it against
upstream's unmodified `u7_game` object library.

## Building

Needs `m68k-atari-mint-gcc` (MiNT GCC 15.2 tested) and CMake 3.20 or newer.

```sh
git submodule update --init
cmake -B build -DCMAKE_TOOLCHAIN_FILE=cmake/m68k-atari-mint.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
# → build/ULTIMA7.PRG
```

`tools/make-release.sh` builds both games and packs them, with `release/README.TXT` (the player's
instructions) and both licences, into `dist/u7atari-<version>.zip`. It refuses to run with
uncommitted changes.

`-DU7_GAME="Serpent Isle"` builds Serpent Isle instead, as `SERPENT.PRG` (use another build
folder, such as `build-si`). It reads `SERPENT.CFG` and takes its arguments from `SERPENT.ARG`;
`--program si` runs the game alone. Serpent Isle's debug screens switch to 80x25 colour text,
drawn 4x8 pixels a cell. Code is built with `-m68020-60 -mtune=68030`,
which links MiNTLib's 68020-60 multilib. Its startup code refuses to run without a 68881/68882,
so `main.c` replaces that check (`_checkcpu`), and the code is built with `-msoft-float`: the game
has no floating point, but GCC saves the FPU registers in functions that call `setjmp`. The
library's own FPU code is in `printf`'s `%f` and in `scanf`, neither of which the game calls. The PRG header asks TOS to load
the program into TT-RAM and allocate from TT-RAM (flags `0x7`).

A Falcon accelerator's fast RAM (DFB1X, TF53x) is only known to TOS once MAPROM
([tftools](https://github.com/agranlund/tftools); `MAPROM_C.PRG` in the DFB1X package) has run
from the AUTO folder. Booting with Control held skips AUTO, so when the game finds less than
6 MB of fast RAM it runs `\AUTO\MAPROM*.PRG` from the boot drive itself, then runs a second copy
of itself so that its code also loads into fast RAM. MAPROM stays resident until a reboot. With
no fast RAM, or no MAPROM, the game runs from ST RAM, more slowly.

## Status

- [x] All of the game (351 objects) cross-compiles for the 68030 with no source changes
- [x] Links to `ULTIMA7.PRG` (1.6 MB code, 145 KB BSS) against a stub backend
- [x] Runs to its first file open under Hatari (TT and Falcon)
- [x] Files (MiNTLib on GEMDOS): boots, checks the data folder, launcher starts the intro
- [x] Input: keyboard (TOS layout and key repeat, PC BIOS key words) and mouse (IKBD packets
      through mousevec); the main menu and conversations respond under Hatari on both machines
- [x] Timing: sound tick on MFP Timer B at 59.94 Hz, independent of the frame rate
- [x] Video: c2p into double-buffered ST-RAM screens, palette, TT low and Falcon VGA/RGB;
      the game reaches Trinsic and draws it correctly under Hatari on both machines
- [x] Endian audit (30 findings), fixes in the fork: the main game builds a new game and loads its
      starting regions under Hatari on both machines
- [x] Saved games in the PC's byte order: a GAMEDAT from the DOS game loads, and saves the same
- [x] MIDI to MT-32
- [x] Speech on DMA sound: plays the intro's speech sample-accurately under Hatari on both machines
      (not yet heard on hardware); `--line-in` mixing on the Falcon is untested
- [x] General MIDI output option, `--gm` (not yet heard on a GM synth)
- [x] Performance: 68030 assembly for shape drawing and c2p (2.6 times the frame rate, under Hatari)
- [x] Serpent Isle builds, with the same fixes carried over in the fork plus its own (XMIDI timbre
      requests, the timbre library, its saved schedules and PHILBERT.DAT): under Hatari it plays the
      intro and the endgame with music and speech, starts a new game and runs the opening on the
      ship (TT and Falcon), and saves to a slot as a PC-format save and loads it back (TT)

## Known work

**Endianness.** The game's data and save files are little-endian. The fixes live in the fork
(`slaapliedje/Ultima7_Decomp`, branch `atari`) and compile to nothing on x86. `game/include/byteorder.h` holds:
- `LE16`/`LE32`/`SWAP_LE` for values that cross between files and native structs, where each site
  converts on load and save (Flex headers and entries, the item tables, schedules, maps, scripts).
- `LittleEndian<T>` (`le_int16` and friends): fields kept little-endian in memory and converted on every
  access. The item buffer, its list heads and the NPC records use these, because their unions and
  their raw save files only work in the PC's byte order.
- `U7_BITS(type, fields...)`: GCC fills bitfields from the high bit on m68k, so packed flag bytes are
  declared in reverse there. `tests/layout_check.cpp` checks these layouts at compile time.

The save files the game writes field by field (timers, weather, missiles, the action queue, party,
routes, map position, gump positions, random seed, item nodes, Ostia, NPC counters, the end date)
go through `DosWriteLE16`/`DosReadLE16` and friends in `dosio`, or `DataFile::writeWords`, or swap
their records around the write. A debug build (`-DU7_DEBUG_LOG=ON`) has `--program savetest`
(`tests/save_test.cpp`): it loads the files that need no running game from `SAVEIN\` in the game
folder, saves them into `SAVEOUT\` and prints some of the values read. With `SAVEIN\` holding a
GAMEDAT written by the DOS game, every file comes back byte for byte except `RANDSEED.DAT`, whose
seed the game ORs with 1, and the values match the DOS files decoded on the PC. The DOS GAMEDAT
also loads into the game itself and shows the right place and time.

**Performance.** U7 was hand-tuned for a 386, with assembly for shape blitting, the depth
buffer and palette work. The portable build replaced that assembly with C. Profiled with
Hatari's CPU profiler on the TT (see Testing), over the same 10 s of the opening scene in Trinsic:

| Change | Frames in 10 s |
|---|---|
| Start | 27 |
| Present compares 16-pixel groups as four longs, not with `memcmp` | 31 |
| `-mno-strict-align`: GCC copies unaligned data, and loads little-endian values, a long at a time | 35 |
| Shapes drawn straight from their runs, mode and direction fixed per frame (fork) | 47 |
| Little-endian loads through `memcpy` and a swap, run loops inlined (fork) | 50 |
| Copy-mode shapes in 68030 assembly, `shapes.S` (2.9 times the C's speed on its own) | 67 |
| c2p in assembly, `c2p.S`: each changed group written to both TT lines, no line copies | 68 |
| `DrawTile` takes its pointers once instead of reloading `LinearBase` every row (fork) | 70 |

The Falcon, emulated at 32 MHz, shows 68 frames in the same window. In the intro, the loop during
the Guardian's speech went from about 5 frames a second to 21 before the assembly and 28 after it
(the speech needs about 4). Count frames by `plat_video_present`'s calls: `plat_video_present.part.0`
is also entered by palette refreshes.

`tests/shapes_test.cpp` and `tests/c2p_frame_test.c` check the assembly against the C it replaces,
on the Atari or under Hatari (`cmake --build build --target shapes_test c2p_frame_test`, then run
the PRG with `tools/hatari-test.sh`; the shapes test reads `C:\U7\STATIC\SHAPES.VGA`).

What is left, none of it large on its own:
- finding what changed in the frame: about 11% of the game's time, comparing 64,000 bytes with the
  previous frame; under Hatari it is limited by memory, not instructions, so it needs checking on
  real hardware. The game does not say what it redrew.
- game logic called per item while drawing (`GetItemZAndStuff`, `Item_getX`/`Y`, the depth sort):
  each is short, but they are called 100,000 times in 10 s
- shapes drawn translucent (`DrawSpans<SHAPE_BLEND>`, about 4%), still in C
- MIDI output waits on the ACIA for each byte (a few per cent while music plays)
- speech resampling, about 9% of the TT while speech plays, twice that on a Falcon with `--line-in`

The TT at 32 MHz is the tighter of the two machines; profile there first.

**Keyboard.** The Atari keyboard has no Page Up, Page Down, End or Num Lock. The keypad works
as a PC keypad with Num Lock off (7 Home, 9 Page Up, 1 End, 3 Page Down, arrows on 8 4 6 2) and
gives digits with Shift. Undo is Esc and Help is F1 (the game has no help screen; with cheats on, F1
lists the cheat keys). The keypad brackets do nothing. Alt-Help's screen dump is
switched off while the game runs.

**Mouse pointer.** The game reads the mouse between frames and drew its pointer into each one, so
at 5 or 6 frames a second the pointer moved in jumps, several times a second. The backend draws it
instead (`platform/atari/pointer.c`), through the game's host-pointer hooks (`plat_cursor_*`): the
game hands over each pointer frame and leaves it out of its own frames, and at each vertical blank
the pointer goes onto the screen on display, where the mouse is then, with what was under it kept
and put back when it moves. The position comes from the IKBD packets not yet pumped and, with a
Jagpad, from the pad's pace since the last pump. The frame the game picks (the arrow's direction)
still changes when the game reads the mouse. The pointer only ever sits on the screen being shown,
and comes off the other at the blank the screens change at, before a frame is converted into it,
so each screen's planes still match its shadow copy. With the ATW800/2 card, and in lockstep tests,
the game draws its own pointer as before. In a debug build, `shot` checks the screen on display
against the frame plus the pointer and logs how many pixels differ.

**Jaguar pad (Falcon).** A Jagpad in either of the Falcon's enhanced joystick ports plays the game
(`platform/common/pad.c`); the TT has no such ports. The pad walks, as the number keys do; with A
held it moves the pointer instead, slowly at first, and Option swaps the two. C and B are the left
and right mouse buttons. The keypad is hotkeys: 1 inventory, 2 stats, 3 combat, 4 save and load,
5 sound on and off, * Esc, # Enter; in Serpent Isle also 6 map, 7 spellbook, 8 keyring, 9 feed and
0 target. Under Hatari, `--joy2 keys` puts pad A on the keyboard (bindings in hatari.cfg's
`[Joystick2]`), and test scripts hold pad buttons with `pad up+a` and the like.

**Audio.** The music is written for the MT-32: the game uploads its own instruments to it and picks
them by number, so a General MIDI device plays it with the wrong instruments. With `--gm` (in
`ULTIMA7.ARG`) the backend translates for a GM synth (`platform/atari/gm.c`). It keeps a model of
the instruments and patches the game writes to the MT-32 and turns each program change into a GM
program: an MT-32 preset tone goes to the nearest GM one, and an instrument the game loaded goes by
its name, through a table of the ones Ultima VII loads. Patch key shifts transpose the notes, bender
ranges become pitch bend sensitivity (RPN 0), and the master volume becomes GM master volume. Drum
keys the game gave its own instruments play the nearest GM drum. Sound effects are MT-32
instruments too. Those with a GM sound near enough are mapped (among them the earthquake, thunder,
explosions, water, spells, bells and clocks); the rest are silent with `--gm` rather than played
on the wrong instrument. The choices are in the two tables at the top of
`gm.c`; none has been heard on a GM synth yet.

After each write into the MT-32's memory the game pauses so the synth can take it in. Serpent
Isle's music driver writes its instruments as the introduction and as each game starts, about 4 s
and 7 s of pauses. Those pauses are timed as on DOS (70 Hz retraces), not counted in the display's own
50 or 60 Hz retraces, which would make them longer. `--mt32-short-waits` (the port's switch) skips
them, and `--gm` turns it on, since gm.c drops those writes anyway.

Speech plays from a looping DMA ring in ST RAM, resampled with linear interpolation from the
game's Sound Blaster rate (about 11 kHz). Each sound tick silences what the DMA has played, so the
ring never replays old speech when the game stops feeding it.

The intro streams its speech in 0.12 s halves and hands over the next one only from its animation
loop, so that loop must run faster than about 4 times a second or the speech stutters. Under
Hatari the TT's release-speed loop runs about 28 times a second.

On the Falcon, `--line-in` (in `ULTIMA7.ARG`) mixes the input jack into the output, so a synth
such as an MT32-pi plugged in there plays through the Falcon with the speech. The codec then runs
at 49170 Hz and the game's YM is not mixed in; the settings are put back at exit. The TT has no
audio input: mix its output and the synth's outside the machine.

Munt (MT-32 emulation) and Nuked OPL3 are far too heavy for a 68030. MT-32 output
goes to the MIDI port at no CPU cost; AdLib is reported absent. If there is time later, a DSP56001
FM synth on the Falcon is a possible stretch goal.

**Memory.** Upstream allocates a fixed 32 MB arena (`LINEAR_MEMORY_SIZE`), of which both games
use about 2 MB (measured under Hatari after loading a save and walking about: the game's Voodoo
allocator only grows, so its top is the high-water mark). This build sets it to 4 MB, so the
game needs about 6 MB in all, from fast RAM when there is enough, else from ST RAM. ST RAM holds only the screens (TT low: 150 KB each) and the DMA
sound buffer.

## Testing

**Lockstep comparison.** Both games' code also builds for the PC, as `u7host` (`platform/host`,
a 32-bit build: `cmake -B build-host -DCMAKE_C_FLAGS=-m32 -DCMAKE_CXX_FLAGS=-m32`, and
`build-host-si` with `-DU7_GAME="Serpent Isle"`). With `--lockstep` (debug builds), the game runs on a
virtual clock that moves only when the game asks the time or waits, its timers and sound tick
run from that clock, and the backend logs checksums of each new frame, of every MIDI byte and of
every speech sample (`platform/common/lockstep.c`). The same script then plays the same game on
both, and `tools/lockstep-compare.sh <tt|falcon> <game-dir> <script> <out-dir> [arguments]`
runs both and compares the logs and the files the game wrote. The first line that differs is
where the Atari build went wrong: a byte-order or alignment fault in the port, not a question of
how the original behaved. The backends share `platform/common` (files, console, keys and mouse,
the General MIDI translation, scripts) so that they behave alike.

The scenarios are in `tests/lockstep` (each names its start state and arguments in `#@start` and
`#@args` lines). `tests/lockstep/run-all.sh <bg-STATIC> <si-STATIC> <out> [tt] [falcon]` makes the
start states from the games' STATIC folders alone (The Black Gate's saved game comes from
`bg-newgame.scr`, played by `u7host`) and runs them all at once. `tests/lockstep/sanitize-all.sh`
runs them on a `u7host` built with AddressSanitizer and UndefinedBehaviorSanitizer, which finds
the memory faults the DOS game got away with, and again with a 128 KB stack. Found so far, all
fixed: a use-after-free in palette fades, reads past three tables, an undefined shift, unset bytes
in saved routes, and a stack too small for The Black Gate's endgame on the Atari, where it
crashed.


`tools/hatari-test.sh <tt|falcon> <hd-dir>` runs the game headless (MIDI off unless
`U7_TEST_MIDI=1`); add `--avirecord --avi-vcodec png --avi-file f.avi` to record frames.
`U7_TIMEOUT=<s>` stops Hatari after that long and `U7_PRG` picks another build's PRG. To drive
input, add `--cmd-fifo <path>` and write Hatari commands to it: `hatari-event keypress 01` (Esc,
by scan code), `hatari-event doubleclick`, Alt (`keydown 56`) with the arrow keys to move the
mouse through TOS's mouse emulation, Alt with Insert (`keypress 82`) to click, and
`hatari-shortcut screenshot` with `--screenshot-dir`. Configure with `-DU7_DEBUG_LOG=ON` to log
frame statistics, keys, mouse events and a pump heartbeat to the console (`--program pcmtest`
then plays 6 s of the intro's speech through the speech path, for recording with `--sound 44100
--avirecord`), and use
`build/ULTIMA7.map` or `nm` on the PRG to turn Hatari debugger addresses into functions.

Debug builds also take `--script <file>` (`platform/atari/script.c`): a file of steps timed in
the machine's own milliseconds since start-up, so they land at the same point in the game however
fast Hatari runs, and fed in behind the real input instead of through Hatari. Steps are `key`
(a character or a name: `esc`, `enter`, `right`, `f1`, `alt-x` and so on), `move x y` and
`click x y` in the 640x200 mouse space, `down`/`up`/`rdown`/`rup`, `shot NAME.PPM` (the frame
on screen, 320x200, in the game folder), `log text`, `speech N` (starts speech track N as the
usecode does) and `quit`. For example, with the DOS GAMEDAT loaded by `--program u7 p`: move the
mouse to 330,100 at 12000 (so dialogs stop taking keys for their keyboard pointer), `key s` at
13500, `click 320 28` (first slot), type a name, `click 200 157` (Save); `click 326 157` is Load
and `click 296 108` its Yes. Under Hatari that saves a `GAME00.U7` whose Flex entries match
GAMEDAT and decode on the PC, and loading it puts the Avatar back. `key c` toggles combat
(the pointer turns red), and `speech 1` plays the Guardian's track 1, which recorded with
`--sound 44100 --avirecord` matches `U7SPEECH.SPC` (inverted, as Hatari's TT output is).

Things that cost time while scripting input:
- `keypress` takes a key name for one character, so `keypress 1` is the 1 key: write scan codes
  with two digits or more (`01` for Esc). Codes are decimal (Undo is 97, Help 98).
- At fast-forward speed Hatari sometimes loses a `keypress`. Send `keydown`, wait about 0.1 s,
  then `keyup`, with `--fast-forward off` (`hatari-test.sh` turns it on; a later option wins).
- In a dialog the game steers the pointer with the keyboard until the mouse moves, and that
  throws away every key but the directions, Esc included. The DOS game does the same. Move the
  mouse first (Alt with the arrow keys) before testing keys in dialogs.
- `hatari-shortcut screenshot` of TT low comes out at half width, every other one shifted half
  a screen: take frames from `--avirecord` instead.

`tools/hatari-profile.sh <tt|falcon> <hd-dir> <start-vbl> <vbls> [symbol]` runs the same way with
Hatari's CPU profiler on for <vbls> frames from VBL <start-vbl> (or from the first call of
`symbol` after it, such as `_plat_pcm_start` for the intro's speech) and prints the time by
function, with call counts; `plat_video_present`'s count is the frames shown. With
`ULTIMA7.ARG` holding `--program u7 p` and a game in `GAMEDAT\`, VBLs 1800 to 2400 are the opening
scene in Trinsic; `--program intro ereiamjh` runs the intro alone.

Hatari emulates both targets: `--machine tt --ttram 256` and `--machine falcon` (with
`--ttram` for the fast RAM). Its cycle counts are approximate, so use them to compare builds
with each other and confirm frame rates on real hardware.

## Licence

The port (this repository, outside `upstream/`) is under the MIT licence: see `LICENSE`.
The decompilation in `upstream/` has its own terms (`upstream/LICENSE`). The PRGs also link
MiNTLib, parts of which are under the LGPL; this source is what lets anyone rebuild them.

