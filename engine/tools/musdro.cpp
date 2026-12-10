/* The original's AdLib music as DOSBox raw OPL captures (DRO 2.0), for the engine's dataset: each
 * song of STATIC/ADLIBMUS.DAT (standard MIDI files) played by the port's own copy of the
 * original's song player and AdLib music driver (upstream's game/sound/drv/midiplay.cpp and
 * adlibdrv.cpp, linked as they are), with its timbres (STATIC/U7VOICE.FLX, record 1) and the
 * game's volume for the song, its register writes recorded at the 60 Hz sound tick. A song that
 * loops (the player's loop-start and loop-end controllers) is recorded to its first jump back;
 * where its loop starts is the tick the player first marks it.
 *
 *   u7musdro <STATIC dir> <out dir>
 *
 * Writes <out>/musNN.dro and <out>/index.txt: the song, its length (ms; for one that loops, to
 * the jump back), where its loop starts and ends (ms; 0 0 when it ends instead).
 *
 * Then the intro's and main menu's songs (STATIC/INTROADM.DAT, with their own timbres:
 * STATIC/U7INTRO.TIM, record 1, the AdLib's) as songs 64 on (INTROADM's entry n as 64 + n), at
 * the player's own volume (they set none); and the intro's eight sound effects, each a note the
 * player starts on its channels as the intro's SoundEffects do (and the main menu's thunder, after
 * the quotes, as the tenth: 9), as isfxN.dro, listed in
 * <out>/isfx.txt (N, ticks). One the intro holds till it stops it is recorded for its longest
 * use there.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#include "midiplay.h"
#include "adlibdrv.h"

#define MOST_TICKS (60 * 60 * 8)        /* 8 minutes */
#define TAIL_TICKS 60                   /* after a song that ends, for the chip's own release */

typedef void (*Routine)();
extern SoundDriver *(*DriverDescribeEntry)(void);
extern int16_t (*DriverInitEntry)(void *);
extern void (*DriverShutdownEntry)(void);
extern Routine DriverTimerEntry;
extern void (*DriverNoteEntry)(int16_t, int16_t, int16_t);
extern void (*DriverControlEntry)(int16_t, int16_t, int16_t);
extern void (*DriverPitchEntry)(int16_t, int16_t, int16_t);
extern void (*DriverProgramEntry)(int16_t, int16_t);
extern void (*DriverPortEntry)(int16_t);
extern void (*DriverSysexEntry)(int32_t, int16_t, void *);
extern void (*DriverReleaseChannelEntry)(int16_t);
extern void (*DriverClaimChannelEntry)(int16_t);
extern int16_t MusicFlags, SongStopped;
#define TRACKS_SEEN 32                  /* (the player's MAX_TRACKS, at most) */
extern uint8_t *TrackPos[], *LoopTrackPos[];
void MusicTimerHandler(void);
extern "C" void ResetMidiplayGlobals(void);
extern "C" void ResetAdlibdrvGlobals(void);

/* the game's volume for each AdLib song (upstream's u7sound.cpp AdlibMusicVolumes: game data) */
static const uint8_t song_volume[60] = {
	180, 180, 180, 180, 255, 255, 180, 180, 180, 180, 180, 180, 180, 180, 180, 180,
	180, 210, 200, 120, 120, 120, 220, 170, 56, 180, 180, 180, 200, 220, 200, 180,
	180, 180, 180, 180, 200, 200, 180, 180, 170, 195, 210, 210, 210, 210, 210, 210,
	210, 210, 210, 180, 255, 180, 180, 190, 190, 190, 190, 210
};

struct Write {
	uint32_t ms;
	uint8_t reg, value;
};
static std::vector<Write> writes;
static uint32_t now_ms;
static uint8_t latched;

extern "C" void plat_opl_write(uint16_t port, uint8_t value)
{
	if ((port & 1) == 0)
		latched = value;
	else
		writes.push_back(Write{ now_ms, latched, value });
}

