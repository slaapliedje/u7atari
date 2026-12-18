/* u7jaginstall: the Jaguar engine's SD card made from a copy of Ultima VII: The Black Gate.
 *
 *   u7jaginstall [<game folder> [<card folder>]] [--rom <file>] [--speech <pack>] [--tos] [--prg <file>] [--yes]
 *
 * <game folder>: where the game is installed (GOG's, a DOS install, a CD's copy): the folder
 * holding STATIC, or any folder above it. Not given: the usual places are searched.
 * <card folder>: the SD card as it is mounted (a drive letter, a volume), or any folder to make
 * the card's contents in. Not given: asked for.
 *
 * It writes <card>/U7/STATIC (the game's own files, as they are) and <card>/U7/ENGINE (what the
 * engine has made of them once, so the Jaguar does not: the shapes in its own form, the world's
 * fixed objects, a new game's people and things, the sounds and the music rendered and
 * recorded from the original's drivers), and the engine itself, <card>/U7/ULTIMA7.ROM, when the
 * ROM is beside this program (or named with --rom). Saved games on the card (U7/ENGINE/SAVEn.DAT,
 * LAST.DAT) are left as they are. It also writes <card>/U7/ULTIMA7.mrq, the GameDrive menu's
 * cover and picture for the ROM, drawn from the game's own intro and menu pictures. Every file
 * written is read back and compared.
 *
 * --speech: the game's spoken lines (the intro's, the Guardian's, the ending's) taken instead from a
 * pack of the recordings ("U7 HQ Speech.zip", or the folder it was unpacked into; or a speech file
 * holding them as WAV files, "u7hq.spc"; hqspeech.cpp), each lined up with the game's own and as
 * long. A line the pack has not got stays the game's.
 *
 * --tos: also for the engine on the TT and Falcon (U7TOS.PRG): ENGINE/MUSIC.PCM, the songs
 * recorded (tools/musicpcm.c; some 46 MB), as a 68030 cannot run the synth; ENGINE/MIDI.FLX, the
 * songs as the original's MT-32 driver sends them, for an MT-32 or General MIDI synth on the MIDI
 * port (musdro.cpp --mt32); the program itself, <card>/U7/U7TOS.PRG, when it is beside this
 * program (or named with --prg); and U7TOS.INF, its settings, when there is none. Not given and
 * the card not named on the command line: asked.
 *
 * The conversions are the tools' own, linked in as they are (jagdata.c, sfxdro.cpp, musdro.cpp)
 * with adlconvert's renderer; the four packers (sfxpack.py, muspack.py, intropack.py,
 * endpack.py) are done again here, to the byte. Nothing of the game is in this program.
 */
#include <cfenv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <system_error>
#include <vector>

#include "hqspeech.h"
#include "musicpcm.h"

extern "C" {
#include "gtl.h"
#include "import.h"
#include "render.h"
#include "xmidi.h"
int jagdata_main(int argc, char **argv);
}
int sfxdro_main(int argc, char **argv);
int musdro_main(int argc, char **argv);

namespace fs = std::filesystem;
typedef std::vector<uint8_t> Bytes;

#define RATE 15980
#define GAIN 4

[[noreturn]] static void fail(const std::string &why)
{
	std::cerr << "u7jaginstall: " << why << "\n";
	exit(1);
}

