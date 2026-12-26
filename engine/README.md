# Ultima VII: The Black Gate for the Atari Jaguar

An engine written for the Jaguar that plays Ultima VII: The Black Gate (with Forge of Virtue)
from the original's own data files: the world, its people and their schedules, the usecode
(conversations, quests, magic), combat, the interface's gumps, the music, sounds and speech,
the intro, the main menu and the ending, and saved games on the card. It is not a port of the
PC's program: it is built so the 68000 does almost nothing per frame and the GPU, the blitter
and the DSP do the drawing and the sound. It began as a test of whether the world could be
shown fast enough on a Jaguar (`engine` in its names, and "the engine test" in older notes).

How far it has been tested: a scripted play-through takes a new game to the ending in the
emulator (`engine/play`), and the scenery has been compared with the original at 60 spots.
Much of the game has not been played by hand, and less still on a console; "Not done yet"
at the end lists what is known to be untried. Expect bugs off the main path.

## What it needs

- **An Atari Jaguar with a RetroHQ GameDrive.** Nothing else will do: the engine reads the game
  from the GameDrive's SD card, keeps 12 MB of it in the GameDrive's 16 MB of memory (the
  console has 2 MB), and saves to the card. A Jaguar CD cannot stand in: no memory beyond the
  console's, and nowhere to save a game of this size (the Memory Track holds 128 KB).
- **An SD card** the GameDrive reads (FAT32), with 64 MB free.
- **Your own copy of Ultima VII: The Black Gate** for DOS: GOG's or Steam's (both tested, with Forge of
  Virtue), a DOS install, or a CD's copy. None of the game is in this repository or in a release.
- **A PC** (Linux, macOS or Windows) once, to make the card.
- It has been run on one console, an NTSC one.