extern "C" void plat_sound_lock(void) {}
extern "C" void plat_sound_unlock(void) {}

/* what the player links but this tool never reaches (the songs and timbres are read here; the
 * tick is run here; no MT-32): stubs */
#include "flex.h"
#include "memapi.h"
#include "mt32drv.h"
#include "plat.h"
void *AllocateFarHeap(int32_t size, int16_t) { return malloc((size_t) size); }
void FreeFarHeap(void *memory) { free(memory); }
void FlexHeader::clear() {}
uint8_t Flex::open(char *) { return 0; }
void Flex::close() {}
uint8_t Flex::getEntry(int16_t, FlexEntry *) { return 0; }
uint8_t Flex::readEntry(FlexEntry *, void *, uint8_t) { return 0; }
uint8_t Flex::readEntryToVoodoo(FlexEntry *, int32_t, uint8_t) { return 0; }
uint8_t Flex::readRecord(int16_t, void *, uint8_t) { return 0; }
void plat_yield(void) {}
void plat_sound_tick_set(plat_timer_fn) {}
extern "C" void ResetMt32drvGlobals(void);

/* --mt32: what the MT-32 driver (upstream's mt32drv.cpp, linked as it is) sends, each byte at its
 * sound tick */
struct MidiByte {
	uint32_t tick;
	uint8_t value;
};
static std::vector<MidiByte> midi;
static uint32_t now_tick;

extern "C" int16_t plat_midi_available(void) { return 1; }
extern "C" void plat_midi_send(const uint8_t *message, int16_t length)
{
	for (int16_t i = 0; i < length; i++)
		midi.push_back(MidiByte{ now_tick, message[i] });
}

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t) (p[0] | p[1] << 8 | p[2] << 16 | (uint32_t) p[3] << 24);
}

static void put16(FILE *f, unsigned v)
{
	fputc(v & 255, f);
	fputc(v >> 8 & 255, f);
}

static void put32(FILE *f, uint32_t v)
{
	put16(f, v & 0xffff);
	put16(f, v >> 16);
}

/* DRO 2.0 (as sfxdro.cpp writes it). */
static int write_dro(const char *name, uint32_t length_ms)
{
	uint8_t code_of[256], map[128];
	int ncodes = 0;

	memset(code_of, 0xff, sizeof code_of);
	for (const Write &w : writes)
		if (code_of[w.reg] == 0xff) {
			if (ncodes == 126)
				return 0;
			code_of[w.reg] = (uint8_t) ncodes;
			map[ncodes++] = w.reg;
		}
	const uint8_t short_delay = (uint8_t) ncodes, long_delay = (uint8_t) (ncodes + 1);
	std::vector<uint8_t> data;
	uint32_t at = 0;
	for (size_t k = 0; k <= writes.size(); k++) {
		uint32_t to = k < writes.size() ? writes[k].ms : length_ms;
		while (to > at) {
			uint32_t gap = to - at;
			if (gap >= 256) {
				uint32_t n = gap / 256 > 256 ? 256 : gap / 256;
				data.push_back(long_delay);
				data.push_back((uint8_t) (n - 1));
				at += n * 256;
			} else {
				data.push_back(short_delay);
				data.push_back((uint8_t) (gap - 1));
				at += gap;
			}
		}
		if (k < writes.size()) {
			data.push_back(code_of[writes[k].reg]);
			data.push_back(writes[k].value);
		}
	}
	FILE *f = fopen(name, "wb");
	if (f == NULL)
		return 0;
	fwrite("DBRAWOPL", 1, 8, f);
	put16(f, 2);
	put16(f, 0);
	put32(f, (uint32_t) (data.size() / 2));
	put32(f, length_ms);
	fputc(0, f);
	fputc(0, f);
	fputc(0, f);
	fputc(short_delay, f);
	fputc(long_delay, f);
	fputc(ncodes, f);
	fwrite(map, 1, (size_t) ncodes, f);
	fwrite(data.data(), 1, data.size(), f);
	return fclose(f) == 0;
}