static Bytes slurp(const fs::path &p)
{
	std::ifstream f(p, std::ios::binary);
	if (!f)
		fail("cannot read " + p.string());
	return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static void spill(const fs::path &p, const Bytes &d)
{
	std::ofstream f(p, std::ios::binary | std::ios::trunc);
	f.write((const char *) d.data(), (std::streamsize) d.size());
	f.close();
	if (!f)
		fail("cannot write " + p.string() + " (is the card full, or write-protected?)");
}

static std::string upper(std::string s)
{
	for (char &c : s)
		c = (char) toupper((unsigned char) c);
	return s;
}

static uint32_t le32(const uint8_t *p)
{
	return p[0] | p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
}

static void put_le32(Bytes &b, size_t at, uint32_t v)
{
	for (int k = 0; k < 4; k++)
		b[at + k] = (uint8_t) (v >> (8 * k));
}

static void add_be16(Bytes &b, int v)
{
	b.push_back((uint8_t) (v >> 8));
	b.push_back((uint8_t) v);
}

static int clamp16(long v)
{
	return (int) (v < -32768 ? -32768 : v > 32767 ? 32767 : v);
}

/* ---- the packers (engine/tools: the .py ones, to the byte) ---- */

/* A flex file of the engine's: the title, the table (each entry's place, 0 for an empty one
 * unless all are placed, and size), the entries each at a multiple of 8. */
static Bytes flex(const char *title, const std::vector<Bytes> &entries, bool place_empty)
{
	Bytes head(0x80, 0), table, data;
	memcpy(head.data(), title, strlen(title));
	put_le32(head, 0x50, 0xFFFF1A00);
	put_le32(head, 0x54, (uint32_t) entries.size());
	put_le32(head, 0x58, 0xCC);
	size_t at = 0x80 + 8 * entries.size();
	for (const Bytes &e : entries) {
		while ((at + data.size()) % 8)
			data.push_back(0);
		table.resize(table.size() + 8);
		put_le32(table, table.size() - 8, e.empty() && !place_empty ? 0 : (uint32_t) (at + data.size()));
		put_le32(table, table.size() - 4, (uint32_t) e.size());
		data.insert(data.end(), e.begin(), e.end());
	}
	head.insert(head.end(), table.begin(), table.end());
	head.insert(head.end(), data.begin(), data.end());
	return head;
}

/* A recording of the chip's writes (a DRO the tools wrote) rendered as the packers took it from
 * adlconvert's WAV: 15980 Hz, 200 ms more for the notes to die away, the two sides' mean
 * (rounded down, as Python's //). */
static std::vector<int> render(const fs::path &dro)
{
	std::vector<int> mono;
	std::error_code ec;
	if (!fs::exists(dro, ec))
		return mono;
	Bytes d = slurp(dro);
	struct adl_import_options options = { 0 };
	struct adl_stream s;
	struct adl_pcm pcm;
	char err[256];
	std::string name = dro.string();
	if (!adl_import(name.c_str(), d.data(), d.size(), &options, &s, err, sizeof err))
		fail(name + ": " + err);
	if (!adl_render(&s, RATE, 200 * 1000, &pcm))
		fail("out of memory");
	mono.resize(pcm.frames);
	for (size_t i = 0; i < pcm.frames; i++)
		mono[i] = (int) std::floor((pcm.samples[2 * i] + pcm.samples[2 * i + 1]) / 2.0);
	adl_pcm_free(&pcm);
	adl_stream_free(&s);
	return mono;
}

/* an effect at the effects' gain, cut after its last sample above 1/256 of its loudest */
static Bytes effect(const std::vector<int> &mono)
{
	std::vector<int> m(mono.size());
	int loudest = 0;
	for (size_t i = 0; i < mono.size(); i++) {
		m[i] = clamp16((long) mono[i] * GAIN);
		loudest = std::max(loudest, abs(m[i]));
	}
	size_t end = m.size();
	while (end > 0 && abs(m[end - 1]) * 256 <= loudest)
		end--;
	Bytes pcm;
	for (size_t i = 0; i < end; i++)
		add_be16(pcm, m[i]);
	return pcm;
}

static std::vector<std::vector<long>> table(const fs::path &p)
{
	std::vector<std::vector<long>> rows;
	std::ifstream f(p);
	std::string line;
	while (std::getline(f, line)) {
		std::vector<long> row;
		char *q = line.data(), *end;
		for (;;) {
			long v = strtol(q, &end, 10);
			if (end == q)
				break;
			row.push_back(v);
			q = end;
		}
		if (!row.empty())
			rows.push_back(row);
	}
	return rows;
}

static std::string numbered(const char *format, long n)
{
	char name[64];
	snprintf(name, sizeof name, format, n);
	return name;
}

/* sfxpack.py's go_round(): a sound that goes on until stopped (x: 8 s of it) cut to go round, and
 * where it goes on from at its end. The loop whose end is followed by what is most like its
 * start (the least sum of differences; of equals the first), its last samples faded into those
 * before its start. */
static const size_t LOOP_FROMS[] = { 3995, 7990 };
static const size_t LOOP_LEAST = RATE, LOOP_MOST = 2 * RATE, MATCH = 1024, MATCH_STEP = 4, FADE = 512;

static long floor_div(long a, long b)
{
	return a >= 0 ? a / b : -((-a + b - 1) / b);
}

static size_t go_round(std::vector<int> &x)
{
	if (x.size() < LOOP_MOST + MATCH) {
		if (x.size() > LOOP_MOST)
			x.resize(LOOP_MOST);
		return 0;
	}
	bool found = false;
	long best = 0;
	size_t best_start = 0, best_end = 0;
	for (size_t start : LOOP_FROMS)
		for (size_t end = start + LOOP_LEAST; end <= LOOP_MOST; end++) {
			long sad = 0;
			for (size_t i = 0; i < MATCH; i += MATCH_STEP) {
				sad += labs((long) x[end + i] - x[start + i]);
				if (found && sad >= best)
					break;
			}
			if (!found || sad < best) {
				found = true;
				best = sad;
				best_start = start;
				best_end = end;
			}
		}
	std::vector<int> y(x.begin(), x.begin() + (long) best_end);
	for (size_t i = 0; i < FADE; i++)
		y[best_end - FADE + i] = (int) floor_div((long) x[best_end - FADE + i] * (long) (FADE - i)
			+ (long) x[best_start - FADE + i] * (long) i, (long) FADE);
	x = y;
	return best_start;
}

/* sfxpack.py */
static Bytes pack_sounds(const fs::path &work)
{
	std::vector<Bytes> entries;
	std::vector<size_t> loops;
	for (const auto &row : table(work / "index.txt")) {
		long n = row.at(0), ticks = row.at(1), looped = row.at(2);
		std::vector<int> m;
		if (ticks)
			m = render(work / numbered("sfx%03ld.dro", n));
		Bytes pcm;
		size_t start = 0;
		if (looped) {
			if (m.size() > LOOP_MOST + MATCH)
				m.resize(LOOP_MOST + MATCH);
			for (int &v : m)
				v = clamp16((long) v * GAIN);
			start = go_round(m);
			for (int v : m)
				add_be16(pcm, v);
		} else {
			size_t end = 0;
			for (size_t i = 0; i < m.size(); i++)
				if (abs(m[i]) * 256 > 32767 / GAIN)
					end = i + 1;
			for (size_t i = 0; i < end; i++)
				add_be16(pcm, clamp16((long) m[i] * GAIN));
		}
		while ((long) entries.size() < n) {
			entries.push_back(Bytes());
			loops.push_back(0);
		}
		entries.push_back(pcm);
		loops.push_back(start);
	}
	Bytes f = flex("U7 engine sounds 1, 16-bit big-endian at 15980 Hz", entries, false);
	/* each one's loop after them, its place in the header */
	while (f.size() % 8)
		f.push_back(0);
	put_le32(f, 0x5C, (uint32_t) f.size());
	for (size_t v : loops) {
		f.push_back((uint8_t) (v & 255));
		f.push_back((uint8_t) (v >> 8));
	}
	return f;
}

/* muspack.py */
/* (not "Write": the two tools linked in each have a struct of that name, another size, and one
 * program's vector<Write> then served another's: found by the sanitizer, 2026-12-05) */
struct SongWrite { long tick; uint8_t reg, value; };

static std::vector<SongWrite> read_dro(const fs::path &p)
{
	Bytes d = slurp(p);
	if (d.size() < 26 || memcmp(d.data(), "DBRAWOPL", 8) != 0)
		fail(p.string() + ": not a DRO");
	uint8_t shrt = d[23], lng = d[24], ncodes = d[25];
	const uint8_t *codes = d.data() + 26;
	std::vector<SongWrite> writes;
	long ms = 0;
	for (size_t i = 26 + ncodes; i + 1 < d.size(); i += 2) {
		uint8_t c = d[i], v = d[i + 1];
		if (c == shrt)
			ms += v + 1;
		else if (c == lng)
			ms += (v + 1) * 256;
		else
			writes.push_back({ (ms * 60 + 500) / 1000, codes[c], v });
	}
	return writes;
}

static Bytes pack_song(const std::vector<SongWrite> &writes, long ticks, long loop_tick, long *loop_at)
{
	Bytes out;
	long tick = 0;
	size_t k = 0;
	*loop_at = -1;
	while (tick < ticks) {
		if (tick == loop_tick)
			*loop_at = (long) out.size();
		bool any = false;
		while (k < writes.size() && writes[k].tick <= tick) {
			out.push_back(writes[k].reg);
			out.push_back(writes[k].value);
			k++;
			any = true;
		}
		if (any) {
			out.push_back(0xFF);
			tick++;
			continue;
		}
		long n = 1;         /* a run of empty ticks (not past the loop's start) */
		while (tick + n < ticks && n < 255 && tick + n != loop_tick
			&& !(k < writes.size() && writes[k].tick <= tick + n))
			n++;
		if (n > 1) {
			out.push_back(0xFE);
			out.push_back((uint8_t) n);
		} else
			out.push_back(0xFF);
		tick += n;
	}
	out.push_back(0xFD);
	return out;
}

static Bytes song_entry(uint32_t loop, long ticks, const Bytes &stream)
{
	Bytes e;
	for (int k = 3; k >= 0; k--)
		e.push_back((uint8_t) (loop >> (8 * k)));
	for (int k = 3; k >= 0; k--)
		e.push_back((uint8_t) ((uint32_t) ticks >> (8 * k)));
	e.insert(e.end(), stream.begin(), stream.end());
	return e;
}

/* an ending's song: ENDSCORE.XMI's, as the 1991 AIL Ad Lib driver plays it with XMIDI.AD */
static bool ending_song(const fs::path &stat, int song, std::vector<SongWrite> &writes)
{
	std::error_code ec;
	if (!fs::exists(stat / "ENDSCORE.XMI", ec) || !fs::exists(stat / "XMIDI.AD", ec))
		return false;
	Bytes x = slurp(stat / "ENDSCORE.XMI"), b = slurp(stat / "XMIDI.AD");
	struct adl_xmi_options options = { 1, 0, ADL_AIL_1991 };
	struct adl_xmi xmi;
	struct adl_gtl bank;
	struct adl_xmi_report report;
	struct adl_stream s;
	char err[256];
	if (!adl_gtl_parse(b.data(), b.size(), &bank, err, sizeof err))
		fail(std::string("XMIDI.AD: ") + err);
	if (!adl_xmi_parse(x.data(), x.size(), &xmi, err, sizeof err))
		fail(std::string("ENDSCORE.XMI: ") + err);
	if ((size_t) song >= xmi.count)
		fail("ENDSCORE.XMI: too few songs");
	if (!adl_xmi_play(&xmi.songs[song], &bank, &options, &s, &report, err, sizeof err))
		fail(std::string("ENDSCORE.XMI: ") + err);
	for (size_t i = 0; i < s.count; i++)
		writes.push_back({ (long) ((s.writes[i].time * 60 + 500000) / 1000000),
			(uint8_t) (s.writes[i].reg & 0xFF), s.writes[i].value });
	adl_stream_free(&s);
	adl_xmi_free(&xmi);
	adl_gtl_free(&bank);
	return true;
}

static Bytes pack_music(const fs::path &work, const fs::path &stat)
{
	std::vector<Bytes> entries;
	long loop_at;
	for (const auto &row : table(work / "index.txt")) {
		long n = row.at(0), length = row.at(1), loop_start = row.at(2), loop_end = row.at(3);
		std::vector<SongWrite> writes = read_dro(work / numbered("mus%02ld.dro", n));
		long ticks = (length * 60 + 500) / 1000;
		long loop_tick = loop_end ? (loop_start * 60 + 500) / 1000 : -1;
		Bytes stream = pack_song(writes, ticks, loop_tick, &loop_at);
		if (loop_end && loop_at < 0)
			loop_at = 0;
		while ((long) entries.size() < n)
			entries.push_back(Bytes());
		entries.push_back(song_entry(loop_at < 0 ? 0xFFFFFFFFu : (uint32_t) (8 + loop_at), ticks, stream));
	}
	for (int k = 0; k < 2; k++) {
		std::vector<SongWrite> writes;
		if (!ending_song(stat, 3 + k, writes))
			break;
		long ticks = (writes.empty() ? 0 : writes.back().tick) + 60;   /* (a second for the chip's release) */
		Bytes stream = pack_song(writes, ticks, -1, &loop_at);
		while (entries.size() <= (size_t) (70 + k))
			entries.push_back(Bytes());
		entries[70 + k] = song_entry(0xFFFFFFFFu, ticks, stream);
	}
	return flex("U7 engine music 1, AdLib writes at 60 Hz", entries, false);
}

/* A Creative Voice file's sound (8-bit unsigned, at the rate its time constant gives) at
 * 15980 Hz by straight lines, 16-bit big-endian at full scale: its blocks from byte at on (all
 * of them, or the first alone as intropack.py takes it). */
/* a Creative Voice file's 8-bit samples (from its block at at, only that one if first_alone) */
static Bytes voc_samples(const uint8_t *v, size_t size, size_t at, bool first_alone, const std::string &what, double &rate)
{
	if (size < 26 || memcmp(v, "Creative Voice File\x1a", 20) != 0)
		fail(what + ": not a Creative Voice file");
	Bytes src;
	rate = 0;
	while (at + 4 <= size && v[at] != 0) {
		size_t n = v[at + 1] | v[at + 2] << 8 | (size_t) v[at + 3] << 16;
		if (v[at] == 1) {
			if (v[at + 5] != 0)
				fail(what + ": packed sound");
			rate = 1000000.0 / (256 - v[at + 4]);
			src.insert(src.end(), v + at + 6, v + std::min(size, at + 4 + n));
		} else if (v[at] == 2)
			src.insert(src.end(), v + at + 4, v + std::min(size, at + 4 + n));
		else if (first_alone)
			fail(what + ": its first block is not sound data");
		at += 4 + n;
		if (first_alone)
			break;
	}
	if (rate == 0)
		fail(what + ": no sound in it");
	return src;
}

/* ---- the speech pack's lines (--speech) in place of the game's ---- */

static int hq_used, hq_lines;
static std::vector<std::string> hq_missed;

/* line (named for the messages) from the pack, where (and also) in its path, lined up with the
 * game's samples src at rate, made at out_rate: empty when the pack has not got it */
static std::vector<float> hq_line(const std::string &name, const char *where, const char *also, bool backwards,
	const Bytes &src, double rate, double out_rate)
{
	if (!hq::active())
		return {};
	std::vector<float> orig(src.size());
	for (size_t i = 0; i < src.size(); i++)
		orig[i] = (float) (src[i] - 128) / 128.0f;
	std::vector<float> x = hq::line(where, also, backwards, orig, rate, out_rate);
	hq_lines++;
	if (x.empty())
		hq_missed.push_back(name);
	else
		hq_used++;
	return x;
}

/* the speech line made for the engine (as voice's: 16-bit big-endian at RATE) */
static Bytes hq_voice(const std::vector<float> &x)
{
	Bytes out;
	out.reserve(2 * x.size());
	for (float s : x)
		add_be16(out, clamp16(std::lround(s * 32768.0f)));
	return out;
}

/* where the pack has game speech line n (U7SPEECH.SPC's entry): 30, the backwards one, is the
 * forward reading turned round (the pack's "backwards" cut is another take) */
static void hq_where(int n, std::string &where, const char *&also, bool &backwards)
{
	also = nullptr;
	backwards = false;
	if (n == 30) {
		where = "03_Alternate_Edits/SPC_30_";
		also = "Forward";
		backwards = true;
	} else
		where = numbered("01_Matched/SPC_%02ld_", n);
}

/* U7SPEECH.SPC with the pack's lines in it: each 8-bit at 11111 Hz (a little more than the
 * game's 9615, and still in the GameDrive's room for it), as long as the game's */
static Bytes hq_speech_file(const Bytes &spc)
{
	if (spc.size() < 0x80)
		fail("U7SPEECH.SPC: too short");
	uint32_t count = le32(&spc[0x54]);
	if (spc.size() < 0x80 + 8ull * count)
		fail("U7SPEECH.SPC: too short");
	Bytes out(spc.begin(), spc.begin() + 0x80 + 8 * count);
	for (uint32_t n = 0; n < count; n++) {
		uint32_t at = le32(&spc[0x80 + 8 * n]), size = le32(&spc[0x84 + 8 * n]);
		if (size == 0 || (size_t) at + size > spc.size()) {
			put_le32(out, 0x80 + 8 * n, 0);
			put_le32(out, 0x84 + 8 * n, 0);
			continue;
		}
		Bytes e(spc.begin() + at, spc.begin() + at + size);
		if (size > 33 && e[26] == 1 && e[31] == 0) {
			double rate;
			Bytes src = voc_samples(e.data(), e.size(), 26, true, "U7SPEECH.SPC", rate);
			std::string where;
			const char *also;
			bool backwards;
			hq_where((int) n, where, also, backwards);
			std::vector<float> x = hq_line(numbered("speech %ld", n), where.c_str(), also, backwards, src, rate,
				1000000.0 / 90);
			if (!x.empty()) {
				e.resize(26);
				size_t len = x.size() + 2;
				for (uint8_t b : { (uint8_t) 1, (uint8_t) len, (uint8_t) (len >> 8), (uint8_t) (len >> 16),
					(uint8_t) (256 - 90), (uint8_t) 0 })
					e.push_back(b);
				for (float s : x)
					e.push_back((uint8_t) std::max(0L, std::min(255L, std::lround(s * 128.0f) + 128)));
				e.push_back(0);
			}
		}
		while (out.size() % 4)
			out.push_back(0);
		put_le32(out, 0x80 + 8 * n, (uint32_t) out.size());
		put_le32(out, 0x84 + 8 * n, (uint32_t) e.size());
		out.insert(out.end(), e.begin(), e.end());
	}
	return out;
}

static Bytes voice(const uint8_t *v, size_t size, size_t at, bool first_alone, const std::string &what)
{
	double rate;
	Bytes src = voc_samples(v, size, at, first_alone, what, rate);
	std::fesetround(FE_TONEAREST);      /* (halves to the even one, as Python's round) */
	size_t n = (size_t) (src.size() * (double) RATE / rate);
	Bytes out;
	out.reserve(2 * n);
	for (size_t i = 0; i < n; i++) {
		double p = i * rate / RATE;
		size_t k = (size_t) p;
		double f = p - (double) k;
		int a = src[k] - 128, b = (k + 1 < src.size() ? src[k + 1] : 128) - 128;
		add_be16(out, clamp16((long) std::nearbyint((a + (b - a) * f) * 256)));
	}
	return out;
}

/* intropack.py */
static Bytes pack_intro(const fs::path &work, const fs::path &stat)
{
	std::vector<Bytes> entries(9);
	for (const auto &row : table(work / "isfx.txt"))
		if (row.at(0) < 8)
			entries[row.at(0)] = effect(render(work / numbered("isfx%ld.dro", row.at(0))));
	Bytes d = slurp(stat / "INTROSND.DAT");
	if (d.size() < 26)
		fail("INTROSND.DAT: not a Creative Voice file");
	double rate;
	Bytes src = voc_samples(d.data(), d.size(), d[20] | d[21] << 8, true, "INTROSND.DAT", rate);
	std::vector<float> x = hq_line("the intro's speech", "01_Matched/INTRO_", nullptr, false, src, rate, RATE);
	entries[8] = x.empty() ? voice(d.data(), d.size(), d[20] | d[21] << 8, true, "INTROSND.DAT") : hq_voice(x);
	return flex("U7 engine intro 1, 16-bit big-endian at 15980 Hz", entries, false);
}

/* endpack.py */
static Bytes pack_ending(const fs::path &work, const fs::path &stat)
{
	Bytes d = slurp(stat / "ENDGAME.DAT"), spc = slurp(stat / "U7SPEECH.SPC");
	if (d.size() < 12 || memcmp(d.data(), "FORM", 4) != 0 || memcmp(d.data() + 8, "ENDG", 4) != 0)
		fail("ENDGAME.DAT: not the ending's sounds");
	std::map<std::string, std::pair<size_t, size_t>> lines;
	for (size_t p = 12; p + 8 <= d.size(); ) {
		size_t size = (size_t) d[p + 4] << 24 | d[p + 5] << 16 | d[p + 6] << 8 | d[p + 7];
		if (memcmp(d.data() + p, "VOCF", 4) == 0 && size >= 8 && p + 8 + size <= d.size()) {
			std::string name((const char *) d.data() + p + 8, 8);
			lines[name.c_str()] = { p + 16, size - 8 };
		}
		p += 8 + size + (size & 1);
	}
	std::vector<Bytes> entries;
	for (const char *name : { "voc1", "voc2", "voc3" }) {
		if (!lines.count(name))
			fail(std::string("ENDGAME.DAT: no ") + name);
		double rate;
		const uint8_t *v = d.data() + lines[name].first;
		Bytes src = voc_samples(v, lines[name].second, 26, false, name, rate);
		std::vector<float> x = hq_line(std::string("the ending's ") + name,
			numbered("01_Matched/ENDGAME_VOC%ld_", name[3] - '0').c_str(), nullptr, false, src, rate, RATE);
		entries.push_back(x.empty() ? voice(v, lines[name].second, 26, false, name) : hq_voice(x));
	}
	for (int n : { 21, 30 }) {
		if (spc.size() < 0x80 + 8u * (n + 1))
			fail("U7SPEECH.SPC: too short");
		uint32_t at = le32(&spc[0x80 + 8 * n]), size = le32(&spc[0x84 + 8 * n]);
		if ((size_t) at + size > spc.size())
			fail("U7SPEECH.SPC: too short");
		double rate;
		std::string where;
		const char *also;
		bool backwards;
		hq_where(n, where, also, backwards);
		Bytes src = voc_samples(spc.data() + at, size, 26, false, "U7SPEECH.SPC", rate);
		std::vector<float> x = hq_line(numbered("the ending's speech %ld", n), where.c_str(), also, backwards, src,
			rate, RATE);
		entries.push_back(x.empty() ? voice(spc.data() + at, size, 26, false, "U7SPEECH.SPC") : hq_voice(x));
	}
	entries.push_back(effect(render(work / "isfx9.dro")));      /* the main menu's thunder */
	return flex("U7 engine ending 1, 16-bit big-endian at 15980 Hz", entries, true);
}

/* ---- the game's files found ---- */

/* the entry of dir called name, whatever its case (a DOS game's files, copied about) */
static fs::path entry(const fs::path &dir, const std::string &name)
{
	std::error_code ec;
	if (fs::exists(dir / name, ec))
		return dir / name;
	for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
		it.increment(ec))
		if (upper(it->path().filename().string()) == name)
			return it->path();
	return fs::path();
}