Or, on an Atari TT030 or Falcon030 ([On the TT and the Falcon](#on-the-tt-and-the-falcon-tos)):

- **A TT or a Falcon**, with 4 MB of RAM or more (a TT's TT-RAM or a Falcon's fast RAM is used
  when there is some) and a hard disk (or an SD card adapter) with 110 MB free on one partition.
  An FPU isn't needed. A 16 MHz Falcon plays it, slowly (about 8 frames a second).
- **The same copy of the game and a PC once**, to make the game's `U7` folder.
- Optional: a Roland MT-32 (or CM-32L) or a General MIDI synth on the MIDI port, for the
  original's MT-32 music.
- It has been run under Hatari and on the MiSTer's TT030 and Falcon cores (3–16 frames a
  second while walking on both), not yet on a real TT or Falcon.

## Making the card

`u7jaginstall` makes the card from the game's files:

    u7jaginstall [<game folder> [<card folder>]] [--rom <file>] [--speech <pack>] [--tos] [--prg <file>] [--yes]

Run with no arguments it looks for the game where GOG, Steam and a DOS install usually put it
(asking when it finds none), asks whether it is also for a TT or Falcon, and asks where the card
is. It writes, in the card's `U7` folder:

- `STATIC/` — the game's own files as they are (18 MB), their names in capitals;
- `ENGINE/` — what the engine has made of them once, so the Jaguar need not (35 MB, 152 files):
  the shapes in its own form, the world's fixed objects, a new game's people and things, and
  the sounds, music, intro and ending recorded from the original's own drivers and rendered;
- `ULTIMA7.ROM` — the engine, when `U7ENGINE.ROM` is beside the program (or `--rom`).
- `ULTIMA7.mrq` — the GameDrive menu's cover and picture for the ROM, drawn from the game's own
  intro and menu pictures (no box art is shipped).
- For a TT or Falcon (answered yes, or `--tos`): `ENGINE/MUSIC.PCM` (the songs recorded, 46 MB)
  and `ENGINE/MIDI.FLX` (the MT-32 songs), `U7TOS.PRG` when it is beside the program (or
  `--prg`), and `U7TOS.INF`, its settings, when there is none. Copy the `U7` folder to the
  Atari's drive and start `U7/U7TOS.PRG`.

Every file is read back and compared. Saved games already on the card (`ENGINE/SAVEn.DAT`,
`LAST.DAT`) are left alone, so it can be run again over an older card. It takes about five
seconds on a PC. Then: card in the GameDrive, start `U7/ULTIMA7.ROM` from its menu.
A card made before 2026-12-06 wants it run again: its sounds that last (moongates, pools,
generators) are not yet made to go round, and play as before, 2 s at a time.

### Better speech (optional)

`--speech "U7 HQ Speech.zip"` (or the folder it was unpacked into) takes the spoken lines (the
intro's, the Guardian's, the ending's) from a pack of cleaner transfers of the original recording
tape, in place of the game's own 8-bit ones. Each line is lined up with the game's and kept as
long and as loud, so the intro and ending stay in step. The pack is not part of this release;
without it the game's own lines are used. The installer says how many lines it took from the pack.

### Where the game's files are

The installer wants the folder that holds the game's `STATIC` folder (or any folder above it).
Capitals or small letters in the names make no difference, and Serpent Isle's folder is passed
by.

- **GOG** ("Ultima 7 The Complete Edition"). GOG's download is a Windows installer.
  - *Windows:* install it (GOG Galaxy or the offline installer). The Black Gate is the folder
    with `U7.BAT`, `ULTIMA7.COM` and `STATIC` in it, usually `C:\GOG Games\Ultima 7` or under
    GOG Galaxy's `Games` folder. The installer looks in both by itself.
  - *Linux:* install it with Heroic or Lutris (Heroic's default, `~/Games/Heroic/Ultima 7`, is
    looked in), or unpack the offline installer without running it:
    `innoextract -d ultima7 <GOG's setup file>.exe`, then give the `ultima7` folder.
  - *macOS:* unpack the offline installer with `innoextract` (Homebrew has it) as above. Not
    tried on a Mac.
- **Steam** ("Ultima VII"). Install it; the installer looks in Steam's usual
  `steamapps/common` folders and takes `Ultima VII/Ultima VII - The Black Gate`. If your
  library is elsewhere: right-click the game, Manage, Browse local files, and give that folder.
- **A DOS install or a CD.** Give the install's folder (`C:\ULTIMA7` in the original's own
  installer), a DOSBox drive's folder holding it, or a copy of it from the old machine. It has
  to be the installed game: the files on the original floppies and on some CDs are packed, and
  the game's own `INSTALL.EXE` (in DOSBox) unpacks them.

A copy without Forge of Virtue has not been tried.

### How it is made

It is the tools below in one program (`tools/install.cpp`: `jagdata.c`, `sfxdro.cpp` and
`musdro.cpp` linked in as they are, adlconvert's library for the rendering, the four Python
packers done again in C++), and its 152 files are byte for byte what those tools write. The
Linux builds (32 and 64 bit) and the Windows build (MinGW, run under Wine) have been checked
to write the same bytes; the macOS build has only been built. It builds on its own
(`engine/installer`):

    git submodule update --init
    git clone https://github.com/slaapliedje/adlconvert ../adlconvert
    cmake -S engine/installer -B build-inst -DCMAKE_BUILD_TYPE=Release
    cmake --build build-inst

with GCC or Clang (MinGW on Windows: `-G "MinGW Makefiles"`), or as the PC build's target
`u7jaginstall`. `.github/workflows/installer.yml` builds all three. It holds Nuked OPL3 (LGPL
2.1 or later) by way of [adlconvert](https://github.com/slaapliedje/adlconvert).

## How it draws

- **Chunks.** Each chunk in use keeps its cell words and its static objects once read. The
  objects are the chunk's own object shapes, the fixed items (`U7IFIX`) and the movable items
  (`U7IREG`; after a container's or a body's record its contents follow, not drawn, as the
  original reads them: an egg's record is followed by the next item). The markers the original
  blanks (eggs, path markers, 200 and 961) are kept, to be found, but not drawn. Each object
  keeps its picture's rectangle, binned 8 by 8 by where it lies. With the
  dataset, a chunk's own objects and fixed items come ready made, binned, with the flat types its
  cells use; only the movable items are worked out as the chunk is read.
- **The ring.** The static layer is a ring of 4 by 3 chunk areas (512 by 384 pixels). An area holds
  its chunk's terrain and every static over it, drawn once. A shape reaches at most 123 pixels left
  or up from its hot spot and 8 right or down, so only the chunk's own objects and those of the 8
  around it can draw over it. They are put in order among themselves alone: a depth-first walk
  over the "drawn before" pairs of overlapping pictures. The terrain is drawn by the GPU
  (`jaguar/tiles_gpu.s`, a phrase a row) and the shapes too (`jaguar/shapes_gpu.s`).
- **Ahead of the view.** The areas under the view are drawn when it reaches them (at the start,
  or on a jump). One area ahead of it, the way it last moved, is drawn each frame while the ring
  has room beside the view: 7 or 8 cells of travel per column or row. The area left behind is
  only given up once the view is 4 cells past it. Without that margin, an avatar that turned back
  a step or two from an area's edge (or went to and fro, held up) had the area thrown away for
  the one ahead and then built again at once, over and over. Standing by a bench in Trinsic,
  that was 34 areas built at once in a minute in the emulator; with the margin there were none.
- **Each frame.** One to four blitter copies (where the ring wraps) put the ring under the view
  into the frame. The movers (NPCs) follow, behind ones first, each followed by the statics in
  front of it, and those in front of them, clipped to it. A mover's front list is kept while it
  stands still: it is worked out over the box of all its shape's frames, so a new frame of the
  walk does not undo it. The statics near it (24 pixels round that box) are kept too, while it
  walks within them and their chunks keep their slots, so a step only compares. On the Jaguar
  the GPU does the rest each frame (`jaguar/movers_gpu.s`): each mover's picture from its frame,
  those in view put in order, and the shape list for them and their fronts; the 68000 only keeps
  the fronts and the shapes they use in the cache. (The order is a table of a long for each of
  the 32 in the GPU's RAM, at $F03D80, above the programs and below their parameter blocks.
  It was at $F03190: its first long was the shapes program's last, and from the 29th mover in
  view it ran over the first longs of the blend program at $F03200, which then blended wrong
  for the rest of the session, the fires' flames gone; a party of eight among the swamp cave's
  slimes has 30 in view. `tools/jagcheck.py` now fails the build when two things kept in the
  GPU's RAM share a byte.)
- **Hidden, as the original hides them.** The original does not draw a shape whose box (its two
  top corners, its middle, its two bottom corners) lies wholly under the shapes `OCCLUDE.DAT`
  names (roofs, walls, floors above), each seen as a depth mask of half cells raised to its level,
  a step up-left for each step of its height (`IsItemOccluded`). An area of the ring builds such a
  mask over what it draws (up to 128 by 128 half cells, from the shape pool) and leaves those
  shapes out; a mover is tried against the occluders near it, and is not drawn, nor its fronts,
  when hidden. In a dungeon (under a mountain) every cell of the view with nothing solid at the
  level over the ceiling is then filled black (`DrawCeilingMask`), so only what lies under the
  mountain shows.
- **The NPCs** (`core/world.c`, `core/kinds.c`) keep the original's schedules (`SCHEDULE.DAT`):
  for each three hours of the day, what each takes up and where. As the original, an NPC goes
  on with what it is doing (its work type in `NPC.DAT`) until its next entry comes round. Then
  those near the avatar walk to the place (a cell every 10 blanks) on a route, and the rest are
  put there. No route found, part way is tried (14, 10, then 6 cells along), and then, as the
  original, the NPC is put there if the avatar is far from both, counts as there within 5
  cells, or else wanders.

  What each kind does there is the original's schedule of that kind, ported state by state
  (`kinds.c`): numbered states run a tick at a time (a tick is a step's 10 blanks here), a kind
  pushing another over itself (walk to the place, sit, walk to an item, pause, loiter, read,
  pay respects, tag, archery, fencing) that runs till it pops; a walk or a script of poses,
  turns, waits and sounds ends with the state moved on. The ranges, waits and chances are the
  original's. Done:
  - *sleep*: the nearest bed within 25 cells (a futon for one wider than a cell), got into from
    one of the spots the original lists for its type; in it lying along it, the cover (a bed
    item a level up, an odd frame) turned to the next frame, which the original's sort draws
    over the sleeper. No bed: it lies down where it is. At its next entry it gets up where it
    got in, the cover put back.
  - *sit*, *eat at the inn*, *eat*, *desk work*: a chair (else a seat) in front of which it
    stands, faces the chair's way, bends and sits; at the inn it now and then eats the food a
    cell or two ahead (taken out of the world), eating sits by a plate, desk work by a desk.
  - *tend shop*, *loiter*, *wander*, *stand*, *pace* (back and forth, turning about where
    blocked), *hound* (keeps near the avatar), *talk* (walks up to it), *shy* (keeps away).
  - *patrol*: from path marker to path marker by their numbers (frames), back and forth, doing
    what each marker's quality says (pause, sit, kneel, look about, pace, loiter, read, go to a
    grave, hammer, wait for another patroller, ...).
  - *preach*: at the podium, visiting one of the congregation, praying at the Fellowship's
    icon. *Duel*: fencing at a dummy (the sword's sounds) or archery at a target (the arrows
    pulled out, fourteen steps back, shots that show on the target). *Dance*, *kid games* (tag).
  - the kinds that carry and make things, as the original's: *waiter* (plates and then food
    served to diners at the inn, tableware set out, the cauldron stirred, plates and food
    cleared), *farmer* (the crops cut), *miner* (the ore cracked, now and then a nugget or a
    gem), *blacksmith* (the blade heated in the firepit as the bellows work, hammered on the
    anvil, quenched in the trough, filled from the well if it is empty), *baker* (dough made,
    kneaded and baked in the hearth, the bread taken to a table), *seamstress* (wool spun,
    woven at the loom, cut into clothes), *alchemist* (reading, a potion stirred at the
    cauldron and set on a table), *thief* (following the avatar about), *grazing*.

  Items are walked to from the spots the original lists for using each type (its table of 67),
  taken up (made, where the original makes one), carried (not drawn) and put down beside the
  NPC or on another item; items made or put down are kept so the region reads back with them.
  The items' own scripts (a bellows working, a firepit glowing and cooling, a blade reddening,
  a spinning wheel or loom turning, a trough filling, with their sounds) run as the original's.

  NPCs bark as the original's do (`e_bark`): the line, from the game's text (`TEXT.FLX`,
  section 1, the numbers the schedules use), said over the speaker's head in the original's
  yellow font (`FONTS.VGA`'s first, its letters drawn as shapes, by the GPU on the Jaguar) for
  15 ticks, a newer one clearing those it would overlap: diners calling for service, a
  preacher and the faithful, children at tag, a farmer in the heat, a miner finding gold, ...

  Looking round (the original's CHECK_AREA, which most kinds do now and then, and a sleeper
  before bed): the nearest lights or shutters in the wrong state for the hour, walked to and
  used as their usecode does it (shutters opened by day and shut by night, sound 2; lamp posts
  lit at night with their glow, 106, put out by day, 46; light sources lit and put out; a
  spent light replaced), with their barks ("Ah, 'tis better!", "This need not be on.").

  A sleeper now and then wakes when the avatar is within 15 cells and in sight (the brighter,
  its intelligence from `NPC.DAT`, the more often; sight is a line with nothing solid at chest
  height between, standing in for the original's test missile): it steps off the bed, says so
  ("Who's there?"), follows the avatar a while, and goes back to bed.

  (These first stages' gaps are filled below: usecode and conversation, weapons and missiles,
  combat.) (The thief, RunThiefSchedule: following the avatar about, beside it in its sight a
  greeting and the first gold of its, 644-646, into its own.) A game hour is about four real minutes, as the original's clock (25 ticks a minute, one a
  game step: `E_WORLD_MINUTE`);
  `-DSTART_MINUTES=` sets the time to start at (535: five minutes before the 9:00 change, to see
  them go). On the PC `--trace n` logs NPC n's kinds and states as they change, and `--appear f`
  keeps the avatar far off till frame f (so those whose period starts then are put at their
  places, as off the screen).
- **Roofs.** As the original works it out (`UpdateCeiling`): of the levels the solid statics (not
  doors) take over the avatar's row of cells, those above it; the lowest of them less one is the
  ceiling (so an upper floor goes with the roof), and statics and movers above it are not drawn
  (`e_follow`). When it changes, the
  areas holding statics between the two ceilings are to be drawn again (`ring_stale`). In the
  frame it changes, the one the view's middle is in is drawn again whole, and of each other one
  the part the view shows; each is drawn again whole later, in its turn (from a plan; one beside
  the view is kept for it, not given up). So the roof comes away at once, as the original's,
  which draws the whole view each frame. On the Jaguar that frame is 41-52 blanks in Trinsic's
  stables (the view's whole picture drawn). Before, only the view's middle area could be drawn at
  once, and only when the view's middle was within 64 pixels of its middle, which it seldom was:
  the console showed the avatar a second inside the stables under their roof, then a frame of
  41-54 blanks as the row of areas given up came into view, four drawn at once.
- **Walking** (`e_step`, `e_walk`), as the original's `CheckMove`: a step is made at the walker's
  level, or failing that one up or one down, where nothing solid is in the way and something is
  under it (the ground, or a solid static's top): so up and down stairs, a level a step. Doors
  are kept apart from the solid statics, as the original's collision grid has them: they stop the
  avatar, which otherwise veers an eighth either way round what is in its way. Solid ground
  (water, rock) stops a walker at level 0. What the statics take is kept as the original keeps
  it, a grid of levels per cell (here one per chunk held, made when first asked for, made again
  where a door turns). The solid movers (the avatar, NPCs) are in it too, as the original adds
  NPCs to its grid: stamped again when one has moved, each walker left out of its own steps
  (`e_mover_self`, the original's taking it out of the grid for them), and stamped again when
  the query itself reads a chunk in (reading one clears its stamps: such a query answered
  without the movers standing there, and an NPC stepped onto another). So the avatar steps round
  NPCs, and they round it and each other (a route blocked by one is planned again round it).
- **Routes** (`core/route.c`), as the original plans them (`Route::plan`): a straight walk at the
  goal (straight, else along the longer axis, else the shorter); where that is blocked, two
  walkers along the obstacle, one each way round, until one is nearer the goal than it has been
  and can step straight at it; waypoints where they turn and where the level changes; planned
  from the top when the goal is higher; then straightened, a waypoint either side of each door
  walked through. A shut door counts as open while planning; an open one's leaf is in the way.
  The original's limits: 150 steps searched to a schedule's place (at level 0), 100 to a bed or
  chair, 45 wandering, 30 loitering, 15 about a shop. Walking one is the original's too: a step at
  the next waypoint, a shut door in the way opened, an open leaf walked round, planned again
  after more than 3 steps not made (three times with no step between, or a locked door in the
  way: no way there), given up after half as many steps again as it is long (then it walks
  straight at the goal). Routes are planned within the chunks held round the view, as
  the original's collision grid covers only the world near the avatar: a place beyond them is
  walked towards (to the nearest cell within them it could stand on, then on from there), or,
  the NPC off the screen, it is put there. One route is planned a world step; the rest wait.
  A plan is kept as a state that can be left after any step tried and gone on with
  (`e_route_part`): a walk to a schedule's place, a route planned again, and a wanderer's walk
  to a place picked near (`path_about` in `kinds.c`: the place is kept while its route is
  planned) try 32 steps a world step and go on the next. A step tried costs the Jaguar's 68000
  about a twentieth of a blank with the bus as measured (0.8 ms: 2,800 of them in 107 plans
  took 131 blanks in four minutes about Trinsic's square, all but two of the plans wanderers',
  the dearest 10 and 18 blanks of one frame). In parts, the world's turn in the square walk is
  over 3 blanks 4 times for 15, and its worst 6.8 blanks for 19.4 (what is left is a chunk's
  collision grid built for a step tried). A path asked for by one that acts on the answer at
  once is planned whole, as before. Run whole, the plan is the one it was: 81,000 routes asked
  for at random of the old code and the new, whole and in parts of 1 to 90 tries, gave the
  same waypoints (a scratch test on the PC).
- **Doors** (`e_door_at`, `e_door_toggle`) are movable items. Opening or shutting one does what
  the doors' usecode and the original's `toggleDoor` do: its type swapped for its other (270 and
  376, 432 and 433, the abbey's 225 and 392, 246 and 250), the frame's state flipped, the 432/433
  and 246/250 kinds moved 3 cells; states 2 and 3 are locked. A door changed is kept in a table
  and put back when its region is read again; its chunks are made again and the ring's areas
  under it drawn again. A double door's other leaf turns with it, found as the usecode finds it:
  the partner type (270 and 432, 376 and 433, 225 and 246, 392 and 250) within 7 cells, as open
  or shut, on the same row or column. A door is shut when something lies past each end of it (a
  wall, or the other leaf), as Exult tells. NPCs open a shut door in their way and shut it once 2
  cells further from it than they came, as the original's routes do, and each turn plays the
  original's sound (below).
  Other movable items the game changes (a bed's cover, food eaten: `e_things`, `e_thing_set`,
  `e_thing_remove`) are kept in the same table, an eaten one as gone.
- **Depth.** An object stands at the bottom right of its footprint and is lifted 4 pixels up and
  left a level. What lies south, east or above is in front: `order_of()` in `core/engine.c`.
  Two that overlap every way go as the original's sort has them: the higher in front, and at
  one level the shorter (a bed's cover over its sleeper).
- **Sounds** (`e_sound`) are the original's AdLib effects. The original plays an effect
  (`STATIC/ADLIBSFX.DAT`) through its own driver: a header and envelope scripts driving an OPL2
  channel at a 60 Hz tick. That cannot run on the Jaguar, which has no FM chip, so the dataset
  holds each effect rendered once on the PC: `u7sfxdro` runs the port's upstream copy of the
  original's driver, as it is, and records its register writes as DOSBox captures; adlconvert
  renders them (Nuked OPL3) at 15980 Hz; `tools/sfxpack.py` packs them, one gain for all, as
  16-bit samples (`ENGINE/SFX.FLX`, 3.6 MB). The 13 that sound until stopped are cut to go
  round (`go_round` in `sfxpack.py`, the installer's the same to the byte): a start of a
  quarter or half a second and a loop of 1 to 1.7 s, 2 s in all at the most; the loop is the
  one whose end is followed by what is most like its start (six of them repeat exactly, at
  1.32 s), its last 32 ms faded into those before its start; a table after the sounds says
  where each goes on from at its end (`E_SOUNDS_LOOPS`). The engine starts one once and it
  goes round in its channel with no gap (`eb_sound_loop`), its volume following the avatar a
  step a blank (`eb_sound_volume`), till none asks for it; a channel going round is the last
  taken for another sound, and `eb_sound_from` says whether it is still the one there. Before
  (and with a card made before 2026-12-06, which has no table), each was its first 2 s
  started again when over: cut off wherever its wave was then (the moongate's hum at three
  quarters of its height: a step of 5700 in the PC's mix of the opening), a moment's silence,
  its start again: a knock every 2 s by any moongate, pool or generator. A sound stopped
  (`eb_sound_stop`) is faded out over 8 ms, in the Jaguar's ring where the DSP has not yet
  come to it, not cut mid-wave. One going round is stopped by the slow tick that finds none
  asking, and at once when a run stops for the player to read or answer (`e_ambient_settle`,
  from talk.c's `took`): the world's turns stop then, and the opening's moongate, removed by
  the run that then has Iolo speak, hummed under all he says, 14 s in the emulator, before
  that was added; what is still in view goes on, as a fountain beside a conversation does. In
  the emulator's sound of the opening (measured timing), from the moongate's rise to the
  earthquake: 20 steps of over 2200 from one sample to the next before, none now.
  The Jaguar's rings (`sound_rings`, four of 2048 samples, which the DSP mixes from) are on a
  4-byte boundary by attribute. The DSP reads them a long at a time, two samples, and a long's
  address has no low two bits there; the 68000's compiler aligns to 2 bytes, so the link
  decided, and put them 2 bytes on in 76 of the 103 builds this was counted over, both card
  ROMs of 34f2643 (the last run on the console) among them. Each long was then read 2 bytes
  early: every sample a sample late, one from before the ring each time round it (128 ms),
  and the newest sample written in the oldest's place while the ring was full: a click some
  eight times a second under any sound that lasts. The emulator reads as the console does;
  the same code and card with the rings aligned and 2 bytes on (`-DENGINE_RINGS_OFF`): no
  one-sample spike over 1500 in the moongate's hum against 18 in its 4.4 s, their gaps whole
  turns of the ring, and 29 against 78 over the earthquake (the 29 are the sound's own).
  A sound is read into a 64 KB cache the first time it plays (`sound_data`).
  A sound still playing is not written over there (the backend says which are,
  `eb_sound_using`): written over, it played on as the sound read in over it, from its
  middle, with a click. The new one is put past it; with no such place, one the world asks
  for cuts off those in its way, and one of the surroundings is left out this time. The
  continuous ones (below) are 41 to 61 KB, each alone in the cache, so of two in view one is
  heard: the one in the cache, till the other is asked louder by 8 (nearer by four cells),
  which is then read in when the first's time is up (`e_ambient_tick`): the card is read when
  the nearer of them changes. (Before, the first of the two in the table was started again the
  tick it ended and the other left out for as long as both were in view, however near.) One of
  them cut off for another sound's place has its channel no more (`CONT_CUT`): the stop when
  its source went out of view landed on whatever played in that channel by then, usually the
  sound that had cut it. Where a
  sound is one of several by the dice (the fire's three, the bubbles' five), one that needs
  no reading is taken if there is one (`sound_of`): the fire's are 36 to 44 KB each, so only
  one is in the cache at a time, and reading another as each started cost a quarter of a
  second, every second, by any fire. The cache is too small for what some places sound
  like (over the play-through 583 sounds were read into it, 24 MB; with these rules, over its
  37 stages of now, 284 and 8.1 MB, 387 left out, 313 of them the fire's three in one stage
  that stands in a cave of fire fields, and 57 cut off; a generator's shot, 65, and the sound
  after it, 7, are 66.9 KB together, so the second still cuts off the first: a cache of 66 KB
  holds both, for 2 of the 3 KB the Jaguar's shape pool has over its least, not taken), and
  13 of the 116 sounds are longer than it and are
  never played, the surf (49), the fields' hum (52) and the magic weapons' (104) among
  them: the sounds want a place in the GameDrive's memory. It is played at
  a world cell as the original's `PlaySoundAtItem` with the AdLib: volume 127 less 2 a cell
  across and down from the avatar, panned by 2 a cell across. A door's turn plays Black Gate's
  30 (opening) or 31 (shutting), as `toggleDoor` does. On the Jaguar the DSP mixes four
  channels at each I2S interrupt (`jaguar/sound_dsp.s`), the console's left output being
  `RTXD` ($F1A14C) as the netlist has it. Virtual Jaguar plays it on its right, so in the
  emulator the pan sounds reversed. On the PC, `--wav` writes the same mix.
- **Music** (in progress). The original's AdLib music is standard MIDI files (`ADLIBMUS.DAT`)
  played by its own song player and AdLib driver, which write the OPL2's registers at its 60 Hz
  tick. As with the effects, `u7musdro` (engine/tools/musdro.cpp) runs the port's upstream copy
  of that player and driver as they are, with the timbres (`U7VOICE.FLX` record 1) and the game's
  volume for each song, and records the writes; a song that loops (the player's loop
  controllers) is recorded to its first jump back, where its loop starts the tick the player
  marks it. `tools/muspack.py` packs them as `ENGINE/MUSIC.FLX` (6.2 MB, 54 songs: register,
  value pairs tick by tick, the loop's offset in each). `tools/mkmusic.sh <u7musdro> <STATIC>
  <out>` does both. `core/opl.c` is the engine's own OPL2 (nine two-operator channels, the four
  waveforms, feedback, both connections, envelopes with key scale rate and level, tremolo and
  vibrato; no rhythm mode, which the music never uses), integers only, a block of 16 samples at
  a time: the ticks due, the envelopes, each operator's step and the gain it glides to across
  the block (a step at once clicks), then the samples a channel at a time. On the Jaguar the
  DSP runs the same (`jaguar/sound_dsp.s`, beside the sound effects' mixer), a few blocks
  ahead of the I2S interrupt, reading the song's writes itself from a 16 KB ring in DRAM that
  the 68000 fills from the card (`e_music_service`, a chunk a frame at most; the card is
  sought before a read only when it is not at the place already, `files[].card`: the music is
  read on from where the last read ended, and a seek before each 4 K was two thirds of what
  its reading cost, 4% of the 68000's time on a walk in the emulator with the card's timing;
  what a seek costs on the console's GameDrive was not measured) and keeping its
  own 60 Hz ticks by the samples, so a PAL console plays at the same speed; its samples are
  the C's bit for bit (a test build, `-DENGINE_MUSIC_TEST=n`, plays song n alone and copies
  them into the frames for a RAM dump: 94,656 of song 22 matched). It takes about 1.4 % of the
  frame rate (43.1 against 43.7 fps over the same run). The songs play as the original's
  `PlayMusic` has them: the usecode's (0x2e), the music eggs' (their song, and whether it
  comes again when it ends, till all go away), background songs looping or ending, a piece
  holding the background off, a short one played after the current song comes round; a song
  over, the background (6) again. On the PC `--music n[,seconds] --wav out` plays song n the
  same way (its loudness over time follows adlconvert's Nuked render of the same writes,
  correlation 0.89-0.97; spectra 0.89). A song over, the background again (PlayAmbientSounds): at sea under sail
  the sea's (8), under a mountain the dungeons' (52), else the land's (6). The songs are saved
  (MUSC: the one going, the one to come again and whether it does), the one going played again
  when read, as the original's load.
  Ambient sounds (the original's PlayItemAmbientSound and PlayAmbientSounds): each game step, for
  what the view shows (below its ceiling) and those in it, fire crackling (not again while it
  plays), surf, bubbles, clocks ticking and striking the hour (one every ten ticks, as many as the
  hour), mill stones and water wheels, energy fields, magic weapons, slime, caverns; the continuous
  ones (pools, water, moongates, the Guardian's portal, the generators, orreries, ghosts and
  fields, beams, bees) kept going at the loudest asked for and stopped when none asks; crickets in
  the night out of the dungeons.
- **Shapes** are read on demand into a ring that gives the oldest way; the movers' are kept apart.
  They are in the engine's own form (`engine.h`, `E_RUN_`): per run one long for where it is, how
  long, and whether it is a fill, then its pixels padded to a long; colour 0 kept as 255, black
  in the palette too, so a layer over the ring can take 0 as clear. Short fills become raw pixels,
  so a span is mostly one run. The form is made once on the PC (`u7jagdata`, below) and read as
  it is. Without the dataset the original's shapes are converted as they are read: on the Jaguar
  by the GPU (`jaguar/convert_gpu.s`), on the PC by the C in `core/shapes.c`, which the GPU's
  output matches byte for byte. Shapes are drawn from a list the GPU works through while the
  68000 goes on; rows of 16 pixels or more go to the blitter.

- **Usecode** (`core/usecode.c`, `e_uc_`): the original's (`STATIC/USECODE`), run as its
  interpreter runs it: its opcodes, its values (lists of numbers and strings, worked on by the
  original's rules for mixing them), its game flags, and its intrinsics as they are needed. The
  file's functions are found by number once and read into a code area (128 KB) as a run calls
  them; a run's values go in an area of their own (64 KB), let go when it ends. Where the
  original waits for the player it stops: each line said, each answer asked for (a
  conversation's `converse`, the intrinsics that ask); the backend shows them and resumes it.
  The conversations' intrinsics are done (faces, the answers offered, saved and given back,
  NPCs' names, properties, flags and alignment, the party, the time, distances); every NPC's
  conversation (the 255, 5,765 answers picked in all) runs to its end without an intrinsic it
  needs missing, but those for items (finding them, their frames and qualities) and the
  avatar's belongings (gold counted: none yet). On the PC, `--talk n --answers a,b,...` (or
  `auto`: the newest answer not yet asked) prints NPC n's conversation.
- **Conversations shown** (`core/talk.c`, `e_talk_`), in Black Gate's layout: the speaker's face
  (`FACES.VGA`, read in and converted as wanted) at the top left with what it says beside it,
  a second speaker's below, the avatar's face and the answers between, in the original's
  yellow font (letters stepped as its printer steps them). Text is broken as the original
  breaks it (`~` a line, `*` a page, `^` a capital; a page that runs over cut at its last line
  break, sentence or comma), a page at a time; the answers are laid out as its answer pane
  (each after a bullet, along the line while it fits). On the Jaguar B speaks to the NPC ahead
  (or the nearest within 2 cells); A pages on and picks, the pad moves the original's pointer
  (its gauntlet) from answer to answer; the world waits while they talk, so once each of the
  three frames holds the conversation nothing is drawn till a key changes it (drawn every
  frame, its letters, a shape each, took the frame rate from 42 to 20). On the PC `--talk n`
  with `--out` saves a picture at each stop. `-DENGINE_TALK_TEST` opens Iolo's at the start.
  Items in the world are given the usecode as numbers (`e_thing_ref`: their place in the
  table of moved items, so a number stays the item's while the game runs): finding the nearest
  or those about (`FindNearest`, `FindNearby`), their shape, frame, quality and quantity, a
  new shape or frame, taking one away, sounds at one.
- **Belongings** (`core/held.c`, `e_held_`): what each NPC carries, read from `NPC.DAT`'s
  contents (bags and backpacks holding more), kept as a table the usecode refers to by number
  (from 0x4000). The original's rules: a counted item's count in its quality's low 7 bits, what
  a locked chest or sealed box holds not counted, an NPC carrying twice its strength in stones
  (`WGTVOL.DAT`'s weights, coins and reagents a tenth), a container what its bulk leaves room
  for. The usecode counts (`CountObjects`), takes (`RemovePartyItems`: none when the party has
  too few) and gives (`AddPartyItems`: stacks of at most 100, each to the first member who can
  carry it) the party's, makes and takes up items and puts them in the world or on an NPC
  (`CreateNewObject`, `SetLastCreated`, `PopToMap`, `PopToNPC`), reads and sets their quality
  and count, lists a container's, and knows when the avatar wears the Fellowship's medallion.
  So a shop sells: Camille's carrots cost one gold for three. `InputNumericValue` shows the
  original's slider (`GUMPS.VGA`'s back, thumb and buttons, the number in font 2): left and
  right step it, A takes it. On the Jaguar the keypad types it too (not the original's): the
  digits make a number, set as a dragged one is (down to the step, within the range; a digit
  past the range starts it again), `*` clears it, `#` takes it. Not the original's: an item given goes in its NPC's first
  container with room, else on it (the original fills hands and slots first; nothing shows
  where yet). (The paperdolls, bags and saving: below.)
- **Using items** (the original's double-click): on the Jaguar A opens or shuts the door ahead
  (the engine's doors, as their usecode does it; `e_door_ahead`: the cell ahead, those beside it,
  the one past it, then further out, then the nearest door standing open within 4 cells not
  behind the avatar: a door gone through north and south opened facing it lay too far to the
  side to be shut again; a tap of the pad turns the avatar to face it, caught by the blank's
  interrupt: the walk reads the pad every 8 blanks, and a quicker tap was lost), else uses the item ahead (`e_thing_ahead`: the
  cell ahead, those beside it, the one past it; the highest with usecode). Its function (its
  shape's; a book of quality 100 on, the books') is run for it through the conversation screen
  (`e_talk_use`). A function it asks to be run after a walk to the item (`PathRunUsecode`) runs
  when it ends, the item being at hand. Books (gump 32, two pages) and scrolls (gump 55) are
  read as the original's conversation modes 3 and 2 lay them out, in font 4: each say on a line
  of its own, '*' ending a page, a book's left page going on to its right, full pages waiting
  for A; signs (gumps 49-51) show their lines centred in their own font (runes, mostly) till A.
  A book's or sign's gump and font are read in to the faces' room (no face is shown meanwhile),
  converted by the backend (the Jaguar's GPU: a sign shows within a few frames; the 68000's C
  took 2 seconds). A gump past the converter's reach from its hot spot (a book's 307 wide) is
  cut in bands up to 256 wide, each centred on its own. An item that asks for something to be
  pointed at (`ClickOnItem`: a key's door or chest, a bucket's well) shows the original's green
  cross-hairs (`POINTERS.SHP` frame 2) a cell ahead of the avatar, the world waiting; the pad
  moves them (a pixel a frame, faster held), A points, B lets go. What is drawn under them, the
  frontmost (`e_pick`: each static's and mover's picture tested pixel by pixel, ordered as they
  are drawn), goes to the usecode as `[item, x, y, z]` (an NPC by its number, the ground as its
  cell). A key locks and unlocks doors this way; A on a locked door runs the door's usecode.
  Chairs and beds as the original: a chair's usecode sits the avatar in it (`SitDown`: the sit
  schedule's use spot and pose), a bed's puts it to bed (`SetWorkType` 14 then `NapTime`: the
  sleep schedule's use spot, into the bed along it, its cover over it) and runs the bed's sleep
  (0x622) for it: the screen fades out (`FadePalette`), the clock goes on the hours it chooses at
  once (`AdvanceTime`, 1500 ticks an hour), and the script it posts on the bed wakes the avatar
  33 ticks later (0x636 fades in, 0x623 "Arise..."). The walk there is not walked (the item is at
  hand); the pad stands it up again (out of bed, the cover back). The items' scripts (`Post`,
  `PostInFuture`) are kept as the original's action queue keeps them (bytes, numbers above 255
  as two, texts quoted; more than one on an item when posted with NO_HALT, else the others cut
  short, one marked FINISH then run to its end at once) and run as its `Action::execute`: a
  visible step a tick (CONTINUE runs the next in the same tick), loops, waits, frames, steps
  and moves, turns (and a turn with an animation's step, `W`), the a-p poses, barks, music,
  sounds, eggs hatched (`H`), a teleport egg's teleport (`Q`), the usecode functions they call
  (event 2, an egg's 3), the item removed at the end when it says so; an NPC a script holds waits on
  its schedule meanwhile. The functions asked for run through the conversation screen when it
  is free. Brion's orrery (`SetOrrery`) puts its eight planets where the original's table has
  them for the phase the game has reached; a fishing rod asks whether the ground is water
  (`IsWater`); `FlashMouse` plays the no-can-do sound (the pointer's sign is not shown).
  The game's speech (the Guardian's: STATIC/U7SPEECH.SPC, each entry one block of 8-bit samples
  at 9615 Hz): `StartSpeech`, `PlaySpeechWait` (not waited for), the scripts' `V` and speech
  eggs play its track; `GetSpeechTrack` says the last asked for. Without it (the file not there,
  or on the Jaguar not kept in the GameDrive) they say 0 and, as the original's without a speech
  card, the line is shown as text (ShowSpeechText, 0x614). On the Jaguar the file is read into
  the GameDrive's banks 14-15 with the rest at the start, and its samples made 16-bit at 15980
  Hz (straight lines between) as they go into a channel's ring, read in 512 bytes at a time
  while the GPU and the blitter are idle (eb_finish). The samples are made by a 68000 routine
  kept in RAM (`speech_make`, 112 bytes: one 16-bit multiply a sample), 16 at a time straight
  into the ring, the DSP told of each 256, and a top-up reads on till the ring is full; the
  ring is topped up between the world's turn and the drawing too, and before each translucent
  static is blended. (In C in the cartridge each sample was a call to the 32-bit multiply, and
  at the console's speed a second of speech took 1.14 s to make: a spoken line broke up, 12 s
  for one of 5, in the emulator at the console's timing; not tried on the console either way.) `-DENGINE_SPEECH_TEST=track` says one 60
  ticks in (the avatar says whether it played, and how much it read in).
  On the PC
  `--use-near` uses every usable item about the avatar (`--put type` puts one beside it first),
  `--use-ahead dx,dy` the one ahead (`--aim dx,dy`: pointed at that many pixels from the
  avatar's feet when asked; `--find a,b,..` lists items of those shapes about it; `--uc-trace`
  logs each intrinsic and call), `--ticks n` runs the scripts
  n ticks after, `--uc-function n` runs function n on the item ahead instead, `--use-all` runs each shape's function on an item made for
  it; `-DENGINE_USE_TEST=type` on the Jaguar uses the nearest of a type at the start.
- **Containers** (`core/inv.c`). A on a chest, barrel, crate, bag, desk or body opens it as the
  original does (no usecode: its `Item_canBeOpened` types), and Option the avatar's backpack
  (over what is open; again, all shut). Each kind has the original's gump and contents area,
  and its contents are laid out as its `ItemGrid` lays them out (row by row by picture size, a
  full one starting again further in). A world container's contents are read from its region's
  `U7IREG` the first time it is opened, into the held items (`E_HELD_WORLD`), and kept there;
  the usecode finds them too. The gumps go in the faces' room (as books do), up to three, one
  over another. The pad steps through the top gump's items, the gauntlet at the one picked and
  its name under the gump (the original's naming: article, base, singular or plural, the count,
  some by frame); A uses it (a container opens over it; else its usecode, food asking who eats),
  C moves it across (from the world's container to the avatar's first container with room, or
  from the avatar's into the world's container under it; a pile joins one of its kind, gold and
  arrows showing their count by frame), B shuts the top gump. A refusal shows the original's
  pointer for it (TOO HEAVY, WON'T FIT, the red X). The world waits meanwhile. (The
  paperdolls, and the hand that drops items on the ground and drags them: below.) On the PC `--inv keys` presses keys (`l r u d a b c`, `o` for
  Option) in the container ahead, `--inv-avatar` opens the backpack.

- **Equipment and the paperdoll** (held.c, inv.c). Each held item on an NPC itself may be worn
  in one of the original's twelve slots (0 the back, 1 and 2 the hands, 4 the neck, 5 the body,
  6 and 7 the fingers, 8 ammunition, 9 the head, 10 the legs, 11 the feet), READY.DAT giving
  each type its slot (20: both hands, 21: both of 6 and 7). Reading NPC.DAT wears what each
  carries where its slot is free (the original's EquipCarriedItems); an item given to an NPC is
  worn first if its slot is free, else goes in its first container. Option on the Jaguar opens
  the avatar's paperdoll (the original's inventory gump: 57, the companions' 59-68), what is
  worn drawn at the original's slot places, the load under it ("07/36": stones of twice the
  strength); Option again, the next party member's, after the last all shut. A on the backpack
  opens it over the paperdoll; C takes what is picked off (into what is worn on the back), and C
  in a container over a paperdoll wears the item (refused, the red X, when its slot is taken).
  Combat now takes the weapon from the weapon hand and the armour from what is worn. The
  avatar's paperdoll is the man's (57) or the woman's (58) by the NPC's flag (the original's
  typeFlagsHigh bit 2, NPC.DAT byte 52), as are the usecode's AvatarSex and NPC property 10
  (`--female` on the PC, `-DENGINE_FEMALE` on the Jaguar: the avatar a woman, her shape 989, as
  the original's character made would have it). The stats gump (the original's StatsGump, 47): the name, strength, dexterity,
  intelligence, combat, magic and mana (the avatar's; others n/a), hits, experience, level and
  training, in font 2 at the original's places, and the state's icons (28: asleep, poisoned,
  charmed, hungry (food under 10), protected, cursed, paralysed); Option on a paperdoll
  shows its stats, Option on those the next member's paperdoll; with the hand, the paperdoll's
  heart (25) opens them. The paperdoll's other buttons (the original's, with the hand): combat (46,
  the avatar's: on or off), the disk (24, the avatar's: the save menu), protect (7: the party's
  leader, whom those protecting guard; not while it protects, nor alone) and the attack mode
  (12: the next mode, the avatar's nearest, weakest, strongest, defend or manual, the others'
  all but manual), the default kept in its record (bits 20-23 of its experience's word, saved).
  The modes as the original's: an NPC's set with its activity, the party's its default, others'
  by their kind's category and its odds (CategoryAttackModes); targets chosen by it (ChooseTarget:
  nearest; weakest or strongest by hit points; defend, the weakest when hurt to half; berserk, a
  third of the time at random; random), the avatar's own blows too (manual: none). Protecting
  (the original's combat groups): a leader for each side (the party's by the protect button; others'
  rallied round one of theirs knocked down by another side, RallyProtectors: by the side's chance,
  100, 75, 50, 25, each thinking one about not fleeing nor berserk, a cry), those protecting after
  a foe fighting it that none other protecting has (FindLeaderAttacker), else back within 6 cells
  of it; the leader down for good or gone, nearest again. Flanking: spots for a side's flankers
  across the gap between the two sides' middles (a line a fifth of the way from the foe's, one
  through its own: the farthest cells it could stand on, by turns one side or the other), first
  beside its own side, then the foe's; there, defending. Struck by another side and not down, a
  thinking one calls for help by its side's chance (100, 85, 70, 55: CallForHelp): up to two of its
  side about, not fleeing, protecting or flanking, turn on the one who struck it (into the fight
  if not in it). A flanker that thinks (intelligence 15 or more) goes to its spot by a route
  (PathToSpot's, 60 steps searched), others straight. One item in both hands (or both of slots 6
  and 7) draws the original's mark (48) on the second slot, the paperdoll's brown over its guide
  line. (As the original's, an item put on a taken slot is not swapped for what is there: into it
  if that is a container, else refused.)
- **The pad** on the Jaguar is read in the blank interrupt (its VBL hook), its presses gathered
  till the game takes them: a short press during a slow frame (a gump read in) is not lost.
- **The party** (kinds.c). `JoinParty` (Iolo's "join", or `e_uc_join`) puts an NPC in the
  party: it leaves its schedule, is always in a mover slot, and follows the avatar as the
  original's `MoveParty` has it: a place in the original's formation for the party's size, hung
  off a leader and turned with the avatar a quarter at a time; after each of the avatar's steps
  (two passes; one when it stands) each member steps to the free cell nearest its place within
  reach of its leader, never into a doorway nor onto a member ahead of it. Over 3 cells off it is
  lost: it walks a route back at a run, or with none (and off the screen) is put just past the
  screen's edge on its side.
  The party is not in the avatar's way, as the original takes the whole party out of its grid
  for the avatar's step (`RemovePartyFromCollision`): the members following are left out with
  the avatar itself while it steps or plans a route (`e_mover_self_with`). One the avatar has
  stepped onto steps aside at once, any way but the avatar's and first toward its place in the
  formation, never into a doorway (`kind_avatar_into`, the original's `StepAroundMember`); with
  nowhere to go it takes the cell the avatar left (that last never happened in a test). And
  the avatar's mover is put on its new cell before the party steps (`e_mover_place`): it was
  put there after, so a follower was told the cell was free and stepped onto it. Before this
  the party boxed the avatar in: of 14 scripted walks about Britain with a party of three one
  arrived, the rest stopped with no way on from where the first ended; now 11 arrive (the
  three that do not run out of the legs the test gives them).
  A member's step asks of each of the nine cells first what is cheap (taken by a member ahead,
  too far from its leader, no better than the best so far) and only of one that would be chosen
  whether the step can be made and whether it is a doorway: both look through the statics
  about, and asked first of every cell they were a fifteenth of the 68000's time on a walk
  with a party (the square walk through Trinsic in the emulator at the console's timing, the
  profiler on: 6.6 blanks a frame before, 5.5 with this; the same pictures).
- **Combat** (kinds.c), the original's simply. C on the Jaguar turns combat mode on (the party
  to work 0) and off (back to following). Each combatant gains its dexterity in points a tick (56
  at most; a step 16, a swing 24), fights the nearest hostile by alignment, steps toward it, and
  swings with the original's roll and damage (strength, the weapon it holds or its kind's own
  attack, less the armour: `WEAPONS.DAT`, `ARMOR.DAT`, `MONSTERS.DAT`, read into 4.5 KB of the
  pool). Its reach is the original's (GetAttackRange, PrepareAttack): from its middle at its top
  to the other's middle, by their footprints and heights, the greatest of across, down and up,
  within its weapon's range (a thrown one's at least its combat, or twice, as its strength
  allows; else its kind's), in its line; a thrown weapon is thrown past its range of the gap
  between their footprints (IsRangedAttack); one with nothing to shoot strikes only from beside.
  So big monsters (2 by 2) reach each other, and swords (range 3) strike from a cell or two off,
  as the original's do. A blow with its kind's own attack does its strength's damage even when
  the kind's damage is 0 (the original's DealDamage). Under 0 hit points it is knocked out (lies down); under minus a third of its strength it
  dies, leaving the original's body for its kind with what it carried in it. The party finishes
  off a monster lying helpless. The avatar, the pad left be, fights on its own. A new game's NPCs
  start with their strength in hit points (NPC.DAT has none). The usecode's SetAttackMode puts
  one into combat with a mode; fleeing (7: the Fear spell, a smoke bomb, a cat used) it steps
  away from its oppressor (SetOppressor, else the nearest foe), straight or to either side,
  swings back cornered, and stands once 20 cells off; InCombat says whether one in view fights.
  Scripted fights (ambushes, the Fellowship) set their NPCs' work to combat, which they then
  fight by. Missiles (the original's MissileTracker, simply): one holding a thrown or shooting
  weapon (WEAPONS.DAT's use: a missile weapon always, a thrown one past its reach) shoots at its
  foe in range and sight, one in the air at a time: arrows and bolts taken from its ammunition
  slot (AMMO.DAT's family), a weapon thrown itself from its hand (one of a pile), a wand's
  charge used (gone with its last if the original uses it up); a monster with nothing in hand
  uses its kind's own WEAPONS.DAT record (the original's GetNpcWeapon: a sea serpent's fireball,
  a reaper's lightning, a slime's spit, a bite). The missile flies the original's path in eighths
  of a cell (half, one or two cells a tick by the weapon's speed) in its way's frame, the
  weapon's sound played (its number less one, melee swings too); a homing one (a hawk, energy
  mist, the firedoom staff) turns after its target and always hits; a returning one (boomerang,
  magic axe) flies back to the thrower's hand. At its mark, or meeting its target on the way: an
  explosive one bursts (the original's Explode: its type's effect sprite, sound and radius, the
  damage done to all about in sight but the one who fired it, the party too); else the hit rolled
  (an auto-hit weapon always) and the weapon's damage and the ammunition's done, with the
  weapon's ills (sleep, the curse, poison, paralysis: each unless warded, safe by kind, or won by
  roll; melee too; a weapon of no damage does only its ills; paralysed NPCs take no turn); what
  was shot is left where it came down unless the original takes it away (it hit and is not kept;
  bolts of magic, charges, breath and bursts never stay). Monsters made (eggs, scripts) carry
  their kind's equipment (EQUIP.DAT, each item by its chance: armour worn, a weapon with some of
  its ammunition, a wand's charges, dragon breath), the best weapon readied (the original's
  RateWeapon and SelectWeapon, the best ammunition quivered; another taken up when a thrown one
  or a wand runs out), the rest in a chest, backpack or bag; spawned monsters are numbered from
  500 so they can carry (older saves renumbered on loading), and are among those about at once.
  The avatar, left be, shoots too. Spells' strikes (the original's spell functions, 0x640 on, run
  for the caster with event 1): SetToAttack sets who is to strike what (an NPC, or GetTarget's
  spot and the item there) with which weapon, and the script's attack step strikes (the original's
  ResolveAttack: a missile when ranged, a spell's weapon taking no ammunition; else a blow, or a
  burst); AttackObject strikes at once; FireProjectile fires a missile from an item its way the
  weapon's range. A missile at a spot strikes whoever it meets on the way; a weapon's usecode
  (WEAPONS.DAT's function) runs on what it struck with event 4 (most spells' own functions: Death
  Bolt, Unlock Magic, Douse). The script's hit step and ReduceHealth take hit points, ApplyDamage
  strikes against armour; Summon and Clone make one on our side beside the avatar; StopTime holds
  all others; Armageddon kills all but the avatar, Lord British and Batlin.
  The spellbook (761; the original's Spellbook gump, CanCastSpell, TryToCastSpell): used from the
  gumps it opens over them, a circle a page (its name across the heads), the eight spells'
  pictures the book has, how many times each can be cast by the avatar's reagents, the bookmark
  on the last cast; the pad's left and right go across the pages, up and down the spells, A
  casts (its circle in mana, the caster's level as high, a reagent of each it needs taken from
  the avatar; the gumps shut and the spell's function run for the avatar), B shuts it. A book's
  spells are kept apart (its quality its entry), read from the game's 18-byte records (the world's,
  containers', NPCs') once each, saved (BOOK); AddSpell adds one. The NPCs' experience and training
  points are read from NPC.DAT and saved (EXPR), as the original awards them (half a foe's combat
  strength for a knock-out or a kill; three training points a level), its level 1 and one for each
  doubling from 100; the usecode reads and adds them (properties 7, 8). Saves made before these
  two sections load still (none read). A page turns as the original's turnTo: the side turned to
  shows the new circle, the text goes, the page-turn's four frames (gump 41) are drawn over the
  book a draw each, then the other side and the bookmark follow (on the PC `--book` key `w`
  draws once more). The gumps are kept a frame each (a spell's picture has a frame a circle), in
  the top 24K of the panels' room while they leave it free, else in their own 8K; so the open
  book is no longer read from the card at each change.
- The ending (the original's ENDGAME.EXE, core/ending.c): EndGame (0x75) won keeps the game's
  days in ENGINE/ENDING.DAT and begins the program again, which plays the ending before the menu
  (as the original's game exited to it): STATIC/ENDGAME.DAT's three films (Autodesk FLI, decoded
  by the 68000 a frame each 5 blanks, the original's 4 ticks and its wait's one more), the
  torches' flames over the first two, the Guardian's lines printed as without speech, the cards,
  his threat, the epilogue's pages (1000 ticks or a key) and how long the game took (years of
  364 days, months of 28) till a key; the original's fades, a step a retrace (a blank here).
  Its room is the spare room (the shapes' pool before the world begins). The text is made into
  runs once a part (the 68000's spans were 7 blanks a frame for six lines), the third film's
  first frame kept decoded (its ring frame does not give it back). The credits follow it.
  Lost (0x75 false): "The End" at the next start. The score is ENDSCORE.XMI's AdLib songs (3 and
  4) as the 1991 AIL Ad Lib driver ENDGAME.EXE ships plays them with XMIDI.AD, Origin's TVFX
  timbres too (adlconvert's dump --ail-build 1991, MUSIC.FLX 70 and 71), at the game's songs' gain (its XMIDI
  volumes a third of the menu's songs'). With the speech (ENGINE/ENDING.FLX, engine/tools/
  endpack.py: the Guardian's three lines and U7SPEECH.SPC's 21 and 30, at 15980 Hz) the Guardian
  says his lines instead of their being printed, the second film's flames going on till he is
  done, the threat till he is done and the score has ended; without it, the original's printed
  lines. On the Jaguar ENDING.FLX (2 MB) is read from the card into the GameDrive's banks 12-15
  the first time it is wanted (through the spare room), and shown in pages 1-4 while it plays,
  as the intro's are. engine/tools/mkmusic.sh makes MUSIC.FLX's 70 and 71 and ENDING.FLX with
  the intro's sounds.
- The menu's other screens (the original's MAINMENU credits.c, core/credits.c): the credits and
  the quotes scrolling a pixel each 7 ticks (MAINSHP.FLX's texts 14 and 16 with their \C \L \R
  \Pn | #n #S codes, its pictures 20, the font 9), the credits seen to their end opening the
  quotes (ENGINE/QUOTES.DAT), a marked quote turning "oink! oink!" past the middle; the
  butterfly after the quotes (its flight, its landing, the bolt); "The End" of a lost game (text
  21, then THE END OF ULTIMA VII, THE END OF BRITANNIA AS YOU KNOW IT..., red, black); the menu's
  Endgame (once the ending is seen) playing it again, then the credits. The scrolls' lines are
  drawn once each into a 512-row circle the backend copies from (700 letters a frame were 10
  blanks on the 68000). Their songs are the menu's (MUSIC.FLX 68 the credits, 69 the quotes, 64
  the butterfly), faded out as the original's; the credits end with U7SPEECH.SPC's 30, the
  butterfly and "The End" with its 21; the bolt's thunder (the menu's ZapSound: u7musdro records it
  as the intro's effects, ENDING.FLX's entry 5) at the effects' level. On the PC `--credits k`, `--quotes k`, `--the-end k`; on the Jaguar
  `-DENGINE_SCREEN_TEST=1` (2, 3) runs one at the start.
  On the PC
  `--ending k,days` (a picture every k blanks); on the Jaguar an ENGINE/ENDING.DAT of 01 and the
  days (two bytes, low first) plays it at the next start.
- The view elsewhere and the map (the original's DisplayArea, RunWizardEye, ShowWorldMap): a
  crystal ball (or the gem) shows its place, the roofs over its level lifted, through the
  original's lens (sprite 10, its glass blended) till A or B; the Wizard Eye and the telescope
  show the same from the avatar, moved by the pad 4 cells a turn (4 blanks), the spell's 200
  turns, the telescope's 1000; the cloth map (and Peer) shows the map of Britannia (sprite 22)
  with a cross at the avatar when the party has a sextant and it is out of doors. The world
  waits meanwhile. The sprites are too big to convert in the reading room, so they are kept
  there as the file has them and drawn span by span by the CPU. The people drawn are picked
  about the view's middle (again each 8 cells the eye goes), and about the avatar after; those
  left out keep their routes and doors, the world waiting. On the PC `--uc-at 10,178,1,-356`
  (the map), `--uc-at 10,744,1,-356` (the telescope; the walk moves it), `--give 729,2` then
  `--uc-at 10,729,1,item` (a crystal ball; `--give` prints the item's number); on the Jaguar
  `-DENGINE_UC_AT=100,744,1`.
- The light (the original's ScreenPalette): the palette follows the game's time, from
  PALETTES.FLX: day (0), or overcast (4) or fog (5) by SetWeather's weather; dusk (1) at 5 and 20
  o'clock; night (2) from 21 to 4; each crept to over sixty game minutes (the weather's over ten
  steps). In the dark (night, or a dungeon: under a roof with a mountain's top over the avatar,
  always dark, music 52 in and 6 out) a Light spell's palette (6, CauseLight's ticks running only
  in the dark), else the light about (the original's GetLightStrength of lit things in view and in
  the hands of those about, by nearness, summed and a 32nd): under 7 a candle's (7), under 20 one
  light's (11), else many lights' (12), else night's; those put at once, and the time's put back at
  once when they end (and when a game is begun or loaded). The Jaguar shows all the colours again
  when it changes.
- The weather (the original's weather.c, SetWeather and weather eggs): rain (2), snow (1) and
  sparkles (3) as up to 125 one-pixel drops (sprite 0's frames) falling along a diagonal to a place
  picked at random, snow and sparkles ending in a sparkle, not drawn under a roof or in a dungeon
  (sparkles anywhere); a storm (1, 2, 5, 6) first blows three clouds or more (sprite 2's shadows)
  in from the edge the avatar faces, then builds up a drop a tick, holds (a cloud now and then),
  and dies down when an egg's time is up. Rain plays song 4 and snow 5 (stopped with it). By day
  rain flashes lightning's palette (10) one to three times with thunder (a chance of 3 in 99 a
  tick), as Lightning does; the avatar hurt badly (more than a third of its strength in a blow, or
  left with under a quarter) flashes red, fading back over six ticks. A weather egg posts the
  original's script (the weather, its minutes or a long while, dying down); the scripts' weather
  step waits while another weather is on. Saved (WTHR; the drops fall anew). Translucent colours
  over black now blend as black (the engine keeps black as 255, which XFORM.TBL has no entry for:
  it showed yellow). On the PC `--weather type[,f]`, `--calm f` (dying down), `--hurt f`; on the
  Jaguar `-DENGINE_WEATHER_TEST=type` (60 ticks in), `-DENGINE_HURT_TEST`.
  Missiles (but those passing blockers) stop at a wall or a door, down in the cell before; one
  standing in the way is struck by the original's roll (its damage, less the farther it has
  come, against that one's combat), else it flies on past; whether one can be fired at another
  is a test missile on the same path (HasLineOfFire: a wall, a door or another in the way stops
  it). A continuous one (the death vortex: its ammunition kept and removed at its stop) bursts
  where it was each update as it goes, after its target (homing) and about it, or where it is
  once it is gone, till its time is out (its range times ten updates). A creature's food is its
  meat (GetMeatFrame: a deer's, a cow's, ...). (A monster wears what it is given where it goes;
  its weapon and armour are those.)
  (The party's dead are saved, DEAD: still to be raised after a load.) Charm (the original's CharmNpc, UncharmNpc): a weapon's charm (the Charm
  spell's, 80), against the struck one's intelligence, puts it on the striker's side, and the
  usecode's flag 2 (Mass Charm's) on the good side; its own side kept (the status's 0x60), those
  fighting it let go and it fights anew for its new side (a charmed party member against the
  party); kinds safe from charm or power, and the dead, are not. It wears off (5 in 1000 a tick)
  back to its own side. The avatar too: on its charmer's side it fights the party in combat
  (its own blows at the nearest of them, as the original's), and they it. NPCs are tinted as the
  original's SetNpcTint has them, a blow's flash for a frame, then charmed, cursed, paralysed,
  protected, poisoned: their 27 tint colours (NpcTintColors) what is under them through
  XFORM.TBL's table 11-16 (drawn after the rest, as the glass ones). A harmless blow plays its
  sound (5). On the Jaguar `-DENGINE_TINT_TEST=status` (the avatar so, 60 ticks in: 0x2000
  poisoned, 0x0100 charmed). On the PC `--charm f` charms the first monster
  spawned.
  Invisibility (the original's quality flag 1, in each NPC's record's byte 11, and the usecode's
  flag 0: the Invisibility spells, the dust): the avatar invisible, the invisible palette (3)
  over all, at once; the party invisible drawn as glass (DrawFrameTranslated: what is under them
  through XFORM.TBL's second table; on the Jaguar after the GPU's movers, with the statics in
  front of them again), others not drawn nor picked. Those whose kind does not see the invisible
  (MONSTERS.DAT) do not fight them, hounds wander about instead, guards and talkers loiter, and a
  witness to a crime only calls out (a voice from nowhere). It wears off (5 in 1000 a tick; 5 in
  10000 with a ring of invisibility carried, the ring then gone); kinds that start invisible
  spawn so; a revival ends it. In a fight, mages, liches and the like (445, 446, 154, 317, 299, 519, 504, 511, 354) turn themselves invisible now and then in place of a blow (CanTurnInvisible: under 1 in 375 a point of intelligence; sprite 12, sound 44); those of
  them that can (and wisps, 382, 534) teleport about the avatar in the line of the one they fight,
  where they could walk in 60 steps (TeleportInCombat: under 1 in 45, most when within its
  reach; sprite 7, sound 43), and five summon others by the original's odds (SummonMonsters:
  under 1 in 600; skeletons rise from the ground about the avatar, others come from off the
  screen; sprite 13, sound 60 or 67). Where they arrive by magic, the original's arrival effect:
  a fire field gone in a while, dust about it; temporary items (gone once outside the chunks
  held, as the original's). A teleporter fleeing and cornered teleports away about itself, and one
  15 or more cells from its foe now and then (1 in 5) does the same (ApproachTarget's). One that shoots
  further than it can be struck, thinking (intelligence 18 or more), keeps its distance: a step
  away to where it can still shoot (FleeStep, not in a panic; a dragon from the avatar). Not yet:
  invisible items. On the Jaguar `-DENGINE_INVISIBLE_TEST` (the avatar, 60 ticks in). The original's UpdateNPCStatus a tick: the hour come round, every NPC hurt
  heals a sixteenth of its strength (the party only when well fed: food 10 or more), people's
  mana half back, the party's food one less (food: 0-31 in the NPC's flags' top bits, 18 for a
  new game as the original's, and for a save from before it; NPC property 9, FeedMember's);
  the party hungry saying so (5-9 now and then, 1-4 more often), famished (0) hurt and saying so, one down coming to above 0; those
  about, by chance, a hit point back when down (15 in 1000, up at 1), one asleep out of bed
  waking, poison, charm, paralysis, the curse and protection wearing off, poison hurting. The
  avatar knocked out lies, the pad not taken, till it comes to. A party member killed joins
  the original's dead list and leaves the party. The avatar killed leaves its body (what it
  carries kept), is gone from the world (held) and, lying two seconds, the original's removal
  runs ReviveAtShelter (0x60e, event 4): the dead revived (GetDeadParty, Resurrect: the body's
  NPC up again where it lies, its ills gone, its strength in hit points, back in the party), the
  party taken to the Paws shelter and greeted; before Trinsic's gate is opened (flag 87),
  RestartGame: on the Jaguar the program begun again from its start, its GameDrive files shut
  first. On the PC `--die f` kills the avatar at frame f, `--flag n` sets a flag; on the Jaguar
  `-DENGINE_DIE_AT=t`, `-DENGINE_SET_FLAG=n`. On the PC `--party 1,3,4 --spawn type,n --combat`; on the
  Jaguar `-DENGINE_COMBAT_TEST=n` (Iolo, Shamino and Dupre, n skeletons, combat on).
  Measured (timing core, 4 skeletons against the four of them, the avatar walking into it): 25 to
  42 frames a second while they fight (55 after), the world's step (schedules, the party,
  combat, routes) at most 33 blanks in 64 frames; the rest is the areas drawn as the view moves
  and the bodies are put down, and the movers. The shapes' pool has 336 KB of 1484 KB left (256 KB
  needed), the statics 4.4 KB below the stack.

- **Eggs** (engine.c reads them, kinds.c hatches them). The regions' eggs (class 7) are kept
  with their record (kind, criteria, distance, repeat, chance, data) while their regions are
  about (384 at most, in the pool). A region read again leaves its eggs as they are: they were
  read again with it, all as not yet met and last in the table, so with four region slots an
  egg in the window was rolled again with the avatar standing by it, hatched or not, and which
  eggs hatched hung on what the slots happened to hold. The table is looked after before the
  eggs are stepped (`e_eggs_tidy`). It is kept in order of region: the eggs coming into the
  window in one tick are rolled in the table's order, which was that of the readings (after a
  long way one egg hatched with four region slots and its neighbour with five). And room is
  kept: within 160 of full, the eggs of regions no slot holds, with no chunk held and no egg in
  the window, are given up, to be read again with their region. Nothing gave an egg up but a
  jump or a load before, and the map has 2700 (75 the most in a region): a long way on foot or
  by ship filled the table, and the regions come to after had no eggs at all, no monsters,
  music, teleports or traps, till the next jump or load (`x-far`: the avatar flown round the
  map with no jump; 952 eggs were read with no room, now none). A region read with no room for
  all its eggs keeps none of them and is read again once there is room (`x-corner`: three dense
  regions read in one tick round a corner; one was left with 18 of its 66 for as long as it
  was about). As the original's: one coming into the window of chunks
  held rolls its chance and, it falling, is set; set, it hatches at once (criteria 0) or when the
  avatar (1, 2, 4) or one of the party (3, 5) comes within its distance; a repeating one is set
  again once all have gone away; leaving the window it is reset. Monster eggs make their
  monsters (one to the count, about the egg when more, where they can stand, the egg's
  alignment and work: Trinsic's horse, cat and dog, the wolves south of it, dragons and
  headless further west); usecode eggs run their function for the egg (event 3, as the
  original's), so the game's opening begins by itself, as the original's: a new game's avatar
  held (the original's AvatarDontMove: not drawn, the pad not taken, saved) while Petre and Iolo
  bark by the body, the red moongate rises beside it and the avatar steps out (0x6AA, 0x618),
  Iolo meets it ("A rather large, familiar man looks up and sees you."), the earthquake shakes
  the screen 18 game frames (`Earthquake`: a jolt of 8 lines and sound 60 each; NPCs stagger),
  and Finnigan comes over (the Talk schedule: within 3 cells, in sight, his conversation). On the
  PC `--opening` holds the avatar as a new game's (other runs start it free). Sound eggs play
  their sound; weather eggs bring their weather. Missile eggs (the dungeons' traps) fire their
  weapon's missile at the avatar or a way, again after their delay while it is near. Teleport
  eggs send the party to their destination (the path egg, frame 6, with the same number, in
  the egg's region or one of the eight round it: the teleporter maze about 600,1270 lies across
  two regions, and six of its pads did nothing while only the egg's own region and those east
  and south of it were looked through; `x-teleports` stands on each of the map's 31 such eggs)
  or to the place they give. Button eggs set off the
  eggs within their reach that wait for a button (criteria 7). Footpads (criteria 4, 5) count
  from the feet's two by two cells. Scripts hatch eggs (`H`) and teleport (`Q`). Monsters made
  and left far behind (64 cells) are gone, their places reused. A monster egg
  hatches only under a roof when the avatar is under one (and in the open when it is: the
  original's IsUnderMountain); one of an item puts it down where it fits (temporary, free to take;
  a field crackling). (Footpads, as the original's, are for those who step on them only.) What
  one stands in (CheckContactEffects, a tenth of the ticks): a lit campfire or a fire field burns
  (2-3, fire: none to those immune, twice to the vulnerable), caltrops hurt (1), a poison field
  (frame 6 on) poisons and a sleep field puts to sleep those not safe from it, dying down after. Stepping into one
  does it at once (TripContactItem: unless hurt by one since it was last looked at, the status's
  0x400). On the PC `--eggs` lists
  them with each picture.
- **The loading screen**: while the card's data is copied into the GameDrive's memory (about half
  a minute), the intro's title card (ENDSHAPE.FLX's forest and title, INTROPAL.DAT's palette 4)
  fades in with the bar on the grass, and fades out before the intro; read with the GameDrive's
  own calls before the engine is begun (the plain bar when its data is not there).
  Only the intro's own files (4 MB, about 20 seconds) are read under that bar: the shapes and the
  game's speech (9 MB) are read behind the intro and the menu, a 4K piece at a time where a title
  card stands still or a frame has blanks to spare, and what is left when the game starts under
  the bar again (`rom_pump`, `rom_finish`). In the emulator with the card's measured timing the
  intro starts at 25 s for 58 s; not yet run on the console. `-DENGINE_NO_BACKGROUND`: all of it
  at the start, as before.
- **The hand** (`core/inv.c`, `e_hand_`): the original's mouse on a pad. A held half a second
  brings a gauntlet up at the avatar's feet (a tap of A still uses what is ahead, as it is let
  go: within the avatar's reach, the cells it faces first, then aside, under it, behind); the pad moves it each blank (in the blank's interrupt, so as fast whatever a frame
  takes; a tap one pixel), a pixel a blank at first, then 1.5, 2.5, at most 4 from a second;
  within 40 pixels of the avatar's feet never over 1, and half a pixel for its first 0.3 s, so
  small things among many are picked. Its buttons are the original's mouse's (a double click two
  presses within 20 ticks, the original's 12 given more room for a pad): C the left button: a click looks (the name barked over the item or person, as its
  LookAtItem; a gump's item's name under the hand; on a gump's close button, the check mark the
  gumps now show at the original's places, the gump shut), a double click uses (its UseAtPointer:
  opens, uses, talks to a person within 3 levels; the avatar's or, in combat, a party member's
  paperdoll; doors), held and moved it drags from where it was pressed and puts down where it is
  let go (a pile asking how many: C its OK, A none); B the right button: held, the avatar walks
  toward the hand (its 8 ways; as fast as the original's arrow is long, GetArrowLength: within
  the box of half the view about the avatar a cell every other tick, beyond it one a tick, within
  10 pixels of the view's edge three every two ticks, but not in a fight), double-clicked it walks there by a route (doors opened on the
  way) till there or the pad moves it; a tap of A puts the hand away (what it carries put back);
  Option the paperdolls as before. The world goes on meanwhile, as under the original's mouse
  (with gumps open it waits, as before). By the original's
  rules (its WorldGump, ContainerGump and InventoryGump): fixed things, eggs, ships, people and
  monsters are not taken, nor what weighs nothing (TOO HEAVY), nor what the avatar cannot reach
  (CanAvatarReach: a cell within 3 it could stand on, the item in sight, a way there; the
  pointer's out-of-reach); put on a paperdoll it goes on that NPC (worn where it can be), in a
  gump into the container under the hand or the gump's own, on a party member into its pack,
  else onto what is under the hand or the ground there if it fits and is in reach; a refusal
  shows the original's pointer (TOO HEAVY, WON'T FIT, out of reach, the red X) with sound 76 and
  the item goes back. A counted one joins a pile of its kind (in a container, and on the ground
  dropped on one); part of a pile put anywhere but its own container asks how many with the
  original's slider (from all of them: left and right a step, up and down ten, the keypad typed;
  A takes it, B puts all back), the rest left where it was. An item put down in the world sets
  off the stepped-on eggs (criteria 6) within their distance there, else where it was taken
  from (TriggerEggsUnderItem). World items keep their quality (a pile's count, a key's lock) and
  their contents when taken and put down. Theft (the original's OkayToTake, ReportCrime,
  callGuards, the arrest): an item not free to take (a counted one without its quality's top
  bit, one of class 5 without its quality flags' bit 3; most loose in the world) put down in the
  world is a theft told, the first while the hand is open; put among what someone carries it is
  theirs now, and told (as an attack) only after a theft was (the original's, as it has it: so
  taken straight into the pack, nobody minds). Joining the party makes what one carries free to
  take, leaving takes it back; CreateNewObject's are; the usecode's flag 11 reads and sets it.
  Told, those about who see it (neutral, thinking, within 20 cells of the avatar or the item, in
  sight; asleep, a third woken) call out ("Stop that, or else!") and hound the avatar, or, for an
  attack (CallGuards; or they were fighting, or a hound's third), cry "Thieving scoundrel!",
  fight it, and call the guards: one to three (no more than the party and two in all) put 24 to
  32 cells off where they can walk to it in 100 steps, who walk up calling out and run the arrest
  (0x625, event 1: its bribe, its prison, or "To the Death!"); no way within 75 steps, or the walk blocked (a locked door), they loiter a while and try again. Seen by none, the usecode's (0x63a
  a theft: a party member scolds, or leaves; 0x633 an attack). AttackAvatar sets the guards
  about on it. Containers and bodies keep the original's own flag (its quality flags' bit 3:
  most in houses are not free to take, the party's packs are): in the world read from their
  region's file when asked, kept with the item once moved or put down; held, a bit each
  (saved, HOKY: older saves load with all free). World containers keep their quality (a
  locked chest's key: the key of quality 99 unlocks the chest at 871,951, its usecode's
  "Unlocked", one of 98 not). The avatar invisible, those who do not see the invisible see no crime of
  its (a voice from nowhere, ReportCrime's). On the PC `--invisible` (the avatar so), `--steal f[,dx,dy]` (the nearest item not free to take within reach
  taken and put dx, dy pixels off), `--crime f` (an attack reported), `--guards f` (the guards called straight); on the Jaguar `-DENGINE_CRIME_TEST`.
  On the PC
  `--hand "keys"` (m dx,dy, a, b, o, k, L R U D for the slider) tries it from the avatar's feet (`--put type` puts an item
  beside it first); on the Jaguar `-DENGINE_PUT_TEST=type` does.
- **The mouse** (`jaguar/main.c` `mouse_vbl`, `jaguar/sound_dsp.s`): an Atari ST mouse on the
  adapter sold on AtariAge, in port 2 (plugged in once the game runs: the GameDrive's menu reads
  it as a pad's presses). Its four lines are looked at by the DSP's sound interrupt every fourth
  time (4000 a second; they want over 1000), each axis's two a place on their four-step cycle
  and the steps counted only when they change: looked at every time and worked out every time,
  the interrupt left the music's synthesiser too little of the DSP on the console, and the songs
  broke up. The 68000 takes the counts each blank: the mouse moved, the hand opens at the
  avatar's feet and goes a pixel a step; its left button is the hand's C, its right its B. An
  Amiga mouse on the Amiga adapter would want up and down turned; on the ST adapter, its lines
  paired otherwise (libretro virtualjaguar's docs/jaguar-mouse-adapter-mapping.md): not done.
- **Barges** (`core/engine.c` `e_barge_`, `core/world.c` steering; the original's barge.c,
  SteerVehicle): ships, carts and carpets. Each barge's marker (961) is the south-east corner of
  its deck, its record its width, height and facing; they are kept as their regions are read,
  and saved (BARG). What stands on the deck at or above its level (of a class, solid or a barge
  part; the NPCs, world.c's) moves and turns with it (Barge_move, Barge_turn: a quarter or half
  turn about its middle, each piece turned, the seats, the NPCs' frames), if the strips it
  moves into are free (nothing solid from its level up; on water, water under them all, else no
  solid ground). While the party sails (the usecode's flags 10, 20, 26: the vehicle, the sailor,
  the barge; saved by place, SHIP), the pad steers instead of stepping, 4 cells a step, turning
  as the original's SteerVehicle does. GetBarge, OnBarge and flag 21 (free to land) are the
  original's. Movable items now cross regions' edges (kept: put in their new region as it is
  read), and a barge's moved pieces are drawn again at once in the ring's areas (not a whole
  area a frame). The sails used (the original's usecode: the deed asked for, LoadBarge) sit the
  party down: SitDown on a seat aboard puts the avatar in it and walks each of the party to the
  front of theirs (BoardBargeSchedule, a few tries if blocked), and the last to sit runs the
  barge's usecode (0x634), which swings the gangplanks up, sets the sails and the flags; used
  again, the sails furl and the flags clear. While sailing the avatar steers seated. Carts'
  wheels and horses' legs step as they go (BargeAnimationDue); a script stepping a barge's
  marker moves it (8 down, 9 up a level: the flying carpet's rising and landing, Barge_rise,
  Barge_descend, not into anything nor onto solid ground). Kept items keep the level they began
  at (in what was padding: older saves load). SetItemShape takes the item first, then the type
  (it took them the other way: it did nothing), and GetItemFrameRot is done.
  The ferry to Skara Brae runs on the original's usecode: the Ferryman paid (or, from the isle,
  asked to return) seats the party and his boat crosses the Misty Channel (SailFerry's script,
  StopBarge at the end); a horn blown on the far dock brings it over, the view centred on the
  ferry as it comes (Camera_setCenterOn) and back on the avatar when it stops.
  Kernel_getNumProcesses counts the scripts an item has posted, and FindNearby looks past the
  chunks kept, in the regions read in (the horn finds its twin across the water).
  On the PC `--sail f` sails the barge under the avatar (the walk steers), `--barge-step f,way`
  steps it as a script, `--use-type f,type` uses the nearest of a type, `--give type,quality`
  gives the avatar one (the Trinsic ship's deed: 797,14), `--answers a,b` (without `--talk`)
  picks those answers in what is used; on the Jaguar `-DENGINE_SAIL_TEST`
  (with `-DENGINE_START_AT=1142,2205`, the ship by Trinsic). The ferry: `u7engine U7/ 506 1620
  --from 506,1620 --avatar --flag 435 --give 644,10 --use-type 10,155 --answers pay,yes`; the
  horn: from 451,1621 `--use-type 10,888` (Jaguar: `-DENGINE_START_AT=451,1621
  -DENGINE_USE_TEST=888`).
- **Sprites** (`core/engine.c`, `e_sprite_`): the original's effects from `SPRITES.VGA` (its
  SpriteManager's playSprite; the usecode's SpriteEffect and ObjSpriteEffect): a sprite at a
  cell, moved dx, dy pixels and a frame on each game tick (about ten a second): once through its
  frames, till far off (a projectile), or for a count of ticks; frames from 32 turned. Each frame
  read in alone as it is wanted (only its bytes from the file), cut in bands when wide (the
  full-screen lightning) as the gumps are, into 24K; those with the translucent colours (smoke, a
  cloud's shadow) blended through `XFORM.TBL` over what is under them (on the Jaguar, the ring
  where the frame is empty). (The two full-screen one-frame pictures, 10 and 22, are the far view's
  frame and the map, drawn as they are by those; no script plays them, nor a banded frame turned:
  the original's scripts ask for sprites 3, 4, 7, 9, 12, 13, 16 and 17, frames 0-4.) On the PC `--sprite n[,dx,dy]`; on the Jaguar `-DENGINE_SPRITE_TEST=n`.
- **Animation** (`core/engine.c`). The original's palette cycling: six ranges of colours
  (224-254: the sea's glints, lava, fire's glow) each turned on a step every quarter second while
  the world runs (on the Jaguar only those 31 CLUT entries are set). And its animated shapes (TFA's
  animated bit, 66 types, none flat tiles; their kind from TFA.DAT's last 512 bytes): each area
  notes its animated statics as it is drawn; each animation tick (about ten a second) each steps
  its frame by its kind (0 and 14 by the tick; 1, 5, 6, 8 the hour, 9, 10, 11, 13 as the
  original's paintItem), and where what it shows changed just that part of the ring is drawn again
  (its cells' tiles, then the statics over it in order, clipped): banners wave, surf rolls, clocks
  keep the hour, without the ring ceasing to be a picture copied. An area notes sixteen each
  (`ANIMS`); one with more (a patch of fire or sleep fields: six areas of the map, 18 to 37 in
  each) notes none, and draws the part they are all in whenever one of them steps (`anim_many`).
- **Saving** (`core/save.c`). Pause on the Jaguar opens a menu: Save game, Load game, Continue.
  Save and Load open the list of the six slots, the latest saved first and marked so, each
  with the town its avatar is by (one of ten, within 160 cells) and its game's day and hour,
  an empty one said so; up and down pick, A does it (saving over a game: A again), B goes
  back. Each save and load leaves its slot in `U7/ENGINE/LAST.DAT`, with each slot's turn (the
  Jaguar has no clock: the order they were saved in), as the game going on (the original's `GAMEDAT`), and the main menu's Journey Onward loads it
  once the world is set up ("You must start a new game first." when none is saved). A game
  begun from the menu has no tour: the avatar stands till the pad moves it. A game is the engine's own file, `U7/ENGINE/SAVEn.DAT`
  (not the original's format; this machine's byte order): the clock, the NPCs (spawned monsters
  too), the usecode's flags and party, every held item (what NPCs carry, what the world's
  containers hold), and the world items changed (doors, bodies, items moved, put down, taken).
  Each part is a section with its record size and count; a load goes through the whole file
  first and changes nothing unless all of it fits this build, then reads it into place, begins
  the NPCs again where they were (each takes up its schedule for the hour), sets the party
  following, and gives up what it had read of the world (regions, chunks, the ring) so that is
  read again with the changed items. Save, load and save again makes the same file. A section
  added since a save was written, in among the later parts (past the first four), is read as
  none wherever it falls: the food section (FOOD, Dec 1) went in the middle of them, and from
  then every save written before it was refused, Journey Onward saying none was saved. A save
  of the format before ("U7E4", before Nov 29's moved items kept their quality) is still
  refused: it has no quality for the items it moved, a key's lock among them. On the
  Jaguar a save is about 14 KB and a load takes about a second (the areas in view drawn again).
  On the PC `--save n` at the end, `--load n` at the start, `--save-at f`/`--load-at f` (slot 9)
  mid-walk. (`-DENGINE_FAULTS` on the Jaguar logs a 68000 fault's frame, or a GPU not done in
  two seconds.)

## The original's faults

The Ultima Codex keeps a list of the game's known faults (its wiki's "Bugs" page, Ultima VII).
What is done about each here, as the Nitpicker's Delight patch (from sirjohn.de) and
Exult do where they do. The scripts and tables on the card stay the original's: a mend is
made as a function is read in (`mend` in `core/usecode.c`), each tried against what stands
there first. `engine/play/x-mends.play` checks each one marked (checked); every check of a
mend there fails without it.

Mended:

- **Tseramed and an avatar named Avatar** (checked). He offers the answer "Avatar" beside the
  avatar's name; for an avatar of that name they are one answer, the name can never be told
  and he cannot be asked to join. For such an avatar only, his answer is "I'm the Avatar", as
  the patch has it.
- **Rankin and the cube** (checked). His script has two answers "liqueur"; the second, after
  "she died", was always taken for the first, so he never came to what follows. It is "vial
  of liqueur", as the patch has it.
- **Iskander, Eiko and Amanda** (checked). Telling of Kalideth, Iskander sets a value he never
  reads where the flag the sisters wait for (0x2dc) was meant: he sets the flag, the patch's
  one changed instruction.
- **The potion poured away** (checked). The companion says "Those are expensive, <Gender>!":
  the word is milord or milady, which the script fetches just before and never puts in.
- **The jug** Lady Jehanne and Betra sell (checked at Lady Jehanne's). Their tables have 6 for
  its type and no frame: the bottle's (616) frame 6, the jug, was meant. The original gives a
  thing of a ground tile's type that can never be put down. Here the jug is given.
- **A dead companion's things** (checked). The original can lose what is in the body when he
  is raised, weapons mostly. Here all he carried goes into his body when he dies, and back on
  him when he is raised; a thing with no place on him then (more put in the body since than
  he can hold) is laid where the body lay.

- **The carpet over the Isle of the Avatar** (the rule checked, not that flight). Flown over,
  the mountains shut a door in the dungeon under them for good: the original lets one far
  above hatch an egg. An avatar aboard a barge hatches an egg by nearness only at its level
  or one above or below (a missile egg four; music, sounds and speech at any), which is
  Exult's rule; a ship's deck is at level 1, so this is the carpet in the air. On foot the
  original's rule stands (with Exult's everywhere, the Dark Tower's hall fills otherwise).

- **Fishing** (`x-fish`, 3 checks). The fish (509) have no height in the original's table
  and never hatch, so the rod catches nothing. They are one level high here, as the patch
  makes them (set as TFA.DAT is read), and they swim (below): with fish about, the rod
  catches one in ten tries for each.

Five of the engine's own, found on the way:

- **Nothing could be put on water**, so no fish, and no sea serpents or tentacles either.
  MONSTERS.DAT's creatures that swim and do not walk (those three) now stand and step only
  at the water's level, where all under them is water and nothing solid is in it, as
  Exult's; nothing else can stand on water, as before. Not played against: a sea serpent
  met under sail.

- **The flying carpet never took off** (`x-carpet`, 8 checks). Its script asks for all things
  within two cells of the rider to tell a carpet from a cart or a ship, and FindNearby for
  any type gave only the people: every barge was taken for a ship. It gives the things that
  can be moved too now (not eggs, a barge's marker nor what TFA calls transparent; with the
  mask's 4 or 8, people only), as Exult's. Carts were taken for ships the same way; a
  drawbridge's script asks the same of what is on it.
- And then its rising asks whether the whole party is aboard (OnBarge), which looked the
  avatar up by his number, 0, and never found him. A barge rises no higher than level 10
  (Exult's ceiling: the script asks for 15 levels up).

- A dead NPC's backpack never went into its body (a pack is as big as a body, and the room
  was counted): what a dead companion carried in it could not be got at till he was raised.
- The books' script holds 47 KB of text and a text's place in it was read as a signed number:
  every book from the 58th on (and seven scrolls of another script, the golems' books among
  them) showed rubbish (checked).

Not here, by how the engine is made (read in the code, not played):

- **Jaana no longer healing**, and **the murder site in Minoc cleaned up at once**: both come
  of the original's timers counting by the day of the week. Here a script's timer is the
  game's hours since it began, as Exult's.
- **Keys vanishing**: the floppy version's; the card's data is the CD version's.
- **The golems' ritual scroll read after the Test of Love is left** (checked: read in the
  field by the carpet): the original fell over; here it shows its text.
- **The red frame round the screen after a torch is lit**: a fault of the original's drawing,
  none of which is here. Not looked for.

- **The buckets without end** at a well when the avatar can carry no more: not the script's.
  The well's script fills the bucket held by turning it to its full frame (a script on it, `70
  1`), and makes no bucket; the second one was the original's, the full bucket over the weight
  it could carry. Here a held item's frame is turned and nothing more: filled with the avatar
  at its limit, the one bucket is full and none is left by the well (`x-mends`' last check).

- **Cador**, killed in a bar fight, still lynching Lap-Lem: not the script's either. Yvella,
  told where Catherine goes at noon, asks whether Cador (NPC 203) is dead; dead, she says "If
  only her father were here today" and nothing more; alive, she sends the gargoyle Catherine
  visits away (NPC 214, For-Lem, out of the world). The original's death in a fight did not
  always mark the NPC dead as that question reads it; here every death does. `x-mends` kills
  Cador, tells Yvella, and finds For-Lem still in Vesper (with Cador alive he is gone).

Not mended yet:

- **Things vanishing when the game runs short of memory** is the original's own table. This
  engine's tables are of fixed sizes; one full, a thing is not made (a purchase refused, a
  monster not hatched). Not tried at its limits.

The faults of the German and French versions are not this data's.

## On the TT and the Falcon (TOS)

`tos/main.c` runs the same game (`core/`, the loop in `core/play.c`) on a TT030 or a Falcon030:
`U7TOS.PRG` (`cmake --build build --target u7tos`) in the `U7` folder that `u7jaginstall --tos`
makes (answering yes to "Also for an Atari TT or Falcon?"), which holds what it reads (`STATIC/`,
`GAMEDAT/`, `ENGINE/`; or the folder given as its argument), copied to the Atari's drive. The
engine draws chunky frames as on the Jaguar; each shown is turned into the 8 bitplanes of TT
low or the Falcon's 8-bit mode by 0.3.0's `platform/atari/c2p.S`, only the 16-pixel groups that
changed. Blanks are 60 a second from the 200 Hz timer, whatever the monitor. Alt-X leaves. Built
`-msoft-float`, so a Falcon without an FPU runs it.

Controls: the mouse and keyboard, as the original's on the PC (`ENGINE_DESKTOP`, built only for
TOS; `core/play.c` keeps the Jaguar's pad as it was):

| | |
|---|---|
| Pointer | always shown: in the game the hand, everywhere else the pointer |
| Left button | click: look; double-click: use (talk to someone, open a door or a bag); held and moved: drag an item; on a conversation's answer, the menus, the spellbook: pick it |
| Right button | held: walk toward the pointer (faster further off); double-click: walk there by a route; in a menu or the spellbook: back |
| Cursor keys, keypad 8 4 6 2 | walk |
| I | the avatar's paperdoll (again: the next party member's) |
| Z | the avatar's stats |
| C | combat on or off |
| S | the save menu (save, load, continue) |
| Esc | shut the top gump, the spellbook, a menu, the map; in the intro, end it |
| Return, Space | on, in a conversation; the how-many slider's OK |
| Digits, Backspace | a number asked for; on the new-character screen, the name is typed |

The keys are read through TOS's own key tables (`Keytbl`), so the language's layout and Shift
work; a key struck and let go between two blanks still counts.

A Jaguar pad in a Falcon's enhanced joystick port A: the Falcon plays by whichever was used
last, as the Jaguar's hand comes out when its mouse moves. A press of the pad's and it is the
Jaguar's own controls (the pad's matrix read each blank as the Jaguar reads its port: `$FF9202`'s
row selects and keys, `$FF9200`'s buttons), the keyboard then as the pad (cursor keys or keypad 8
4 6 2, Space/Return A, Esc/Undo B, Tab C, Help/O Option, P Pause, the digits the keypad's); the
mouse moved or clicked and it is the mouse's again. `controls pad` or `controls mouse` in
`U7TOS.INF` keeps to the one. The TT has no such port, so there it is always the mouse.

Sound: DMA sound, 8-bit mono (TT 12517 Hz, Falcon 12292), mixed in the vertical blank a little
ahead of where the DMA reads: the four channels of sounds and speech as on the Jaguar (volumes
gliding a step a blank, loops, a stopped sound faded), and the music. The synth would take all
of a 68030 (the menu's song: a second of it 1.0 s on the TT, 1.3 s on a 32 MHz Falcon), so the
songs are played as recorded: `ENGINE/MUSIC.PCM` (`u7jaginstall --tos`, `tools/musicpcm.c`: each
of MUSIC.FLX's songs played by `core/opl.c`, 8-bit at 12517 Hz, each scaled to its own loudest;
some 46 MB), read from the card into a 5-second buffer and mixed. Which song and from where
(its start or its loop) the engine says with `eb_music_track`, at the place in its ring where
that song's writes begin; the backend follows the writes at the music's pace for that, the
ring's place and the song's end. The mix is 4 times the Jaguar's level (8 bits, not 16) through
a soft limiter. A walk with sound: TT 25-29 fps, Falcon 32 MHz 18.5.

The mix's last pass takes the music with it, its place a 16.16 count that wraps with the 64 KB
buffer, and writes the ring four samples to a long (the ring's place kept a multiple of 4).
With no sound playing, only music, each output byte is its music sample's through a 256-entry
table (the song's level and the limiter together, made when a song starts or the level
changes). On the Falcon's walk under Hatari the mixer went from 10.8% of the 68030's time to
about 2%. Checked against the old loops on random input (levels, rates, buffers not yet read).

Saved games are the Jaguar's own files, in the card folder's `ENGINE/` (`SAVEn.DAT`, `LAST.DAT`
for Journey Onward), so a card's saves go between the two.

Beginning again (the game's "restart", after a death): `U7TOS.PRG` run as you run it is only a
launcher; it starts itself again as the game (`-c`), and when the game ends asking to begin
again, starts it once more (`-r`): all the game's memory goes back to TOS between the two, and
the launcher keeps about 1 MB. If the program has been renamed and the desktop does not give its
name, it looks for `U7TOS.PRG` in the current folder.

Memory: the engine's store is 3 MB (the Jaguar's is 1.4 MB), less when there is less (kept at
least 1.25 MB, and 512 KB free for the sound's buffers and the files); the shapes' pool shrinks
with it, so more is read from the disk. A 4 MB Falcon has no room for the launcher's copy as well:
the game runs in the one copy (store 1.9 MB, shapes' pool 742 KB; a walk in Trinsic at 32 MHz
played under Hatari), and beginning again goes back to the desktop, to start it again from there.
Too little memory, or no data found: it says so and waits for a key.

Settings: `U7TOS.INF` beside the program (in the folder it is started from; the installer
writes one), each a word and its value, a line starting `#` a note. Music by MIDI: `music mt32` (a Roland MT-32, CM-32L or compatible) or `music gm` (a General MIDI synth), the
songs go out of the MIDI port instead of the recorded ones (`music adlib`, the default). They
are the original's MT-32 songs as its MT-32 driver sent them (`ENGINE/MIDI.FLX`, `u7jaginstall
--tos`: `tools/musdro.cpp --mt32`, upstream's song player and MT-32 driver linked as they are),
with its timbres and patches; for General MIDI, translated by 0.3.0's `platform/common/gm.c`.
The bytes go out from a queue that the MIDI port's transmit interrupt empties, through TOS's MIDI
system vector, with 40 ms after each MT-32 memory write for the first MT-32s. An MT-32 takes
some 6 s over the intro's timbres, which go out before the intro begins (the screen black), as
the original sends them; the game's own go out as its first song starts. The songs keep their own
time and loops (the MT-32 arrangements are not the AdLib ones); the sound effects and speech stay
on DMA sound. `scanlines on` (a TT): each of the frame's lines shown once with a black line under it,
like a CRT's scanlines, instead of twice, half the screen to write (`scanlines off`, the default).

The screen follows the view up and down: each of the two screens is a strip of rows in ST RAM
taller than the view (200 rows more each way, fewer when ST RAM is short), the frame converted
into it at the row the view has reached and the screen's start moved there, so a step north or
south converts only the rows newly in view (the 16-pixel groups that differ from the strip's
chunky shadow) and not the whole view. The rows shown around the view (the TT's 480 lines and a
Falcon's VGA 240 against the view's 200, and an earthquake's jolt) are cleared as they come into
that band; at a strip's end the view goes back to its middle and is converted whole. A step east
or west still converts the whole view (the TT has no fine scroll, and a step is 8 pixels, half a
group). Under Hatari's TT the conversion went from 9.0 to 5.9 ms a frame on the walk in Trinsic,
on the Falcon (VGA) from 32.4 to 29.5. `-DENGINE_TOS_SCRCHK` builds a check that reads every 8th
screen back and compares it with the frame and the bands with 0.

Frames kept: most frames show the view where it was the last time that frame (one of three)
was drawn (between the avatar's steps, standing, talking: 64% of a walk's frames on the
Falcon, 82% on the TT). Such a frame still holds the ring's view under what was drawn over it
then, so only that is copied from the ring again, not the whole 64 KB: what the backend's
calls wrote in it (a span a row) and what the core wrote itself (`e_note_drawn`, `e_drawn_rects`:
the rectangles it notes for the Jaguar's layers, noted now with the ring copied too). It holds
while nothing in the ring under that view was written (the backend's calls into the ring, and
the core's own writes, `e_ring_changed`); a frame drawn in any other way, or shown without the
view (a menu, the intro), is copied whole the next time. Under Hatari, the same stretch of the
walk: TT 141.2 to 116.4 s, Falcon (VGA) 101.1 to 88.6. `keep off` in `U7TOS.INF` copies the
whole view each frame. The check build (`ENGINE_TOS_SCRCHK`) also copies the whole view at each
kept frame and compares (`KEEPCHK`): none differed in 2304 kept frames of the walk on the TT, nor in
1152 of a session from a save in Britain (the paperdoll, the Pause menu, walking, combat); with
the ring's writes ignored, 749 of 1664 did, and with the sprites' rectangles not noted, 328.

The Hades (the MiSTer's Hades060 core): no TT or Falcon video but an ET4000 that NVDI drives in
256 colours, and no DMA sound. Found by a `hade` cookie or `video et4000` in `U7TOS.INF`, the
frame is written straight to the card where it changed, doubled when the mode has room for 640 by
400 (NVDI's 1024 by 768: `screen ff000000 1024 768 1024` in `U7TOS.INF`, else taken from Line-A
and Logbase, else that), its colours through the VGA DAC, silent. Its TOS (TOS 55) counts no
vertical blanks, so there the blank's work (the input) runs from the 200 Hz clock in the input and
idle calls. The walk in Trinsic (the auto-walk timing build, U7WALK.PRG) ran at 6-17 frames a
second there, median 8; copying the view out of the ring took 1.2-2.7 blanks a frame.

Not yet: on a Falcon the synth on its DSP.

Measured under Hatari 2.6.1, cycle exact (2026-12-09), a walk in Trinsic (`-DENGINE_NO_FRONT
-DENGINE_TOS_AUTO_A=300`: A through the opening's talk, then a square walked 300 blanks a side;
frames 1088-2752), before the sound:

| machine | this engine | 0.3.0 (Trinsic, its own measure) |
|---|---|---|
| TT, 32 MHz, TT-RAM | 25.7 fps (slowest 64 frames 11.6) | 7 |
| Falcon, 32 MHz, ST RAM | 21.7 (12.6) | 6.8 |
| Falcon, 16 MHz (stock) | 7.8 (4.9) | |
| Falcon, 50 MHz with fast RAM (the falcon-50mhz Hatari fork, bus wait 4: a guess) | 35.6 (9.2) | |

From a real disk the map cost far more than those figures show (Hatari's GEMDOS drive is a folder of
the PC's, its seeks free): on MiSTer's Falcon core a third of a walk's time went on reading
chunks, 0.65 s an area, GEMDOS walking `CHUNKS.DAT`'s clusters from its start at every seek. The two
map files are now read in 8 KB pages, kept in whatever memory is over (`map_cache_init`; 3.9 MB is
left free, for the intro): about 4 MB of them on a 14 MB Falcon, both files whole on a TT with TT-RAM. In Hatari from an IDE
disk image, HDDRIVER and TOS 4.04, an area's chunks went from 11.8 blanks to 0.6 and the longest frame
after the start from 67 blanks to 19. Time anything that reads files from a disk image, not a folder.

## Layout

- `core/` — portable C: the data files, the order, the layer, the movers; `shapes.c`, the
  shape conversion, on its own so the dataset tool can use it; `world.c`, the clock and the
  NPCs on their schedules; `route.c`, their routes. It needs files
  (plat.h's `plat_file_*` names), a clock, and three drawing calls (`eb_copy`, `eb_tiles`,
  `eb_shape`) into 8-bit surfaces.
- `host/` — the PC: draws views to PPM pictures (`u7engine <dir>/ <x> <y> [--walk dx dy n]
  [--movers n] [--out p] [--every k] [--sheet shape] [--layers] [--avatar [--path
  "dx,dy,n;..."] [--time m] [--from x,y,z] [--route x,y,z] [--npcs] [--wav file]]`):
  `--avatar` walks the avatar as the Jaguar does; `--npcs` lists the NPCs in view with each
  picture (place, frame); `--wav` writes the sounds as the Jaguar mixes them. Build: `cmake --build build-host
  --target u7engine`.
- `tools/jagdata.c` — `u7jagdata <data dir> <out dir>` (the data dir holding `STATIC/`) writes
  the dataset, in the Jaguar's byte order: `SHAPES.FLX` (7.1 MB), SHAPES.VGA with every object
  shape converted, checked by turning it back; `CHUNKS.DAT` (10.8 MB), each of the 36,864
  world chunks' fixed objects as the engine makes them; a new game's `NPC.DAT` and
  `U7IREGxx`, as `INITGAME.DAT` holds them; and `USECODE.IDX`, where each of USECODE's 1012
  functions starts (`engine.h`, `E_USECODE_TITLE`: the engine walked the file to find them, a
  seek and a read for each, five seconds of the game's start on the Jaguar; it still does when
  the list is not there or is not of that USECODE: its length, every place within the file,
  the first, the middle and the last function where the list says, and the last the file's
  last; the check build compares the whole list with the file walked. A function's own number
  is looked at where it is read in too (`body_of`): one not where the list says, and the file
  is walked after all, once. Before that a list with one wrong place was believed and what lay
  there run as the function. A folder without `STATIC/USECODE` gets no list). For those the tool runs the engine's own
  core, shown `STATIC/` alone. Build: `cmake --build build-host --target u7jagdata`. The files go
  on the card in `U7/ENGINE/`; the PC engine reads them too (`<dir>/ENGINE/`), turning them
  round. Without them the engine makes it all from the original's files, as before.
  The sounds: `tools/mksfx.sh <u7sfxdro> <adlconvert> <STATIC dir> <out SFX.FLX>` (build
  `u7sfxdro` with `cmake --build build-host --target u7sfxdro`); `SFX.FLX` goes in
  `U7/ENGINE/` too. Without it the engine is silent.
- `tools/save2engine.py <GAMEnn.U7 or GAMEDAT> <STATIC> <out GAMEDAT>` — a saved game of the
  original (DOS, or u7host's) for the engine: put the folder it writes on the card as `U7/GAMEDAT`
  and the engine plays on from it. The save's files hold the regions' items, flags, party and
  clocks; its NPCs are in raw buffers (`U7NBUF.DAT`, `U7IBUF.DAT`), so u7host loads the save and
  writes them as an `NPC.DAT` by the game's own `SaveNpcs` (the script step `npcs`). A GAMEDAT
  holding an `NPC.DAT` (a new game's never does) is taken as a played game: its `NPC.DAT` and
  `U7IREGxx` before `ENGINE/`'s, and its flags (`FLAGINIT`), party (`PARTY`, by the members' item
  references), usecode timers (`GAMETIMA-L`), clock (`GAMETIMM`) and the avatar's hold
  (`U7_OSTIA.DAT`). On the PC, `--time` still sets the clock.
- `tools/compare-original.py <bg-start> <engine data> <out> [--npcs n | --spots file] [--hour h]`
  — the engine against the original: u7host (the original's code) teleported by its debug menu
  to each spot, at the hour given (noon), and u7engine at the same spot and hour, side by side,
  with the spots sorted by pixels differing. `--npcs n` takes n NPCs' homes spread over the map.
  Both start from the same game: u7host writes its NPCs at the hour (`npcs`) and the engine
  imports them with the save's files (above), and stands as long as u7host plays (140 frames).
  Weather eggs roll their chances apart, and u7host teleports the party with the avatar. Found so far: occlusion and the dungeon's black (above) missing, and a pair of shapes
  at one level the area sort left unordered (a castle wall showing through the floor above it).
- `tools/save2jag.py <the PC build's SAVEn.DAT> <out>` (`--to-pc` the other way) — the engine's
  saved games between the PC and the Jaguar: each field's bytes turned about (the records are
  laid out the same by both compilers; `--check <a build with debug info>` has gdb say so). So
  the play-through's saved games go on the card (`U7/ENGINE/SAVEn.DAT`, n 1-6, for the menu's
  Load; `LAST.DAT`, a byte, n, for Journey Onward), and a stage is seen on the Jaguar: a test
  build `-DENGINE_NO_FRONT -DENGINE_NO_TOUR -DENGINE_JOURNEY` goes on from LAST.DAT's without
  the menu. Each of the play-through's 16 saved games, loaded so in the emulator, shows the
  place the PC build shows (no hazards; the people a little apart, and lightning where the
  save has a storm).
- `tools/play-through.sh <engine data> <work> [first [last]]` — the game played through by the
  PC build, a stage at a time (`engine/play/NN-*.play`; stage 1 a new game, each next one the
  game the one before saved). A stage is steps for `u7engine --avatar --play file`, one a line,
  each run when the one before is over (a conversation ended, a walk there):
  `say text`; `goto x y z` (the party put there, the nearest cell that can be stood on);
  `walk x y z` (there on a route, as a player walks: the eggs on the way hatch, stairs climbed);
  `wait ticks`; `talk npc [answers]` (gone to if it is far, then its conversation);
  `answers a,b,..` (for what the next step starts); `use type [answers]` (the nearest of the
  type double-clicked); `useheld type [quality [frame]]` (the party's); `put type frame x y z
  [quality]` (an item put in the world); `slay type` (the nearest of the type killed: a fight
  not played); `seed n` (the game's chances from that seed, before a step with a roll in it:
  the Orb's gate throws the party back 1 time in 3 while the Sphere stands); `target type`, `target npc n` or `target at dx dy`
  (what the next thing used is pointed at; at: the ground dx, dy cells from the avatar; an item where the picture shows it, so one out of
  sight fails); `uc function item event`; `take type` (the nearest taken up), `take type from`
  (out of the nearest container of type from; type 0: all in it); `give type quality [count]`;
  `join npc`; `hour h`; `flag n v`; `number value text` (a number asked for after text is said:
  the manual's questions); `save slot`, `load slot`; `shot name` (a picture); and the checks,
  each a PASS or FAIL line: `expect flag v text`, `count type least text` (the party's),
  `there type n text` (n of the type within 12 cells; 0: none), `at x y reach text` (the avatar
  within reach cells of x, y). `near [reach]`, `find type
  [reach]`, `eggs [reach]` and `levels` list what is about, for writing a stage.
  `raise` (the party's dead raised as a healer's script does it: a PASS when all the last
  slain carried was in its body and is on it again), `named text` (the avatar's name), `heard
  text` (a PASS when that was said or read since the last step but waits and checks).
  A `goto` into a place the game only reaches by its own teleports can hatch what the
  original keeps there: at about 520,1032 an egg's script (0x63E) brings Lord British and
  casts Armageddon, whatever the game's state.
  In a conversation the answers given are taken when they are offered, in their order; else the
  first one not yet picked ("bye" and "leave" last), so each conversation is asked everything.
  An answer given and never offered is a FAIL. Stages so far: Trinsic (the opening, the stables
  and the key, Spark, Johnson, Gilberto, Christopher's chest, the report to Finnigan and the
  manual's questions, the password at the north gate), Britain (Lord British; Batlin, the
  Fellowship's test and the box for Elynor), Minoc (the box delivered, the people about the
  murders, Batlin's next task), the Orb of the Moons (a gate to Britain's), Yew (Taylor; the Emps given honey, which is
  given the party, the bee cave not played; Trellek's wish to go, Saralek, Salamon's contract
  signed by Ben the logger, the whistle; the wisp called at the old fortress, its trade), New Magincia (Alagner's task), Skara Brae (the ferry not played; the Seance, cast by its function; Trent's music box played
  to Rowena, her ring; an iron bar; Trent makes the cage; Mordra's plan; Caine's formula and the
  potion at his apparatus, its three bottles put there by the script; the cage lowered into the
  Well of Souls, put on the liche asleep on the altar at midnight, the potion poured: the liche
  destroyed; Caine's answer), the notebook (Alagner's key, his storeroom's doors unlocked, the
  notebook taken, the way up through the workshop not played; the wisp reads it and gives the
  Time Lord's message), the Time Lord (the Orb thrown north-west to the Shrine of Spirituality;
  his mission), the Tetrahedron (Penumbra, her waking not played, shielded by blackrock the
  script puts at her pedestals; Draxinusom; the Ethereal Ring taken from the Sultan's vault on
  Spektran, its guards not played; Penumbra enchants it; the generator in Deceit gone to, its
  guardian killed by the script, the generator destroyed and its prism taken), the Sphere
  (the hourglass bought in Paws, enchanted by Nicodemus; the generator in Despise gone to;
  the Time Lord through the hourglass), the Cube (caddellite taken in Ambrosia, Zorn's helmets;
  the generator gone to), Rudyom's wand in Cove, and the Black Gate (gone to; Batlin's speech;
  the fight, by the avatar, Iolo, Spark, Shamino and Dupre, the last two joined by the script
  and all five made as strong as a party late in the game; Hook's death sends Batlin away;
  the three prisms set on their pedestals, the field gone; the wand on the gate: EndGame,
  won). 98 checks, all passing from a new game. The sweep
  from the last save: 2787 answers, all conversations end. `tools/play-sweep.sh <work> [slot]` talks to every
  NPC with a conversation from a stage's save and asks everything (250 of them, 2734 answers
  picked: all end, no usecode call missing). On the Jaguar the same opening, a new game
  without the menu (`-DENGINE_NO_FRONT -DENGINE_NO_TOUR`; without the second the avatar walks
  the tour) in the emulator with A pressed through Iolo's and Finnigan's conversations, ends
  where the PC build's stage 1 and the original do (the avatar in the street by the east gate,
  Iolo beside it). Found by it: a portcullis raised only one
  level of its four (SetLift made a new item of it, and the script raising it lost it; now
  `e_thing_lift`, the same item); the Orb of the Moons' gate took nobody anywhere (the
  function run after the walk into it, PathRunUsecode's, was given the gate as the item made,
  no longer that once put in the world: now the world's); the Emps' whistle called no wisp
  (FindNearbyAvatar, 0x30, found items of a type, not NPCs of it); a teleport egg on the
  Dark Tower's upper floor threw out whoever came into the hall below (the original's
  Item_isAvatarNear: a teleport egg only for an avatar at its level); the Orb's gate led to
  Britain's whichever way it was thrown (SetQuality reached only held items; the gate, put in
  the world, kept quality 0: now `e_thing_set_quality`); the Tetrahedron could not be destroyed with its
  guardian dead (FindNearby found dead NPCs of a type; the original's are gone from the world);
  the field about the Black Gate stayed with the three prisms on their pedestals (an item
  taken up and put in the world in a run was no longer found by its number after: now it is,
  wherever the usecode looks an item up); an egg that hatches once hatched again whenever
  its region was read again (the Guardian's line in the Sultan's vault four times for the
  original's two): such an egg hatched is now gone for good, as the original takes it out of
  the world, and saved so (EGGO; room for 352: the game has 310); Batlin was killed with the rest at the Black Gate
  (the original's KillNpc: Hook's death has the avatar run 0x1fa, Batlin's farewell, and he is
  gone).
- `jaguar/` — the Jaguar: GameDrive files, a triple-buffered 8-bit bitmap object, the blitter,
  the GPU. Build: `cmake --build <jaguar build> --target u7engine_jag`, which gives `U7ENGINE.rom`.
  It uses the same card as the game (`U7/STATIC`, `U7/GAMEDAT`) and `U7/ENGINE`. It starts a new
  game's world at Trinsic at 6:00: the avatar and the NPCs of `ENGINE/NPC.DAT` (the 31 nearest
  it), and the new game's movable items (`ENGINE/U7IREGxx`, before `GAMEDAT/`'s). The pad walks the
  avatar, 7.5 cells a second, the view on it; a roof over it is lifted (below). It walks as the
  original's avatar does (below, walking); walking into a shut door opens it, and A opens or
  shuts the door ahead. Untouched, it walks into the stables and out.
  (`-DENGINE_TOUR`, a tour of Britain with 12 walkers, gave the measurements below; it went when the
  game's loop moved to `core/play.c`, shared with the TT and Falcon.)
  Every 64 frames the frame rate and timings go to `GD_DebugString` (in blanks, timed by the
  vertical count to a half-line); built with `-DENGINE_PROFILE` (or `JAG_PROF_FRAMES`), once a
  profile of 900 samples to `U7/PCPROF.BIN` (`tools/jag-profile.py`): its 116K buffer is the
  store's else (the program's statics must end below the stack's 64K). The samples are taken by Tom's timer at 37 Hz, apart from the frames:
  taken at the blanks, they fell where the frame loop always is then, and misled.

## Measured (2026-11-26, timing core, `-DENGINE_TOUR`: Britain, 12 walkers)

The walk at Trinsic (into the stables and out, about 10 NPCs in view) runs at 29-58 frames a
second, the worst frame 3-13 blanks. (It was 41-59 and 4-6 before the movable items were read
right, and 32-58 and 2-10 before the items after an egg were: many were lost, and the areas
hold more now.) At 21:00 (`-DSTART_MINUTES=1259`), when NPCs near the avatar set off for their
evening places, the first 64 frames are 16 a second, the worst 26 blanks; then as at 6:00. A route costs the 68000 about 0.4 ms a step tried: planning to
every sixth cell near Trinsic's gate (`-DENGINE_ROUTE_BENCH`), 4.7 blanks a route, the most 20.

Frames a second, averaged over 64 frames; the view scrolls a cell every frame (60 cells a second,
many times walking pace) or every fourth frame (15 cells a second):

| Version | 60 cells/s | 15 cells/s |
|---|---|---|
| Straight port of the game (for comparison) | 0.4-0.6 | |
| Every object drawn every frame by the GPU | 5-8 | |
| Whole static layer redrawn at each chunk crossing | 13-31 | |
| Ring of areas drawn ahead of the view | 18-31 | 23-28 with the walkers in view, 44-51 without |
| Shapes converted as read, drawn from a list | 17-21 | 24-30 with the walkers in view, 38-40 without |
| Shapes converted on the PC, read as they are | 23-35 | 25-34 with the walkers in view, 43-53 without |
| Three frames, so the 68000 does not wait for a blank | 25-39 | 35-44 with the walkers in view, 49-56 without |
| Chunks' fixed objects from the PC, area order without calls | 28-46 | 33-43 with the walkers in view, 44-56 without |
| Statics near a mover kept, footprints in the records | 29-49 | 40-50 with the walkers in view, 45-57 without |
| The movers' pictures, order and list on the GPU | 29-49 | 47-53 with the walkers in view, 45-57 without |
| All the movable items read (many were lost before) | 27-47 | 40-59 |

There is no stall at the crossings any more. The converted shapes draw faster (a walker's frame,
200 times: 6 blanks against 9 the original's way, flipped 9 against 11). Converted as read, they
cost the GPU about 0.45 blanks per 10 KB of shape while the 68000 waits, more than the faster
drawing saved; converted on the PC, building the areas ahead costs about half what it did (37-96
blanks per 64 frames against 92-146), and the shape cache gets back the 49 KB the conversion
needed. What is left of a walker's cost is one main-RAM access for each pixel read and one for
each written.

Reading shapes now costs almost nothing (0-7 blanks in 64 frames). What is left is the 68000's
work, and the 68000 is slow: on the timing core it runs at about 70% of its 13.3 MHz (main RAM's
waits; `-DENGINE_BENCH_CPU` measures it), and a line of C that tests two objects is some 300
cycles. Reading a chunk cost about a blank: its 256 cells looked through, and a rectangle and
bins worked out for each object. From the dataset it is a read, and the chunks' share of the
areas' work fell from 28 to 8 blanks in 64 frames at 60 cells a second; the worst frame from 7-12
blanks to 6-8. An area's order still compares every pair of its objects that overlap, and most of
them do (the pictures of one area lie close): 10-25 blanks in 64 frames at 60 cells a second.
Copying the ring to the frame is 0.2 blanks a frame, the blitter's own speed. Not copying, the
object processor showing the ring itself under a layer for the movers (`-DENGINE_LAYERS`; the
PC's `--layers` puts the picture together the same way, and it is the same), saves that, but
the 68000 then runs the movers about 20% slower, and with walkers in view the frames come out
slower (33-39 against 40-45 a second): the object processor reads up to five bitmaps a line and
comes before the 68000. Real hardware may differ; it is kept as a switch.

A mover's fronts were worked out anew at each step it took, finding the statics near it in up
to nine chunks; and whenever any chunk was read, for every mover. Now the statics near it are
kept, each chunk slot counts the chunks it is given, and a chunk's box round all its pictures
lets a search pass over the chunks that do not reach. The fronts fell from 27 to 4-12 blanks in
64 frames at 15 cells a second; 6 of them were my own clock, read for every mover. What was left
of the movers was spread thin over every statement run for each mover each frame; on the GPU
the 68000's share fell from 58 to 22 blanks in 64 frames.

A larger ring (4 by 4, 5 by 4: `-DRING_AX= -DRING_AY= -DCHUNK_SLOTS=`) changes nothing; getting
chunks ready in the frames before cost more than it saved (region files read again); binning
an area's objects to test fewer pairs cost more than testing them all.

Built with `-DENGINE_BENCH_SHAPES` the Jaguar build logs those timings at the start;
`-DENGINE_CHECK_CONVERT` converts the first 24 shapes in C too and logs any difference;
`-DENGINE_NO_FRAME_SHAPES` leaves the movers and what is in front of them undrawn;
`-DENGINE_DOUBLE_BUFFER` uses two frames, waiting for the blank; `-DENGINE_BENCH_CPU` logs the
68000's speed; `-DENGINE_LAYERS` shows the ring by the object processor (above);
`-DENGINE_BARK_TEST` has mover 1 say a line every two seconds; `-DENGINE_C_MOVERS` draws the
movers by the core's C; `-DENGINE_FRAME_SUMS` logs a sum of each
of the first 400 frames' pixels, which hang on the frame count alone: the GPU's movers and the
C's give the same 400; `-DENGINE_ROUTE_BENCH` plans routes from the avatar to every sixth cell
near the view at the start and logs what they cost. With
`U7_JAG_FRAME_POINTERS` (or `-fno-omit-frame-pointer -DJAG_PROF_FRAMES`) the profile has whole
call chains (`tools/jag-profile.py --frames`).

### At the console's speed (2026-12-05)

The figures above are from the emulator's default timing, which is about five times faster than
the console. With the measured timing (`virtualjaguar_dram_timing=measured`,
`gpu_pipeline_timing`, `blitter_timing` and `jgd_sd_timing` enabled, `risc_idle_skip` disabled:
see JAGUAR-HARDWARE.md) the game standing at Trinsic's start ran at 4.4 frames a second, the
worst frame 16-22 blanks. It now runs at 16.6-17.8, the worst 7-9; walking, 11-16, with one
frame of about 50 blanks each time new areas are built (not yet mended). Speed is to be measured
with those options, never without.

What it was:

- Two pennants outside the view. An animated static was redrawn each tick (ten a second) by
  searching nine chunks and ordering what lay over its box: about 2.4 blanks of 68000 each
  time, for each of the three parts of each pennant. Now the list of what to draw for it is
  kept (`struct AnimKept`, built in the whole area's order, thrown away when a chunk's statics
  or the ceiling change), and one out of the view is left as it was till the view reaches it.
- The ages by which chunks, regions and faces give way were 16 bits wide and wrapped every few
  hundred frames, when those in use looked the oldest and were read again from the card.
- A part redrawn alone was not always what the whole area drawn anew would give (two statics
  ordered by a third outside the part): squares of grass on paths, a skeleton half erased.
  Lists built in the whole area's order give the same pixels.
- Memory taken after the start lay inside the shapes' pool: a palette's table at every change
  of light, a font's at every book. The tables are read once now, and `take()` refuses (and
  logs) after `e_init`.
- On the PC only: a flat read in while a chunk's flats were looked up could push out one looked
  up a moment before (`flats_ready`).

How it was found: `-DPROFILE_SAMPLES=6 -DSTORE_LESS=0 -DENGINE_PROFILE_DIV=238` keeps a ring of
six samples that `tools/lrrec.c -p next,buf,rec,from` (the addresses of `jag_prof_next` and
`profile`, the record's size, the frame to start at) drains from the emulator's RAM each frame,
so the profile costs the game no memory; `-DENGINE_PROFILE_AFTER=n` starts it n blanks in.
`tools/jag-profile.py --frames` reads the result. `-DE_CHECK_PARTS` (PC) compares every part
redrawn with the area drawn anew and logs `PARTCHECK` for a difference; `U7_CHECK_VIEW=1` with
it checks the whole view each frame (slow); `-DE_NO_ANIMATE` and `-DE_NO_UNSEEN` switch the
animated statics, and the leaving of unseen ones, off.

The sound effects' rings hold 128 ms and were topped up once a frame, so a frame of 8 blanks or
more left one dry: 81 times over the walk measured here (the tremor at the start, each area
built). They are topped up in the blank's interrupt now (`sound_vbl`; `-DENGINE_NO_SOUND_VBL`
for the old way), and the count is 0. The debug text's `dry` is that count; `front: dry` says it
in the intro. `-DENGINE_LONG_FRAMES=n` logs each frame of n blanks or more and what it built.

Walking into ground not yet drawn: each new area cost the 68000 a frame of about 20 blanks, and
a column of two or three is wanted for every 16 cells walked (on the console, 47 pauses of a
third of a second or more in 35 seconds of walking: one for each area). Going through a door
was worse: the ceiling changes, and every area in view was built again, one a frame, two or
three seconds at 3 frames a second. What an area's build is made of: its nine chunks' statics
found and the occluders' mask raised (4-5 blanks in a town), the standing ones gathered (5),
their pairs compared (4-6), their order and the drawing (6).

Now an area ahead of the view is planned before it is wanted (`struct Plan`, `plan_step` in
`core/engine.c`): the build's steps run one a frame and draw nothing, and what would be drawn
is kept as a list (a chunk of the nine and a static of it, as the animated statics' lists).
When the ring has room, or the view gets there, the area is drawn from the list: the tiles and
the shapes alone (120 statics a frame where it is not yet seen). After a door the area the
view's middle is in is still built at once, the others from plans. A plan holds while its nine
chunks and the ceiling are as they were; anything else that builds an area meanwhile makes the
plan under way begin again (the steps' working store is one). Four plans, 5 KB of the pool.
Over the same walk through Trinsic (west along the street, in at a door, on) the frames of 14
blanks or more went from 23 to 9 and the ten in a row after the door are gone; what is left is
where two or three areas come into view at once with no plan ready (a turn), 20-50 blanks.
The steps are still 4-6 blanks each, so a frame with one is 8-10: the pairs and the mask are
the 68000's and would be the GPU's work. The PC's `-DE_CHECK_PARTS` build draws every planned
area anew beside it and logs `PLANCHECK` for a difference (none over the play-through;
`U7_PLANS=off` there switches the plans off). The debug text's `plans` line counts them.
Animated statics in an area waiting to be built again stand still till it is, so a pennant can
be a frame or two out from where it was before (three of the play-through's pictures).

A walk timed: `-DENGINE_FRAME_STEPS=1 -DENGINE_DEMO_SQUARE=40 -DENGINE_DEMO_FROM=13000
-DENGINE_FRAME_LOG=12900,99999` walks a square of 40 cells, a cell a frame whatever the frame
costs, from 13000 blanks in (the opening talked through by then), and logs each frame: its
blanks, the areas drawn, the planning's stage, and why an area was drawn at once (`why`: 1 one
missing in view, 16 a moved thing's part, 0x100 one for another ceiling, 0x1000 the next ahead).
Over it, 2227 blanks for 277 frames (8.0 a frame, 21 of 14 blanks or more) came to 2214 for 291
(7.6, 15) with the building ahead done after the frame's drawing is asked for (`build_ahead`:
the 68000 plans while the blitter copies the view and the GPU draws the movers, which it waited
an eighth of the walk for; `-DE_AHEAD_FIRST` is the old order, and the frames' sums are the
same). A shape giving way waits for the GPU first now (`make_room`): the movers' program looks
shapes up as the 68000 goes on. Planning several steps a frame while there is time
(`e_plan_until`, `-DENGINE_PLAN_TENTHS=40`) gained nothing there and is off. Before those: the
eggs' near window worked out once a tick, not for each egg, and an NPC's step asking once
whether its chunks hold a fire or a field at all (`e_fields_in`), not five times what is there:
a twelfth of the 68000's time walking, the two.

An item whose frame alone a script changes (a moongate rising, a frame a tick) is changed where
it stands in its chunk and its part of the ring drawn again as an animated static's is
(`frame_changed`), not its whole area built anew: the moongate's rise in Trinsic was 13 frames
of 13-15 blanks and is 4-7 a frame. Not doors (their frame is their state), barges' parts, or a
game without the dataset; an item appearing, going or moving still draws its area again
(`static_changed`). The check build (`-DE_CHECK_PARTS`, `U7_CHECK_VIEW=1`) finds no part it
draws differing from the area drawn anew that the code before it did not find too.

An animated static whose chunk's statics were found anew (an item of the chunk changed, or the
chunk was given up and read again) was passed over by the animation from then on: one over an
area's edge from the chunk beside (a pennant) stood at one frame for good, and a ship under sail
left a block of the shore as it had been. Its area is drawn again now, to note them anew
(`animate`, `anim_lost`). Found by the view's check, which now leaves the planner alone
(`U7_CHECK_VIEW=1` drew every area in view each frame, and so began the plan under way again
each frame: 7800 false mismatches) and writes what differs (`U7_CHECK_DUMP=n`); over the
play-through it finds none.

An area noted sixteen animated statics and left the rest out. The map has six areas with more
(fire and sleep fields in patches: 18 to 37): a flame past the sixteenth stood at one frame
there, and where the area beside had room for it, it stepped in that one and not in this, cut
in two at the edge. Found when the teleporters' test first stood in the cave their maze sends
one to (the view's check: 46 areas differing in 40 ticks). Such an area now notes none: the
box round every frame of all its animated statics is one part of it, with its own kept list,
drawn again whenever one of them steps; the nine chunks about it are stepped whole, once a
tick, and none of their statics again as another area's noted one (`anim_many`, `animate`;
`x-fields`). One part costs less than sixteen that lie over each other: each of those drew its
neighbours again. `-DANIMS=2` makes nearly every area with animated statics such a one, and the
play-through's check finds nothing with it; `-DE_NO_ANIM_MANY` is as it was.

A review of that change found four faults, three of them older than it (`x-review`, which the
code before fails twice and then falls over on):

- The kept lists' room was begun again only with fewer than 32 places left, and a list is up
  to 255 long. One that did not fit was not kept; its part was then drawn the long way at
  every tick, each such drawing began the plan under way again, and the areas of the view
  waiting for a plan were never drawn while the avatar stood (after a few steps to and fro by
  the fire about 750,840). Begun again now while there is not room for the longest.
- An animated static the occluders hide was still noted and counted: outside the mill and
  the fire caves the part of all of them was drawn again every tick with nothing to see. Not
  noted now.
- An animated item whose frame the animation had stepped was lost to the game: its region's
  item and what is kept of it have the frame it was read with, and it was looked for by the
  frame it shows. Dispel Field left a fire field burning; one could not be taken up. They
  are the same by type and turn alone now (`same_tf`).
- Within half a view of the map's west or north edge the view began before cell 0, an area
  -1 was asked of the ring, and the engine fell over (a ship can sail there). The view
  stops at the map's four edges (`e_set_view`), and the one it follows stands off its middle
  there; the pad's hand and pointer take his feet from where he is (`mid_x`, `mid_y` in
  `jaguar/main.c`). The carpet aloft is not stopped at the map's edge: not tried.

Left: a field dying down in the poison cave can show, for one tick, a strip a frame behind
(two cases in a flight through it, on the check build).

And: an animated static whose frame the animation steps where it stands (a fire field, a lamp's
glow) is back at its item's frame when its chunk's statics are made again (another item of the
chunk put, gone or changed), so it shows a frame it had passed, and for a tick the view has the
one before (four lines over two of the doors' stress walks on the check build, the same with
the doors drawn the old way).

A door opened or shut, or locked, is changed where it stands in its chunk too (`door_in_place`):
the chunk's statics are not made again and its generation stays. The long way cleared four
collision grids and every mover's fronts, and through the generation gave up the kept lists and
plans of the nine areas round the chunk and the notes of its animated statics, whose areas were
then drawn again as well. Here what the door touched is given up by where its two pictures and
footprints lie: the grids its cells are in, the fronts of the movers near it, the plans of the
areas under it. Those areas are still drawn again whole, which is most of what a door costs: by
the emulator at console timing, a door 12 cells from the avatar in Trinsic opened or shut every
150 blanks took 39 blanks more than standing still over the 14 frames after it (the frame of
the toggle 5-12 blanks where a frame is 3), and takes 34 to 36 (that frame 5-7). What is left is the
three areas its two pictures lie in, each planned (7 to 14 blanks of building, four frames) and
drawn from its plan, one after another: 16 frames of 5-8 blanks.
The check build compares every door so changed with its chunk made anew, and the grids left
alone with the same made anew: no difference over the map's 513 doors each turned twice, nor in
the view (`U7_CHECK_VIEW=1`); `U7_DOORS=old` (or `-DE_DOORS_OLD`) goes the long way.
What does differ from the long way, and is meant to: the door's place among its chunk's
statics (where it was, not last), the animated statics of its chunk and the ones round it (no
longer begun again), and which chunks and regions the slots hold afterwards (the long way asked
for the door's chunk and region again and made nine areas' plans again, so the least lately
used give way in another order).
The long way had also freed plans by accident, and without that a fault of the planner's showed:
an area of the view to be drawn again, more than 64 pixels from the view's middle, is drawn only
from a plan, and `plan_step` had a place for one only if a place was free or held an area no
longer beside the view. After a walk the four places hold ready plans for the row and the column
ahead, which nothing uses while the view stands, so the area was never drawn: a door turned
while the avatar stood stayed drawn as it had been, open or shut, though it could be walked
through, till he walked on (the long way too, when none of the four plans was round the door's
chunk: 25 of 71 doors tried round Britain). Now an area of the view takes the place of a plan
not being drawn, one made ahead if there is one (it is made again later). The `x-door-stand`
stage is that: without the change two areas of the view are still not drawn 30 frames after the
door is turned (its `drawn` step fails), with it they are, and the picture is the long way's.
The timed walk is as it was with it (2179 blanks for 297 frames against 2164 for 298 with
`-DE_PLAN_KEEP`, the plans made ahead kept).

A door's part of an area is noted as the area is built, and drawn again from the note when the door
turns (`doors_note`, `door_parts_draw`). For each door leaf over an area built whole (at once or as
a plan) that could turn, a record: a box of the area's cells and what is drawn in it, in the area's
order, as the leaves stand and as they would stand turned (the build's own walk made again over its
lists with the leaves' places changed; where the turn puts two other statics the other way round
the box holds where their pictures meet). The records of the ring's twelve areas share 512 words of
the pool. When the door is changed where it stands, each area under either of its pictures whose
record holds is no longer marked to be drawn again whole: the record is marked, and the frame's
drawing draws its box from the list for the leaves as they then stand (the cells' tiles, the flat
ones, the list), in the frame after the turn. Which list is read off the leaves against how they
were noted, so one record serves the turn and the turn back. The animated statics' kept lists over
the box are given up. A record holds for the door's own turn, while the area's nine chunks and the
ceiling are as they were noted and no other door of the area stands turned; any other area is drawn
again whole as before, counted by why (the play's end and the Jaguar's door test say them). Over a
walk to the map's 513 doors, each turned as the avatar passes (1230 doors changed where they
stand), 1948 parts were drawn from their records and 185 areas whole: 142 a chunk changed since,
28 another door of the area turned, 8 not the door's own turn, 5 with no part noted, 2 for the
ceiling. Noting costs a build 56 pictures compared and 194 steps of the walk for each part noted
(3149 of them, and 51 not noted for want of room in the 512 words; 392 bytes of statics and 1 KB
of the pool on the Jaguar).
No door's picture grows the box the build seeks its occluders over (`area_begin`): the box, and so
the mask of what the occluders hide, is the same however the doors over the area stand, and a part
is noted for a door wherever it stands; a door is asked of the mask as it lies. Before, a unit was
noted only if its leaves' pictures lay within that box both ways, which refused two units in three
(3254 against 1529 noted): the door timed here lies over three areas and had a part in one. With
the rule no picture changed: the play-through's 62 here, and in the review that found it 1539 of
the 513 doors (as found, turned, turned back) and 4.2 million areas drawn both ways. That a door
the mask no longer hides never shows is measured so, not proved.
By the emulator, the same door turned every 150 blanks, its three areas drawn from their records:
53 blanks over the 14 frames from the turn against 85 built with `-DE_DOORS_STALE`, where a frame
standing still is 3.0 (11 more than standing against 43; over 24 frames 9 against 54). The first
turn of the fourteen falls back (a chunk changed since) and costs 45 more; the other thirteen 8.4.
The frame of the turn is 5.9 blanks and the next 6.5, about 3 over a quiet one each (the turn's
own frame costs the same the old way: 6.1); the worst frame 9 against 11. The square walk through
Trinsic is 6.3 blanks a frame against 6.4 without the noting, one run of each (3% more building
in it).
The `x-door-part` stage turns two doors whose areas all have records (one of two leaves across two
areas) and asks `drawn` a frame after each turn, which fails 5 times of its 12 built with
`-DE_DOORS_STALE`. `x-door-two` turns two doors of one area, one while the other is not as the
area's parts were noted: such a record does not hold, and without that rule the stage's last
picture is wrong in any build.
The check build proves every record as it is noted (the leaves really turned and the box listed the
long way: `NOTECHECK`), and after each box drawn from a record compares it with the box listed the
long way and with the area drawn anew (`PARTCHECK door`; over the whole area with `-DE_NO_ANIMATE`,
`door-area`): the wrong list drawn fails 51 of 76. At each frame every record that holds must be
shown as its leaves stand (`NOTECHECK shown`), and the `drawn` step counts an area with a part not
so shown: one marked part in four left undrawn fails both. Over the play-through 1168 records proved
and 348 boxes drawn, over the doors walk 3788 and 2036, over that walk and twelve stress scripts on
both check builds 134,434 and 85,018, none differing, and the pictures are the play-through's 56; `U7_NOTE_LOG=1` says each. `U7_DOORS=stale`
(or `-DE_DOORS_STALE`): no part noted and every area under a door drawn again whole, as it was;
`U7_DOORS=old` the long way, as before. The check's own drawing now keeps a plan under way and puts
it back (`check_keep`): each check of an animated static's part began the plan again, so beside one
that steps every tick or two a plan never ended, and in the check build alone areas of the view
stayed undrawn while it stood (a door shown shut that was open, sixty frames on), unseen by the
view's check, which passed over every frame with a plan under way. It checks every frame now; and
in the check's build with no animation a frame changed in place goes the long way (nothing there
drew it again, so its area differed from then on: 482 lines over one walk, none now).

What is left in a walk's long frames: three areas reached at a turn with no plan (40 blanks),
and an item appearing or moving (the moongate's first frame 32); a door's areas that have no part
noted drawn again (two of the three of the door timed).

A storm's cloud shadows (translucent sprites, each most of the view, three or more at once):
blended by the 68000 they left 1.1-1.6 frames a second. `jaguar/blend_gpu.s` does it on the GPU
now (`eb_blend`; `-DENGINE_C_BLEND` for the 68000's): 4.3-6.4 over the same storm, a third of
the 68000's time then spent waiting for it. A cloud is fills (99% of its pixels, 47 a run), so
a fill is done a long of the frame at a time, one read and one write for four pixels; the
table's bytes are still read one by one from main memory, which is what is left to gain (the
table in the GPU's own RAM). The tables hold `E_BLACK` for black on both sides since
`open_xforms`, so a blender looks a pixel up as it is. `-DENGINE_BLEND_CHECK` blends each
sprite a second time by the 68000 into the buffer not shown and logs `blend check` with the
pixels that differ (none, over a storm).

A patch of fire fields (each flame translucent; its part of the area drawn again ten times a
second with all the flames in it): with the 68000 blending the flames a frame took 183 to 250
blanks standing in one. A translucent static that is not turned goes to the same blender now,
given its clip as the surface (`draw_translucent`; `-DE_NO_STATIC_BLEND` for the 68000's):
114 to 122 blanks. The check covers these as well (the part copied into the frame neither
shown nor drawn and blended there by the 68000): none differ over 10,000 blends in the fire,
nor on a walk through Trinsic. A turned one is still the 68000's.

The walk's rhythm (2026-12-06). The avatar steps a cell every 8 blanks (7.5 a second) and a
frame costs 3 to 9: each frame shown as soon as it was ready put the steps 4 to 14 blanks apart,
and a frame longer than 8 made up its missed step in the next, two cells at once (the walk fast,
then a jump and a pause). Now (`jaguar/main.c`, `pace_*`), while the avatar walks: a frame is a
cell at the most (a long one is a slower step, not a jump; `-DENGINE_WALK_TWO` as it was); a
frame is not begun when it could not be done before the next step is due; and a frame with a step
in it is shown a fixed time after that step's tick (the second longest of the last eight such
frames, 3 to 8 blanks), the waiting given to planning the areas ahead (`e_plan_idle`: steps of
planning, never a whole area). `-DENGINE_NO_PACE` leaves the pacing out. Measured from the
emulator's video at the console's timing (`tools/jag-steps.py`, a ROM with no frame log, the
avatar walking a line of 40 or 26 cells by Trinsic's west gate and back,
`-DENGINE_DEMO_LINE=n -DENGINE_DEMO_FROM=13000 -DENGINE_WALK_SUMS=13000,20300`), 7800 blanks:

| | steps a second | steps shown exactly 8 blanks apart | within a blank of 8 | spread (blanks) | two cells at once |
|---|---|---|---|---|---|
| 40 cells, as it was | 5.36 | 11% | 32% | 10.2 | 101 |
| 40 cells, now | 5.80 | 26% | 56% | 6.1 | 0 |
| 26 cells, as it was | 6.12 | 12% | 36% | 8.2 | 83 |
| 26 cells, now | 6.54 | 41% | 69% | 4.8 | 0 |

A PAL console: everything timed counts sixtieths of a second (`eb_blanks`), and its blanks are 50 a
second, so all of it, the intro, the walk, the world, ran at 5/6 speed. There `eb_blanks` counts
six for five blanks. The intro's 5-tick frames do not lose the tick a double count overshoots by,
and of its frames a tick apart (60 a second on a screen of 50) one that is due while the last is
still in its first blank is not shown. In the emulator the intro's scene breaks at 206.8 and
265.4 s on NTSC come at 206.0 and 264.3 on PAL (the first was at 225.5), and the walk above (26
cells, video) went from 6.1 steps a second on PAL to 6.9, NTSC's being 6.7-6.9. Steps fall 6 or 7
of its blanks apart, so a little less evenly than NTSC's 8. Not yet seen on a PAL console.

The road north of Trinsic is the fairer test: the line by the west gate turns round every
pass, so the column it has just left comes back at once, and it goes under the gate's arch,
which changes the ceiling and leaves most of the ring to be drawn again. Put at the north gate
and walking the road's 56 straight cells north and back (`-DENGINE_DEMO_PLACE=1013,2077
-DENGINE_DEMO_NORTH -DENGINE_DEMO_LINE=56`): steps exactly 8 blanks apart 16% before, 55% now;
within a blank of 8, 42% and 76%; areas built at once while walking, 57 and 30 (the planning
done in the waits); 6.35 and 6.43 steps a second. Planning the line after next as well,
once the one ahead is planned, gave 59% and 81% but 67 areas at once against 42 in a run of the
same code otherwise, and is not in. A cell a frame alone, without the pacing, gave 12% and 36% on the 40 cells. What is left is the
frames that build an area at once (15-20 blanks): a step every 8 blanks needs a frame of 8 or
less. Taking more steps of planning a frame while the view nears unbuilt areas was tried and
made it worse (more areas then drawn again whole for another ceiling, longer frames), and is not
in.

Where the road walk's world step runs long (`-DE_WORLD_PARTS` logs its parts whenever it takes
over 6 blanks): the palette's fade while the weather changes was 6.2 blanks every other tick for
a minute at a time, 768 of libgcc's 32-bit multiplies and divides a step; `pal_step` does them
with a `muls.w` and a `divs.w` now (the same colours: the difference by the step is within 16
bits), and the fade no longer shows there. `rnd` makes the same numbers with three `mulu.w` and
a `divu.w` (it was a hundredth of the 68000's time in libgcc's helpers). `-DENGINE_ARITH_CHECK`
checks both against C at start: none of 200,000 numbers and no palette value differs; `E_C_RND`
and `E_C_PAL` give the C. Left: an egg hatching on the way, about 10 blanks a time; a cloud's
picture read and converted the first time it is wanted, 10-33 blanks.

What the weather costs on the road walk (`-DE_TEST_NO_DROPS` and `-DE_TEST_NO_SPRITES` leave out
the rain and the sprites): in the stretch with clouds a frame was 8.75 blanks, 7.96 without the
rain, 6.90 without the sprites, and frames of 12 blanks or more 48, 30 and 19. The sprites' cost
is the GPU blending the cloud shadows: the 68000 waited for it in `eb_finish`, 7% of the walk's
time, and without them that wait is gone. Now, while `eb_busy()` says the backend still draws, the
end of `e_draw` takes planning steps (no drawing), an area to be drawn again first:
140 steps on a road walk that planned 213 areas. In the stretch with clouds a frame came out at
8.23 blanks against 9.48, with 40 long frames against 68. But how much weather a run gets varies,
and the time spent placing movers, which this change does not touch, also differed (1.9 against
2.9 blanks), so that gap is part noise. `E_NO_BUSY_PLAN` turns it off.

The egg scan was 3.4% of a road walk's time, and most of it was not the eggs: it was the sweep
after them for spawned monsters left far behind, which went through all the NPCs every world step.
Spawned monsters come after the game's own NPCs in the table, so the sweep, and spawn's search for
a free place, now start at the first spawned one (`first_spawned`, found when the world is set up
and lowered when spawn takes an earlier place). The scan is now 1.9%. A monster egg hatching
(`-DE_WORLD_PARTS` logs its time and kind) takes 6-11 blanks, spent across spawn, the standing
checks and the chunks they read; in all that is 0.6% of the walk.

The card's reads on the road walk (`-DENGINE_IO_SUMS` counts them by file with the walk sums)
were 788 blanks of its 7,300, nearly all seeks (3.7 ms each on the console) and calls (1 ms each
before a byte). Three changes bring them to about 410:
- the table of where each chunk's record is (the first 147 KB of CHUNKS.DAT) is kept in the
  GameDrive's memory after the shapes, so a chunk new to the view costs one seek for its record,
  not a second one for the table first. It is loaded at the start, 0.6 s more there;
- a chunk's cells (its type's, never changed) are copied from a chunk held of the same type
  where there is one, as there mostly is in open country (236 of the walk's chunks), not read;
- the music ring is topped up 4 KB at a time once there is room, not 300 bytes every frame:
  79 calls where there were 1,006, 68 blanks where there were 188.

Steps on the road walk with these: 66% exactly 8 blanks apart, 86% within a blank, 33 gaps over
12 blanks (before them: 61%, 79%, 46).

A walk to and fro along the road from the north gate (`-DENGINE_DEMO_PLACE=1013,2077
-DENGINE_DEMO_NORTH -DENGINE_DEMO_LINE=56`) loads about 800 chunks in 158 s: the view's 36 give
way as it goes, and each one come back is loaded again. Its types' cells were 420-498 reads from
U7CHUNKS, a seek each (196-234 blanks). Each type's 512 bytes are now written to the GameDrive's
memory when first read (the ending's room, 12 MB on, empty till the ending's speech is read
there, which forgets them), a bit each in `cells_kept`; read again, they are copied from there:
429 such copies took 41 blanks on that walk (1.6 ms each, most of it the page shown), where the
card took about 196, and 2 reads were left. A check build read each copy back against the card
(512 of them, all alike). The walk's own totals (steps, frames, idle) move by 6% between builds
that differ only in a timing line, the NPCs and the weather going otherwise, so the files' counts
are the measure here. Left on the card on that walk: the chunks' records (CHUNKS.DAT, 186
blanks), the music (76), the scripts (USECODE, 60).
On the console the first build of this left ground black in a chunk's shape, for good: its
copies switched the bank page 5 shows while the GPU could still be drawing shapes through it.
Every copy through page 5 in the game (the cells both ways, the chunk table) now waits for the
GPU and the blitter first, as the loaders behind the intro always did, and each block written is
read back, the cache turned off for the session at the first that differs. The console then
showed none.
The chunks' records (CHUNKS.DAT) are kept the same way, in the rest of bank 13 after the
cells: a table of where each chunk's copy is, and at the copy the chunk's number, size and place
in the file, the copy used only when all three are the chunk's (the room is taken round and
round; a copy written over, or left from before a reset, is never taken for another's). On the
road walk (blanks 13400-20300) the card's reads of CHUNKS.DAT were 582, 165 blanks; with the
copies, none: 556 found in the bank in 21 blanks, the walk's 104 chunks kept before it began in
12. A check build read every record again from the card against its copy: 704, all alike.

The rain's drops are put in by the 68000 over the movers, so the backend's drawing of them was
waited for first (`draw_weather`'s `eb_finish`): in a storm on the road walk 124 of the clock's
units a frame, about 0.8 blank, with the 68000 idle. The planning done while the clouds blend
(`busy_plan`) now runs in that wait too: it fell to 45 units, and 1,536 storm frames were drawn
in the stretch that drew 1,280.

`draw_blended`'s own loop (the 68000's, used where the ring is shown under the frame, on the
TT and Falcon, and on the PC) looks a pixel up as it is (where the frame holds the ring's copy,
four at a time: a long read and written, each byte looked up in its place, a quarter of the bus
accesses to the frame; the same bytes, checked against the byte loop on random rows), the tables holding E_BLACK for black on both sides, and takes a
run in pieces up to the ring's edge. The Jaguar's release builds copy the ring into the frame
(the ring shown under it is `ENGINE_LAYERS`, not built), so there a cloud's shadow is
`eb_blend`'s, on the GPU, and this changes nothing: a fall in the movers' time measured with it
(4.4 to 3.3 blanks a frame in the road walk's cloudy stretch) was how much weather each run got.

A cloud's frame read and converted the first time a storm wanted it took 12 to 30 blanks
(`-DE_SPRITE_LOG` logs each sprite frame read). They are 186 to 268 pixels wide, the wide ones
cut in bands, all converted by the 68000. The three are now converted when the sprites are
opened and kept at the front of the sprite store (about 8 KB of its 24 KB, 3 of its 12 places),
which is no longer emptied of them when it fills. The game starts 0.5 s later, and on the road
walk no cloud frame is read.

The shapes' pool must be 240 KB or `e_init` returns -8 (the game stops after the title); it is
about 250 KB on the Jaguar, so a table added to the store has to be paid for.

What the console did that the emulator did not, the hazard checks added to Virtual Jaguar for
it, and how far the emulator is to be trusted: [JAGUAR-HARDWARE.md](JAGUAR-HARDWARE.md).

## Not done yet

- **Extras** (`engine/play/x-*.play`, run after the stages; each from a stage's save, its
  first line `# from N`): what the stages go round, tried on its own. So far: a fight (two
  skeletons the script makes, the party in combat mode, fought to its end, nobody down),
  spells cast from a spellbook the script gives (the first circle's, by the gump's own casting),
  the ferry to Skara Brae (the Ferryman paid, the crossing), a ship sailed (Trinsic's, its
  deed given; the sails used, the party seated, steered east), a walk up the road from Trinsic's
  gate in legs, the Tetrahedron's guardian fought (the Ethereal Monster, by the party of five
  made strong: `seasoned n`). A long walk (`trek x y z legs text`: the way found a leg at
  a time, the places a route reaches about, the nearest the goal, those been at put off;
  Trinsic to Paws, some 380 cells, in 31 legs; into Deceit it does not find the way: that
  dungeon wants more than walking). Buying and training (a torch of Dell, mutton at the pub, a lesson of
  Markus, the gold paid: `atmost type most text`). Doors (78 of the map's 513, all eight
  types, each opened or shut and turned back: `toggle`, `toggle again`; for the check build,
  which compares each with its chunk made anew). A door turned while the avatar stands after
  a walk (`drawn text`: no area of the view waiting to be drawn again). A long way with no
  jump, and three dense regions come to at once (`fly x y`: the avatar set down 12 cells nearer
  each tick; `eggs? [n] text`: the region he is in has its eggs in the table, the n it has, and
  no step of the eggs went without a region's for want of room). Their steps: `combat 1|0`,
  `spawn type n`, `monsters type n text`, `party n text`, `book`, `cast spell [answers]`,
  `usenpc type [answers]`, `sail way n`, `toggle [again]`, `drawn text`, `fly x y`, `eggs? [n] text`, `many text`.
  Three faults a review found (`x-review`, 5 checks: "How it draws"; `fewer type reach text`:
  fewer of the type about than the last `find` counted).
  The party out of the avatar's way (`x-party`, 10 checks, from the fourth save: up and down
  a street of Britain and about the town on foot with the party following; before, four of the
  ten walks had no way on, the avatar boxed in by its own party at the street's end).
  The doors' parts (`x-door-part`, 12 checks: doors drawn again the frame after they turn;
  `x-door-two`, 5: two doors of one area, one turned while the other is not as noted).
  The original's faults that are mended (`x-mends`, 12 checks: the section above; `hatched x y
  0|1 text`: the egg there still set, or hatched).
  Fishing (`x-fish`, 3 checks, from the fourth save): the fish of an egg in the stream north
  of Paws hatched in the water; the rod used on the water thirty times, a fish caught; the
  fish still in the stream.
  The flying carpet (`x-carpet`, 8 checks, from the fourth save; `level n text`: the avatar at
  that level; `tap way type text`: what the pad's A finds ahead of the avatar facing that way
  is of the type, and it is used): used, the party sits and it rises to level 10; used again
  from its own deck where it stood it lands; risen again and flown north over the mountains,
  it will not land on them and says so.
- **The parts of the play-through not played.** The stages in `engine/play` (above) take a
  new game to the ending, the plot's steps as the usecode has them. Gone to or done by the
  script, and so not tested: the dungeons' ways, traps and fights (Deceit and its guardian,
  Despise and the Sphere's moongates, the Meditation Retreat's cave, the dungeon to the Black
  Gate; the fights played are with a party the script strengthens, its training and its
  arms not played), the voyages (ships, the ferry to Skara Brae, Ambrosia and its
  hydra), Buccaneer's Den, Penumbra's waking, the Sultan's vault, the bee cave, the gathering
  of the potion's bottles and the blackrock, casting from the spellbook (Seance is run by its
  function), the Fellowship's induction, and every side quest. The ending's films are not run
  by the play (the PC's `--ending`).
- **Against the original**, the scenery matches at the 60 spots compared (`tools/
  compare-original.py`). Differences left: weather eggs roll their chances apart, and the NPCs
  are a few seconds apart.
- **On the console**: the last build tested with a pad is older than the hiding of covered
  items, the dungeons' black and the imported saves; those ran there only as far as the opening.
- **An area's order from the PC** (speed). The order among its fixed objects (the pairs that
  matter) could be in the dataset, leaving only the movable items to compare at run time.