static std::vector<uint8_t> read_all(const char *dir, const char *file)
{
	char name[1024];
	std::vector<uint8_t> v;

	snprintf(name, sizeof name, "%s/%s", dir, file);
	FILE *f = fopen(name, "rb");
	if (f == NULL) {
		perror(name);
		exit(1);
	}
	int c;
	while ((c = fgetc(f)) != EOF)
		v.push_back((uint8_t) c);
	fclose(f);
	return v;
}

static void use_adlib(void)
{
	MusicDevice = MUSIC_DEVICE_ADLIB;
	DriverDescribeEntry = AdlibDescribe;
	DriverInitEntry = AdlibInit;
	DriverShutdownEntry = AdlibShutdown;
	DriverTimerEntry = AdlibTimer;
	DriverNoteEntry = AdlibNote;
	DriverControlEntry = AdlibControl;
	DriverPitchEntry = AdlibPitch;
	DriverProgramEntry = AdlibProgram;
	DriverPortEntry = AdlibPort;
	DriverSysexEntry = AdlibSysex;
	DriverReleaseChannelEntry = AdlibReleaseVoice;
	DriverClaimChannelEntry = AdlibClaimVoice;
}

/* The timbres of the driver's channels 10-30, which the song player sends MIDI channel 10's
 * percussion notes to (midiplay's PercussionChannel): as the game sets them when it starts the
 * AdLib driver (programs 128 on: the banks' drum timbres). Without them the drums play past
 * the bank, as silence. */
static void drum_programs(void)
{
	static const uint8_t program[21] = {
		0x80, 0x72, 0x83, 0x71, 0x86, 0x87, 0x85, 0x9c, 0x93, 0x9e, 0x8d,
		0x8f, 0x90, 0x91, 0x93, 0x8c, 0x8b, 0x84, 0x8a, 0x81, 0x88
	};
	for (int c = 0; c < 21; c++)
		AdlibProgram((int16_t) (10 + c), program[c]);
}