static bool is_static(const fs::path &dir)
{
	return !entry(dir, "SHAPES.VGA").empty() && !entry(dir, "U7CHUNKS").empty()
		&& !entry(dir, "USECODE").empty() && !entry(dir, "INITGAME.DAT").empty();
}

/* The game's STATIC folder in or under root (not deeper than depth). Serpent Isle's is passed
 * by: it has no INTROPAL.DAT. */
static fs::path find_static(const fs::path &root, int depth)
{
	std::error_code ec;
	if (!fs::is_directory(root, ec))
		return fs::path();
	fs::path s = entry(root, "STATIC");
	if (!s.empty() && is_static(s) && !entry(s, "INTROPAL.DAT").empty())
		return s;
	if (upper(root.filename().string()) == "STATIC" && is_static(root) && !entry(root, "INTROPAL.DAT").empty())
		return root;
	if (depth == 0)
		return fs::path();
	for (fs::directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
		it.increment(ec)) {
		std::error_code e2;
		if (!it->is_directory(e2) || it->is_symlink(e2))
			continue;
		fs::path found = find_static(it->path(), depth - 1);
		if (!found.empty())
			return found;
	}
	return fs::path();
}

/* where GOG, Steam and a DOS install usually put it */
static std::vector<fs::path> usual_places()
{
	std::vector<fs::path> v;
#ifdef _WIN32
	for (char drive = 'C'; drive <= 'F'; drive++) {
		std::string d(1, drive);
		for (const char *p : { ":\\GOG Games", ":\\Program Files (x86)\\GOG Galaxy\\Games", ":\\Program Files\\GOG Galaxy\\Games",
			":\\Program Files (x86)\\GOG.com", ":\\Program Files (x86)\\Steam\\steamapps\\common",
			":\\Program Files\\Steam\\steamapps\\common", ":\\SteamLibrary\\steamapps\\common",
			":\\Program Files (x86)\\Origin Games", ":\\Program Files\\EA Games", ":\\ULTIMA7", ":\\U7",
			":\\GAMES\\ULTIMA7", ":\\DOSGAMES" })
			v.push_back(d + p);
	}
#else
	const char *home = getenv("HOME");
	std::string h = home ? home : ".";
	for (const char *p : { "/GOG Games", "/Games/Heroic", "/Games", "/.steam/steam/steamapps/common",
		"/.local/share/Steam/steamapps/common", "/.var/app/com.valvesoftware.Steam/data/Steam/steamapps/common",
		"/Library/Application Support/Steam/steamapps/common", "/Library/Application Support/GOG.com",
		"/.exult", "/.dosbox", "/dosbox", "/DOSGAMES", "/Applications" })
		v.push_back(h + p);
	v.push_back("/Applications");
#endif
	return v;
}