/* Each song of a flex of standard MIDI files played and recorded: entry n as song base + n. */
static int record_songs(const std::vector<uint8_t> &songs, const std::vector<uint8_t> &timbres, uint32_t base,
	int volumes, const char *dir, FILE *index)
{
	char name[1024];
	uint32_t count = rd32(&songs[0x54]);
	for (uint32_t n = 0; n < count; n++) {
		uint32_t at = rd32(&songs[0x80 + n * 8]), size = rd32(&songs[0x84 + n * 8]);
		if (size == 0 || at + size > songs.size())
			continue;
		std::vector<uint8_t> song(songs.begin() + at, songs.begin() + at + size);
		/* (the player reads a track's next delta before it knows the track has ended: zeros
		 * past the song's end, not whatever the heap holds there) */
		song.insert(song.end(), 64, 0);
		std::vector<uint8_t> bank(timbres);
		/* the driver and player begun again for each song: the chip as the game leaves it */
		writes.clear();
		now_ms = 0;
		ResetMidiplayGlobals();
		ResetAdlibdrvGlobals();         /* (its data as the original's image: the F-numbers) */
		use_adlib();
		SoundDriverInfo = AdlibDescribe();
		if (AdlibInit(bank.data()) == 0) {
			fprintf(stderr, "song %u: the driver did not start\n", base + n);
			return 0;
		}
		drum_programs();
		if (volumes)
			SetMusicVolume(n < 60 ? song_volume[n] : 180);
		if (!PlaySong(song.data())) {
			fprintf(stderr, "song %u: not played\n", base + n);
			continue;
		}
		MusicFlags = 0;
		/* its loop (the player's loop controllers): where it starts, the first time the saved
		 * places change; where it ends, the first time a track's place goes back */
		uint32_t jump[2] = { 0, 0 };
		int jumps = 0, ticks = 0, ended = -1, tracks = TrackCount < TRACKS_SEEN ? TrackCount : TRACKS_SEEN;
		uint8_t *was[TRACKS_SEEN], *loop_was[TRACKS_SEEN];
		for (int t = 0; t < tracks; t++) {
			was[t] = TrackPos[t];
			loop_was[t] = LoopTrackPos[t];
		}
		for (; ticks < MOST_TICKS; ticks++) {
			now_ms = (uint32_t) ((uint64_t) ticks * 1000 / 60);
			AdlibTimer();
			MusicTimerHandler();
			int back = 0, marked = 0;
			for (int t = 0; t < tracks; t++) {
				back |= TrackPos[t] < was[t];
				marked |= LoopTrackPos[t] != loop_was[t];
				was[t] = TrackPos[t];
				loop_was[t] = LoopTrackPos[t];
			}
			if (marked && jumps == 0)
				jump[jumps++] = now_ms;
			if (ended < 0 && SongStopped)
				ended = ticks;
			else if (back && jumps == 1) {
				jump[jumps++] = now_ms;
				break;
			}
			if (ended >= 0 && ticks >= ended + TAIL_TICKS)
				break;
		}
		AdlibShutdown();
		uint32_t length = (uint32_t) ((uint64_t) ticks * 1000 / 60);
		snprintf(name, sizeof name, "%s/mus%02u.dro", dir, base + n);
		if (!write_dro(name, length)) {
			fprintf(stderr, "%s: not written\n", name);
			return 0;
		}
		fprintf(index, "%u %u %u %u\n", base + n, length, jumps == 2 ? jump[0] : 0, jumps == 2 ? jump[1] : 0);
		printf("song %2u: %6.1f s%s, %zu writes\n", base + n, length / 1000.0,
			jumps == 2 ? " (loops)" : ended >= 0 ? " (ends)" : " (cut)", writes.size());
	}
	return 1;
}

/* The intro's sound effects (its SoundEffect table: the note's flags, program + 1, key,
 * velocity, ticks; volume 255, centre, priority 1), and how long the intro holds the held ones
 * at most (ticks; 0: as long as the note). */
static const struct {
	uint8_t flags, program, key, velocity;
	int16_t ticks;
	int held;
} intro_sfx[10] = {
	{ 4, 100, 41, 64, 60, 90 },     /* 0 static: its longest burst, the final 20 frames */
	{ 0, 99, 48, 64, 90, 0 },       /* 1 power off */
	{ 4, 62, 48, 127, 60, 90 },     /* 2 appear: the face forming, 71 steps */
	{ 0, 105, 48, 127, 20, 0 },     /* 3 punch */
	{ 4, 106, 48, 64, 120, 840 },   /* 4 moongate: all of the moongate scene */
	{ 0, 107, 41, 127, 5, 0 },      /* 5 enter */
	{ 4, 109, 48, 96, 5, 90 },      /* 6 vanish: the face going, 71 steps */
	{ 4, 111, 48, 64, 15, 180 },    /* 7 dot: the dot and the monitor's pull-back */
	{ 0, 0, 0, 0, 0, 0 },           /* (8: INTRO.FLX's speech) */
	{ 0, 116, 60, 127, 60, 0 },     /* 9 the bolt's thunder (the menu's ZapSound, after the quotes) */
};