/* ---- the card written ---- */

/* ---- the GameDrive menu's entry for the ROM (ULTIMA7.mrq), drawn from the game's own pictures ----
 * The menu shows the .mrq beside a ROM of the same name: "MQ", two zeros, the title (48 bytes),
 * developer (24), publisher (24) and year (14), each padded with zeros, then an 88x124 cover and
 * an 88x56 picture, each pixel the Jaguar's 16-bit colour (red 5, blue 5, green 6), high byte
 * first. The cover: the intro's title over its moongate; the picture: the main menu's screen. */

struct Picture {
	int w = 0, h = 0;
	std::vector<uint8_t> rgb;
	Picture(int w_, int h_) : w(w_), h(h_), rgb((size_t) w_ * h_ * 3, 0) {}
};

static Bytes flex_entry(const Bytes &f, int n)
{
	if (f.size() < 0x88 + 8 * (size_t) n + 8 || n >= (int) le32(&f[0x54]))
		return Bytes();
	uint32_t at = le32(&f[0x80 + 8 * n]), size = le32(&f[0x84 + 8 * n]);
	if (at > f.size() || size > f.size() - at)
		return Bytes();
	return Bytes(f.begin() + at, f.begin() + at + size);
}

static int le16s(const Bytes &b, size_t at)
{
	return (int16_t) (b[at] | b[at + 1] << 8);
}

/* frame 0 of a shape drawn with its hot spot at hx, hy; false if it is not a shape of runs */
static bool draw_shape(Picture &p, const uint8_t pal[768], const Bytes &s, int hx, int hy)
{
	if (s.size() < 16)
		return false;
	size_t at = le32(&s[4]);
	if (at + 8 > s.size())
		return false;
	size_t q = at + 8;          /* (the runs' places are from the hot spot) */
	auto put = [&](int x, int y, uint8_t c) {
		x += hx, y += hy;
		if (x >= 0 && y >= 0 && x < p.w && y < p.h)
			for (int i = 0; i < 3; i++)
				p.rgb[((size_t) y * p.w + x) * 3 + i] = pal[c * 3 + i];
	};
	for (;;) {
		if (q + 2 > s.size())
			return false;
		int bd = s[q] | s[q + 1] << 8, n = bd >> 1;
		q += 2;
		if (bd == 0)
			return true;
		if (q + 4 > s.size())
			return false;
		int x = le16s(s, q), y = le16s(s, q + 2);
		q += 4;
		if (!(bd & 1)) {
			if (q + n > s.size())
				return false;
			for (int i = 0; i < n; i++)
				put(x + i, y, s[q + i]);
			q += n;
			continue;
		}
		while (n > 0) {
			if (q >= s.size())
				return false;
			int c = s[q++], k = c >> 1;
			if (k == 0 || q + ((c & 1) ? 1 : k) > s.size())
				return false;
			for (int i = 0; i < k; i++)
				put(x++, y, (c & 1) ? s[q] : s[q + i]);
			q += (c & 1) ? 1 : k;
			n -= k;
		}
	}
}