static int record_intro_sfx(const std::vector<uint8_t> &timbres, const char *dir)
{
	char name[1024];
	snprintf(name, sizeof name, "%s/isfx.txt", dir);
	FILE *index = fopen(name, "w");
	if (index == NULL)
		return 0;
	for (int k = 0; k < 10; k++) {
		if (intro_sfx[k].program == 0)
			continue;
		std::vector<uint8_t> bank(timbres);
		writes.clear();
		now_ms = 0;
		ResetMidiplayGlobals();
		ResetAdlibdrvGlobals();
		use_adlib();
		SoundDriverInfo = AdlibDescribe();
		if (AdlibInit(bank.data()) == 0)
			return 0;
		/* the note as the intro's SfxNote lays it out (the host's byte order) */
		uint8_t note[8] = { intro_sfx[k].flags, intro_sfx[k].program, intro_sfx[k].key, intro_sfx[k].velocity,
			0, 0, 0, 0 };
		int16_t d = intro_sfx[k].ticks;
		memcpy(note + 4, &d, 2);
		StartMidiSfx(note, 0, 255, 64, 1, 1);
		int stop_at = intro_sfx[k].held, ticks = 0;
		int end = (stop_at ? stop_at : intro_sfx[k].ticks) + TAIL_TICKS;
		for (; ticks < end; ticks++) {
			now_ms = (uint32_t) ((uint64_t) ticks * 1000 / 60);
			if (stop_at && ticks == stop_at)
				StopMidiSfx(0, 1);
			AdlibTimer();
			MusicTimerHandler();
		}
		AdlibShutdown();
		uint32_t length = (uint32_t) ((uint64_t) ticks * 1000 / 60);
		snprintf(name, sizeof name, "%s/isfx%d.dro", dir, k);
		if (!write_dro(name, length))
			return 0;
		fprintf(index, "%d %d\n", k, ticks);
		printf("intro effect %d: %d ticks, %zu writes\n", k, ticks, writes.size());
	}
	return fclose(index) == 0;
}

/* ---- --mt32: the songs as the MT-32 driver plays them, for a MIDI synth (ENGINE/MIDI.FLX) ----
 *
 * MIDI.FLX: a flex of 128 entries. Entry n (0-63: STATIC/MT32MUS.DAT's songs; 64 on:
 * INTRORDM.DAT's, as MUSIC.FLX numbers them): 8 bytes, the stream's offset its loop goes back to
 * (big-endian; 0xFFFFFFFF: it ends instead) and the timbre bank it needs (0: the game's, 1: the
 * intro's), then its stream: MIDI bytes, 0xFF ending a 60 Hz tick, 0xFE n waiting n ticks, 0xFD
 * its end. Entries 126 and 127: what sets up the synth for the game's songs and for the intro's
 * (the driver's reset and timbre bank, the volume, the game's patches), a stream likewise. */

static void use_mt32(void)
{
	MusicDevice = MUSIC_DEVICE_MT32;
	DriverDescribeEntry = Mt32Describe;
	DriverInitEntry = Mt32Init;
	DriverShutdownEntry = Mt32Shutdown;
	DriverTimerEntry = Mt32Timer;
	DriverNoteEntry = Mt32Note;
	DriverControlEntry = Mt32Control;
	DriverPitchEntry = Mt32Pitch;
	DriverProgramEntry = Mt32Program;
	DriverPortEntry = Mt32Port;
	DriverSysexEntry = Mt32Sysex;
	DriverReleaseChannelEntry = 0;
	DriverClaimChannelEntry = 0;
}

/* the game's MT-32 volume for each song, its patch table and reverbs (upstream's u7sound.cpp
 * Mt32MusicVolumes, RolandPatchSetup, Mt32Reverb, Mt32AltReverb: game data) */
static const uint8_t mt32_volume[60] = {
	180, 180, 180, 180, 255, 255, 180, 180, 180, 200, 220, 220, 180, 180, 180, 180,
	180, 220, 200, 180, 200, 200, 220, 220, 180, 210, 220, 210, 190, 230, 220, 180,
	220, 250, 220, 200, 220, 220, 220, 200, 180, 240, 220, 240, 220, 220, 220, 220,
	220, 220, 220, 180, 255, 240, 220, 210, 210, 210, 210, 210
};
static const uint8_t roland_patches[77] = {
	1, 3, 1, 32, 0, 90, 7, 0, 1, 3, 1, 52, 6, 100, 7, 1,
	1, 3, 2, 88, 1, 90, 5, 0, 12, 3, 2, 96, 1, 90, 6, 0,
	1, 90, 7, 0, 2, 100, 7, 1, 1, 90, 8, 0, 5, 90, 7, 1,
	1, 90, 9, 0, 3, 95, 7, 1, 4, 100, 4, 1, 4, 100, 5, 1,
	4, 100, 6, 1, 4, 100, 7, 1, 4, 100, 8, 1, 0
};
static const uint8_t reverb[3] = { 1, 3, 3 }, alt_reverb[3] = { 1, 5, 7 };

/* midi as a stream, its bytes before tick `upto`; loop_tick's place in it to *loop_at */
static std::vector<uint8_t> midi_stream(uint32_t upto, uint32_t loop_tick, uint32_t *loop_at)
{
	std::vector<uint8_t> s;
	uint32_t tick = 0;
	size_t k = 0;
	*loop_at = 0xffffffffu;
	while (tick < upto || k < midi.size()) {
		if (tick == loop_tick && *loop_at == 0xffffffffu)
			*loop_at = (uint32_t) s.size();
		while (k < midi.size() && midi[k].tick <= tick) {
			if (midi[k].value < 0xfd)       /* (the driver sends no real-time bytes) */
				s.push_back(midi[k].value);
			k++;
		}
		if (tick >= upto)
			break;
		/* the ticks till the next byte (or the end) waited at once */
		uint32_t next = k < midi.size() && midi[k].tick < upto ? midi[k].tick : upto;
		if (loop_tick > tick && loop_tick < next)
			next = loop_tick;
		uint32_t gap = next - tick;
		while (gap > 1) {
			uint32_t n = gap > 255 ? 255 : gap;
			s.push_back(0xfe);
			s.push_back((uint8_t) n);
			gap -= n;
			tick += n;
		}
		if (gap == 1) {
			s.push_back(0xff);
			tick++;
		}
	}
	s.push_back(0xfd);
	return s;
}

static void be32(std::vector<uint8_t> &v, uint32_t x)
{
	v.push_back((uint8_t) (x >> 24));
	v.push_back((uint8_t) (x >> 16));
	v.push_back((uint8_t) (x >> 8));
	v.push_back((uint8_t) x);
}

/* The synth set up as the game (bank 0) or the intro (1) sets it up. */
static std::vector<uint8_t> mt32_setup(const std::vector<uint8_t> &timbres)
{
	std::vector<uint8_t> bank(timbres);
	uint32_t loop;
	midi.clear();
	now_tick = 0;
	ResetMidiplayGlobals();
	ResetMt32drvGlobals();
	use_mt32();
	SoundDriverInfo = Mt32Describe();
	Mt32Init(bank.data());
	uint8_t volume = 70;
	Mt32Sysex(INT32_C(0x100016), 1, &volume);
	const uint8_t *p = roland_patches;
	for (int count = *p++; count != 0; count = *p++) {
		int32_t address = p[0] << 16 | p[1] << 8 | p[2];
		Mt32Sysex(address, (int16_t) (count * 4), (void *) (p + 3));
		p += 3 + count * 4;
	}
	Mt32Sysex(INT32_C(0x100001), 3, (void *) reverb);
	std::vector<uint8_t> e;
	be32(e, 0xffffffffu);
	be32(e, 0);
	std::vector<uint8_t> s = midi_stream(0, 0xffffffffu, &loop);
	e.insert(e.end(), s.begin(), s.end());
	return e;
}