/* sw x sh of p from sx, sy onto d's dw x dh at dx, dy, each pixel the mean of those it covers */
static void scale_into(const Picture &p, int sx, int sy, int sw, int sh, Picture &d, int dx, int dy, int dw, int dh)
{
	for (int y = 0; y < dh; y++)
		for (int x = 0; x < dw; x++) {
			int x0 = sx + x * sw / dw, x1 = std::max(x0 + 1, sx + (x + 1) * sw / dw);
			int y0 = sy + y * sh / dh, y1 = std::max(y0 + 1, sy + (y + 1) * sh / dh);
			long sum[3] = { 0, 0, 0 }, n = 0;
			for (int v = y0; v < y1 && v < p.h; v++)
				for (int u = x0; u < x1 && u < p.w; u++, n++)
					for (int i = 0; i < 3; i++)
						sum[i] += p.rgb[((size_t) v * p.w + u) * 3 + i];
			if (n && dx + x < d.w && dy + y < d.h)
				for (int i = 0; i < 3; i++)
					d.rgb[((size_t) (dy + y) * d.w + dx + x) * 3 + i] = (uint8_t) (sum[i] / n);
		}
}

/* INTROPAL.DAT's palette n, 8 bits a colour */
static bool intro_palette(const Bytes &f, int n, uint8_t pal[768])
{
	Bytes e = flex_entry(f, n);
	if (e.size() != 1536)
		return false;
	for (int k = 0; k < 768; k++)
		pal[k] = (uint8_t) ((e[2 * k] & 63) * 255 / 63);
	return true;
}

static Bytes menu_entry(const fs::path &stat)
{
	Bytes pals = slurp(stat / "INTROPAL.DAT"), ends = slurp(stat / "ENDSHAPE.FLX"), main = slurp(stat / "MAINSHP.FLX");
	uint8_t title_pal[768], gate_pal[768], menu_pal[768];
	if (!intro_palette(pals, 4, title_pal) || !intro_palette(pals, 5, gate_pal) || !intro_palette(pals, 6, menu_pal))
		return Bytes();
	/* the moongate: the stones' four quarters, then the trees either side, about its middle */
	Picture gate(320, 200), title(300, 54), menu(320, 200);
	for (int n : { 2, 3, 4, 5, 0, 1 })
		if (!draw_shape(gate, gate_pal, flex_entry(ends, n), 160, 100))
			return Bytes();
	if (!draw_shape(title, title_pal, flex_entry(ends, 13), 150, 24) || !draw_shape(menu, menu_pal, flex_entry(main, 2), 0, 0))
		return Bytes();
	Picture cover(88, 124), shot(88, 56);
	scale_into(title, 0, 0, 300, 54, cover, 2, 2, 84, 15);
	scale_into(gate, 75, 0, 170, 200, cover, 0, 20, 88, 104);
	scale_into(menu, 0, 0, 320, 200, shot, 0, 0, 88, 56);

	Bytes m = { 'M', 'Q', 0, 0 };
	auto text = [&](const char *s, size_t n) {
		size_t l = std::min(strlen(s), n - 1);
		m.insert(m.end(), s, s + l);
		m.insert(m.end(), n - l, 0);
	};
	text("Ultima VII: The Black Gate", 48);
	text("Origin Systems", 24);
	text("Origin Systems", 24);
	text("1992", 14);
	for (const Picture *p : { &cover, &shot })
		for (size_t k = 0; k < p->rgb.size(); k += 3) {
			int r = p->rgb[k], g = p->rgb[k + 1], b = p->rgb[k + 2];
			add_be16(m, (r >> 3) << 11 | (b >> 3) << 6 | g >> 2);
		}
	return m;
}

static uint64_t written, checked_files;

/* a file onto the card, read back and compared */
static void card_file(const fs::path &to, const Bytes &d)
{
	spill(to, d);
	if (slurp(to) != d)
		fail(to.string() + " did not read back as written: the card may be failing");
	written += d.size();
	checked_files++;
}

static std::string ask(const std::string &what)
{
	std::string line;
	std::cout << what << std::flush;
	if (!std::getline(std::cin, line))
		fail("nothing to go on");
	while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '"'))
		line.pop_back();
	while (!line.empty() && (line.front() == ' ' || line.front() == '"'))
		line.erase(line.begin());
	return line;
}

static void usage()
{
	std::cerr << "usage: u7jaginstall [<game folder> [<card folder>]] [--rom <file>] [--speech <pack>] [--tos] [--prg <file>] [--yes]\n"
		"  <game folder>  where Ultima VII: The Black Gate is installed (the folder holding STATIC,\n"
		"                 or one above it); searched for in the usual places when not given\n"
		"  <card folder>  the GameDrive's SD card as mounted (or any folder); asked for when not given\n"
		"  --rom <file>   the engine's ROM (default: U7ENGINE.ROM or ULTIMA7.ROM beside this program)\n"
		"  --speech <pack>  the Guardian's lines from a speech pack (a zip of the recordings, as\n"
		"                 \"U7 HQ Speech.zip\", or the folder it was unpacked into, or u7hq.spc) in place\n"
		"                 of the game's\n"
		"  --tos          also for the TT and Falcon: U7TOS.PRG, its music (46 MB) and U7TOS.INF\n"
		"  --prg <file>   with --tos, the program (default: U7TOS.PRG beside this program)\n"
		"  --yes          do not ask before writing\n";
	exit(2);
}