static int record_mt32_songs(const std::vector<uint8_t> &songs, const std::vector<uint8_t> &timbres, uint32_t base,
	std::vector<std::vector<uint8_t>> &entries)
{
	uint32_t count = rd32(&songs[0x54]);
	for (uint32_t n = 0; n < count && base + n < 126; n++) {
		uint32_t at = rd32(&songs[0x80 + n * 8]), size = rd32(&songs[0x84 + n * 8]);
		if (size == 0 || at + size > songs.size())
			continue;
		std::vector<uint8_t> song(songs.begin() + at, songs.begin() + at + size);
		song.insert(song.end(), 64, 0);
		std::vector<uint8_t> bank(timbres);
		/* the driver started with the bank (its bytes the setup's, not the song's), then the song */
		ResetMidiplayGlobals();
		ResetMt32drvGlobals();
		use_mt32();
		SoundDriverInfo = Mt32Describe();
		Mt32Init(bank.data());
		midi.clear();
		now_tick = 0;
		if (base == 0) {        /* (the game's reverb for the song: SetMusicVariant) */
			Mt32Sysex(INT32_C(0x100001), 3, (void *) (n == 24 ? alt_reverb : reverb));
			SetMusicVolume(n < 60 ? mt32_volume[n] : 180);
		}
		if (!PlaySong(song.data())) {
			fprintf(stderr, "MT-32 song %u: not played\n", base + n);
			continue;
		}
		MusicFlags = 0;
		uint32_t jump[2] = { 0, 0 };
		int jumps = 0, ticks = 0, ended = -1, tracks = TrackCount < TRACKS_SEEN ? TrackCount : TRACKS_SEEN;
		uint8_t *was[TRACKS_SEEN], *loop_was[TRACKS_SEEN];
		for (int t = 0; t < tracks; t++) {
			was[t] = TrackPos[t];
			loop_was[t] = LoopTrackPos[t];
		}
		for (; ticks < MOST_TICKS; ticks++) {
			now_tick = (uint32_t) ticks;
			Mt32Timer();
			MusicTimerHandler();
			int back = 0, marked = 0;
			for (int t = 0; t < tracks; t++) {
				back |= TrackPos[t] < was[t];
				marked |= LoopTrackPos[t] != loop_was[t];
				was[t] = TrackPos[t];
				loop_was[t] = LoopTrackPos[t];
			}
			if (marked && jumps == 0)
				jump[jumps++] = (uint32_t) ticks;
			if (ended < 0 && SongStopped)
				ended = ticks;
			else if (back && jumps == 1) {
				jump[jumps++] = (uint32_t) ticks;
				break;
			}
			if (ended >= 0 && ticks >= ended + TAIL_TICKS)
				break;
		}
		/* (a song that loops: up to its jump back, whose tick's bytes are the loop's start again) */
		uint32_t upto = jumps == 2 ? jump[1] : (uint32_t) ticks, loop;
		if (jumps == 2) {
			std::vector<MidiByte> kept;
			for (const MidiByte &b : midi)
				if (b.tick < upto)
					kept.push_back(b);
			midi.swap(kept);
		}
		std::vector<uint8_t> s = midi_stream(upto, jumps == 2 ? jump[0] : 0xffffffffu, &loop);
		std::vector<uint8_t> &e = entries[base + n];
		e.clear();
		be32(e, jumps == 2 ? loop : 0xffffffffu);
		be32(e, base == 0 ? 0 : 1);
		e.insert(e.end(), s.begin(), s.end());
		printf("MT-32 song %2u: %6.1f s%s, %zu bytes\n", base + n, upto / 60.0,
			jumps == 2 ? " (loops)" : ended >= 0 ? " (ends)" : " (cut)", s.size());
	}
	return 1;
}