int main(int argc, char **argv)
{
	std::vector<std::string> names;
	fs::path rom, speech, prg;
	bool yes = false, asked = false, tos = false;

	for (int i = 1; i < argc; i++) {
		std::string a = argv[i];
		if (a == "--rom" && i + 1 < argc)
			rom = argv[++i];
		else if (a == "--speech" && i + 1 < argc)
			speech = argv[++i];
		else if (a == "--yes")
			yes = true;
		else if (a == "--tos")
			tos = true;
		else if (a == "--prg" && i + 1 < argc)
			prg = argv[++i], tos = true;
		else if (a.size() > 1 && a[0] == '-' && a[1] == '-')
			usage();
		else
			names.push_back(a);
	}
	if (names.size() > 2)
		usage();
	std::cout << "Ultima VII for the Atari Jaguar, TT and Falcon: the game's U7 folder\n\n";

	/* the game */
	fs::path stat;
	if (!names.empty()) {
		stat = find_static(names[0], 4);
		if (stat.empty())
			fail("no copy of The Black Gate in " + names[0] + " (a STATIC folder holding SHAPES.VGA, U7CHUNKS, "
				"USECODE, INITGAME.DAT and INTROPAL.DAT)");
	} else {
		for (const fs::path &p : usual_places())
			if (!(stat = find_static(p, 4)).empty())
				break;
		while (stat.empty()) {
			asked = true;
			std::string s = ask("Where is Ultima VII: The Black Gate installed?\n(the folder of GOG's install, "
				"of a DOS install, or a copy of the CD)\n> ");
			if (s.empty())
				continue;
			if ((stat = find_static(s, 4)).empty())
				std::cout << "No copy of the game there (no STATIC folder holding SHAPES.VGA).\n\n";
		}
	}
	std::cout << "The game: " << stat.parent_path().string() << "\n";

	/* the ROM */
	if (rom.empty()) {
		std::error_code ec;
		fs::path beside = fs::absolute(fs::path(argv[0]), ec).parent_path();
		for (const char *n : { "U7ENGINE.ROM", "ULTIMA7.ROM", "U7ENGINE.rom" })
			if (fs::exists(beside / n, ec)) {
				rom = beside / n;
				break;
			}
	} else {
		std::error_code ec;
		if (!fs::is_regular_file(rom, ec))
			fail("no ROM at " + rom.string());
	}

	/* the TT and Falcon: asked when not said and the card not named */
	if (!tos && !yes && names.size() < 2) {
		std::string s = ask("\nAlso for an Atari TT or Falcon (U7TOS.PRG and its music, 46 MB more)? (y/n) ");
		tos = !s.empty() && (s[0] == 'y' || s[0] == 'Y');
		asked = true;
	}
	if (tos && prg.empty()) {
		std::error_code ec;
		fs::path beside = fs::absolute(fs::path(argv[0]), ec).parent_path();
		for (const char *n : { "U7TOS.PRG", "u7tos.prg", "U7TOS.prg" })
			if (fs::exists(beside / n, ec)) {
				prg = beside / n;
				break;
			}
	} else if (tos) {
		std::error_code ec;
		if (!fs::is_regular_file(prg, ec))
			fail("no program at " + prg.string());
	}

	/* the speech pack */
	if (!speech.empty()) {
		std::string why;
		if (!hq::open(speech, why))
			fail("the speech pack " + speech.string() + ": " + why);
	}

	/* the card */
	fs::path card;
	if (names.size() == 2)
		card = names[1];
	while (card.empty()) {
		asked = true;
		std::string s = ask(tos ? "\nWhere should the U7 folder go? (the GameDrive's SD card, the Atari's drive, or any folder to\n"
			"copy to it later; a drive letter or folder, as E:\\ or /media/you/CARD)\n> "
			: "\nWhere is the GameDrive's SD card? (its drive letter or folder, as E:\\ or /media/you/CARD)\n> ");
		std::error_code ec;
		if (!s.empty() && fs::is_directory(s, ec))
			card = s;
		else if (!s.empty())
			std::cout << "No such folder.\n";
	}
	{
		std::error_code ec;
		fs::create_directories(card, ec);
		if (!fs::is_directory(card, ec))
			fail("no folder at " + card.string());
		fs::space_info room = fs::space(card, ec);
		if (!ec && room.available < (tos ? 128ull : 64ull) << 20)
			fail(tos ? "the card has less than 128 MB free (the game takes 105 MB with the TT and Falcon's music)"
				: "the card has less than 64 MB free (the game takes 55 MB)");
	}
	std::cout << "The card: " << card.string() << "\n";
	std::cout << "The engine's ROM: " << (rom.empty() ? "none beside this program (the data alone will be written)" : rom.string())
		<< "\n";
	if (tos)
		std::cout << "The TT and Falcon's program: " << (prg.empty() ? "none beside this program (its data alone will be written)"
			: prg.string()) << "\n";
	if (!speech.empty())
		std::cout << "The speech: " << speech.string() << "\n";
	std::cout << "\n";
	if (!yes && !asked) {
		std::string s = ask("Write the game to " + (card / "U7").string() + "? (y/n) ");
		if (s.empty() || (s[0] != 'y' && s[0] != 'Y'))
			return 1;
	}

	/* a working copy, its names in capitals as the tools and the engine open them */
	std::error_code ec;
	fs::path work = fs::temp_directory_path(ec) / ("u7jaginstall-" + std::to_string((unsigned long) time(nullptr)));
	fs::remove_all(work, ec);
	fs::create_directories(work / "data" / "STATIC", ec);
	fs::create_directories(work / "data" / "ENGINE", ec);
	fs::create_directories(work / "sfx", ec);
	fs::create_directories(work / "mus", ec);
	if (ec)
		fail("no room to work in " + work.string());
	std::cout << "Reading the game's files...\n";
	std::vector<std::string> statics;
	for (fs::directory_iterator it(stat, ec), end; !ec && it != end; it.increment(ec)) {
		std::error_code e2;
		if (!it->is_regular_file(e2))
			continue;
		std::string n = upper(it->path().filename().string());
		spill(work / "data" / "STATIC" / n, slurp(it->path()));
		statics.push_back(n);
	}
	std::sort(statics.begin(), statics.end());
	fs::path ws = work / "data" / "STATIC";
	for (const char *n : { "ADLIBSFX.DAT", "ADLIBMUS.DAT", "U7VOICE.FLX", "INTROADM.DAT", "U7INTRO.TIM", "INTROSND.DAT",
		"ENDGAME.DAT", "U7SPEECH.SPC", "ENDSHAPE.FLX", "MAINSHP.FLX", "FONTS.VGA", "FACES.VGA", "GUMPS.VGA",
		"SPRITES.VGA", "PALETTES.FLX", "TEXT.FLX", "U7MAP" })
		if (!fs::exists(ws / n, ec))
			fail(std::string("the game's STATIC folder has no ") + n + ": not a whole copy of The Black Gate");

	/* the conversions */
	std::string data = (work / "data").string(), engine = (work / "data" / "ENGINE").string(), stat_s = ws.string();
	std::string sfx = (work / "sfx").string(), mus = (work / "mus").string();
	std::cout << "Converting the shapes and the world (a few seconds)...\n" << std::flush;
	{
		char a0[] = "u7jagdata";
		char *av[] = { a0, data.data(), engine.data(), nullptr };
		if (jagdata_main(3, av) != 0)
			fail("the shapes could not be converted");
	}
	std::cout << "Recording and rendering the sounds...\n" << std::flush;
	{
		char a0[] = "u7sfxdro";
		char *av[] = { a0, stat_s.data(), sfx.data(), nullptr };
		if (sfxdro_main(3, av) != 0)
			fail("the sounds could not be recorded");
		spill(work / "data" / "ENGINE" / "SFX.FLX", pack_sounds(work / "sfx"));
	}
	std::cout << "Recording the music, the intro's and the ending's sounds...\n" << std::flush;
	{
		char a0[] = "u7musdro";
		char *av[] = { a0, stat_s.data(), mus.data(), nullptr };
		if (musdro_main(3, av) != 0)
			fail("the music could not be recorded");
		spill(work / "data" / "ENGINE" / "MUSIC.FLX", pack_music(work / "mus", ws));
		if (tos) {
			std::cout << "Recording the songs for the TT and Falcon...\n" << std::flush;
			Bytes flx = slurp(work / "data" / "ENGINE" / "MUSIC.FLX");
			uint8_t *pcm = nullptr;
			long n = music_pcm(flx.data(), (long) flx.size(), &pcm);
			if (n < 0)
				fail("the songs could not be recorded");
			spill(work / "data" / "ENGINE" / "MUSIC.PCM", Bytes(pcm, pcm + n));
			free(pcm);
			char a1[] = "--mt32";
			char *mv[] = { a0, stat_s.data(), mus.data(), a1, nullptr };
			if (musdro_main(4, mv) != 0)
				fail("the songs could not be recorded for MIDI");
			spill(work / "data" / "ENGINE" / "MIDI.FLX", slurp(work / "mus" / "MIDI.FLX"));
		}
		spill(work / "data" / "ENGINE" / "INTRO.FLX", pack_intro(work / "mus", ws));
		spill(work / "data" / "ENGINE" / "ENDING.FLX", pack_ending(work / "mus", ws));
	}
	if (hq::active()) {
		std::cout << "Making the speech from the pack...\n" << std::flush;
		spill(ws / "U7SPEECH.SPC", hq_speech_file(slurp(ws / "U7SPEECH.SPC")));
		std::cout << "  " << hq_used << " of " << hq_lines << " spoken lines from the pack";
		for (size_t i = 0; i < hq_missed.size(); i++)
			std::cout << (i ? ", " : " (the game's own: ") << hq_missed[i];
		std::cout << (hq_missed.empty() ? "" : ")") << "\n";
	}

	/* onto the card */
	std::cout << "Writing the card...\n" << std::flush;
	fs::create_directories(card / "U7" / "STATIC", ec);
	fs::create_directories(card / "U7" / "ENGINE", ec);
	fs::create_directories(card / "U7" / "GAMEDAT", ec);
	if (!fs::is_directory(card / "U7" / "ENGINE", ec))
		fail("cannot make " + (card / "U7").string() + " (is the card write-protected?)");
	for (const std::string &n : statics)
		card_file(card / "U7" / "STATIC" / n, slurp(ws / n));
	for (fs::directory_iterator it(work / "data" / "ENGINE", ec), end; !ec && it != end; it.increment(ec))
		card_file(card / "U7" / "ENGINE" / it->path().filename(), slurp(it->path()));
	if (!rom.empty())
		card_file(card / "U7" / "ULTIMA7.ROM", slurp(rom));
	if (tos && !prg.empty())
		card_file(card / "U7" / "U7TOS.PRG", slurp(prg));
	if (tos && !fs::exists(card / "U7" / "U7TOS.INF", ec)) {
		static const char inf[] =
			"# U7TOS.PRG's settings (a line starting # is a note)\r\n"
			"#\r\n"
			"# music: adlib (the recorded AdLib songs, on DMA sound), mt32 (a Roland MT-32,\r\n"
			"# CM-32L or compatible on the MIDI port) or gm (a General MIDI synth there)\r\n"
			"music adlib\r\n"
			"#\r\n"
			"# controls (a Falcon): auto (a Jaguar pad in port A or the mouse, whichever was\r\n"
			"# used last), pad or mouse. A TT always plays by the mouse.\r\n"
			"controls auto\r\n"
			"#\r\n"
			"# scanlines (a TT): on draws each line once with a black line under it, faster\r\n"
			"# and like a CRT's scanlines; off shows each line twice\r\n"
			"scanlines off\r\n";
		card_file(card / "U7" / "U7TOS.INF", Bytes(inf, inf + sizeof inf - 1));
	}
	{
		Bytes m = menu_entry(ws);
		if (m.size() == 31794)
			card_file(card / "U7" / "ULTIMA7.mrq", m);
		else
			std::cout << "(The GameDrive menu's picture could not be drawn from this copy's files: none written.)\n";
	}
	fs::remove_all(work, ec);
	std::cout << "\nDone: " << checked_files << " files, " << (written >> 20) << " MB, each read back and compared.\n";
	if (rom.empty())
		std::cout << "Copy the engine's ROM into the card's U7 folder, ";
	else
		std::cout << "Eject the card, ";
	std::cout << "put the card in the GameDrive and start U7/ULTIMA7.ROM from its menu.\n";
	if (tos)
		std::cout << "On a TT or Falcon: the U7 folder on its drive, start U7/U7TOS.PRG"
			<< (prg.empty() ? " (copy U7TOS.PRG into the U7 folder first)" : "") << "; settings in U7/U7TOS.INF.\n";
	if (asked)
		ask("\n(Enter to close) ");
	return 0;
}