static int write_midi_flx(const char *name, const std::vector<std::vector<uint8_t>> &entries)
{
	std::vector<uint8_t> f(0x80, 0);
	uint32_t n = (uint32_t) entries.size();
	memcpy(f.data(), "Ultima VII engine: MIDI", 23);
	f[0x50] = 0x00; f[0x51] = 0x1a; f[0x52] = 0xff; f[0x53] = 0xff;
	for (int i = 0; i < 4; i++)
		f[0x54 + i] = (uint8_t) (n >> 8 * i);
	f.resize(0x80 + 8 * n, 0);
	for (uint32_t i = 0; i < n; i++) {
		uint32_t at = (uint32_t) f.size(), size = (uint32_t) entries[i].size();
		if (size != 0)
			f.insert(f.end(), entries[i].begin(), entries[i].end());
		else
			at = 0;
		for (int b = 0; b < 4; b++) {
			f[0x80 + 8 * i + b] = (uint8_t) (at >> 8 * b);
			f[0x84 + 8 * i + b] = (uint8_t) (size >> 8 * b);
		}
	}
	FILE *o = fopen(name, "wb");
	if (o == NULL)
		return 0;
	fwrite(f.data(), 1, f.size(), o);
	return fclose(o) == 0;
}

static int record_mt32(const char *stat, const char *out)
{
	std::vector<uint8_t> songs = read_all(stat, "MT32MUS.DAT"), voices = read_all(stat, "U7VOICE.FLX");
	std::vector<uint8_t> intro_songs = read_all(stat, "INTRORDM.DAT"), tim = read_all(stat, "U7INTRO.TIM");
	if (songs.size() < 0x80 || voices.size() < 0x88 || intro_songs.size() < 0x80 || tim.size() < 0x88)
		return 0;
	/* record 0: the MT-32's timbre bank */
	std::vector<uint8_t> timbres(voices.begin() + rd32(&voices[0x80]), voices.begin() + rd32(&voices[0x80]) + rd32(&voices[0x84]));
	std::vector<uint8_t> intro_timbres(tim.begin() + rd32(&tim[0x80]), tim.begin() + rd32(&tim[0x80]) + rd32(&tim[0x84]));
	std::vector<std::vector<uint8_t>> entries(128);
	if (!record_mt32_songs(songs, timbres, 0, entries) || !record_mt32_songs(intro_songs, intro_timbres, 64, entries))
		return 0;
	entries[126] = mt32_setup(timbres);
	entries[127] = mt32_setup(intro_timbres);
	char name[1024];
	snprintf(name, sizeof name, "%s/MIDI.FLX", out);
	return write_midi_flx(name, entries);
}

int main(int argc, char **argv)
{
	if (argc == 4 && strcmp(argv[3], "--mt32") == 0)
		return record_mt32(argv[1], argv[2]) ? 0 : 1;
	if (argc != 3) {
		fprintf(stderr, "usage: u7musdro <STATIC dir> <out dir> [--mt32]\n");
		return 2;
	}
	std::vector<uint8_t> songs = read_all(argv[1], "ADLIBMUS.DAT"), voices = read_all(argv[1], "U7VOICE.FLX");
	if (songs.size() < 0x80 || voices.size() < 0x90)
		return 1;
	std::vector<uint8_t> timbres(voices.begin() + rd32(&voices[0x88]),
		voices.begin() + rd32(&voices[0x88]) + rd32(&voices[0x8c]));
	std::vector<uint8_t> intro_songs = read_all(argv[1], "INTROADM.DAT"), tim = read_all(argv[1], "U7INTRO.TIM");
	if (intro_songs.size() < 0x80 || tim.size() < 0x90)
		return 1;
	std::vector<uint8_t> intro_timbres(tim.begin() + rd32(&tim[0x88]), tim.begin() + rd32(&tim[0x88]) + rd32(&tim[0x8c]));
	char name[1024];
	snprintf(name, sizeof name, "%s/index.txt", argv[2]);
	FILE *index = fopen(name, "w");
	if (index == NULL) {
		perror(name);
		return 1;
	}
	if (!record_songs(songs, timbres, 0, 1, argv[2], index)
		|| !record_songs(intro_songs, intro_timbres, 64, 0, argv[2], index)
		|| !record_intro_sfx(intro_timbres, argv[2]))
		return 1;
	fclose(index);
	return 0;
}
