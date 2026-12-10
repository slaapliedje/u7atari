/* hqspeech: the game's spoken lines taken from a speech pack (hqspeech.h).
 *
 * A pack's recordings are a tape's: 48 kHz stereo, a little silence before and after each
 * line, and the intro's read a shade faster than the game's. Each is lined up with the game's
 * own line by their loudness (sampled 200 times a second): where it starts, and for a long line
 * where its end is too, which gives its speed. One that does not match well is not used. */
#include "hqspeech.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <system_error>

namespace fs = std::filesystem;

namespace {

typedef std::vector<uint8_t> Bytes;

/* ---- inflate (RFC 1951), for the zip ---- */

struct Bits {
	const uint8_t *p;
	size_t n, at;
	uint32_t buf;
	int have;
	bool bad;

	uint32_t get(int k)
	{
		while (have < k) {
			if (at >= n) {
				bad = true;
				return 0;
			}
			buf |= (uint32_t) p[at++] << have;
			have += 8;
		}
		uint32_t v = buf & ((1u << k) - 1);
		buf >>= k;
		have -= k;
		return v;
	}
};

/* a canonical code: how many codes of each length, the symbols in code order */
struct Huff {
	short count[16];
	short sym[320];
};

static bool build(Huff &h, const uint8_t *len, int n)
{
	short offs[16];

	memset(h.count, 0, sizeof h.count);
	for (int i = 0; i < n; i++)
		h.count[len[i]]++;
	h.count[0] = 0;
	int left = 1;
	for (int l = 1; l < 16; l++) {
		left = 2 * left - h.count[l];
		if (left < 0)
			return false;           /* (more codes than there is room for) */
	}
	offs[1] = 0;
	for (int l = 1; l < 15; l++)
		offs[l + 1] = (short) (offs[l] + h.count[l]);
	for (int i = 0; i < n; i++)
		if (len[i])
			h.sym[offs[len[i]]++] = (short) i;
	return true;
}

static int decode(Bits &b, const Huff &h)
{
	int code = 0, first = 0, index = 0;

	for (int l = 1; l < 16; l++) {
		code |= (int) b.get(1);
		int c = h.count[l];
		if (code - first < c)
			return h.sym[index + code - first];
		index += c;
		first = (first + c) << 1;
		code <<= 1;
		if (b.bad)
			break;
	}
	return -1;
}

static const short LBASE[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99,
	115, 131, 163, 195, 227, 258 };
static const uint8_t LEXT[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const unsigned short DBASE[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
	1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const uint8_t DEXT[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12,
	12, 13, 13 };

static bool inflate(const uint8_t *p, size_t n, Bytes &out)
{
	Bits b = { p, n, 0, 0, 0, false };
	uint32_t last;

	do {
		last = b.get(1);
		uint32_t type = b.get(2);
		if (type == 0) {
			b.buf = 0;              /* (the rest of the byte) */
			b.have = 0;
			if (b.at + 4 > n)
				return false;
			size_t len = p[b.at] | p[b.at + 1] << 8, nlen = p[b.at + 2] | p[b.at + 3] << 8;
			b.at += 4;
			if ((len ^ 0xFFFF) != nlen || b.at + len > n)
				return false;
			out.insert(out.end(), p + b.at, p + b.at + len);
			b.at += len;
			continue;
		}
		if (type == 3)
			return false;
		Huff lh, dh;
		uint8_t len[320];
		if (type == 1) {
			int i = 0;
			for (; i < 144; i++) len[i] = 8;
			for (; i < 256; i++) len[i] = 9;
			for (; i < 280; i++) len[i] = 7;
			for (; i < 288; i++) len[i] = 8;
			build(lh, len, 288);
			memset(len, 5, 30);
			build(dh, len, 30);
		} else {
			static const uint8_t ORDER[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
			int nl = (int) b.get(5) + 257, nd = (int) b.get(5) + 1, nc = (int) b.get(4) + 4;
			uint8_t cl[19] = { 0 };
			for (int i = 0; i < nc; i++)
				cl[ORDER[i]] = (uint8_t) b.get(3);
			Huff ch;
			if (nl > 286 || nd > 30 || !build(ch, cl, 19))
				return false;
			for (int i = 0; i < nl + nd; ) {
				int s = decode(b, ch);
				if (s < 0)
					return false;
				if (s < 16) {
					len[i++] = (uint8_t) s;
					continue;
				}
				int rep;
				uint8_t v = 0;
				if (s == 16) {
					if (i == 0)
						return false;
					v = len[i - 1];
					rep = 3 + (int) b.get(2);
				} else if (s == 17)
					rep = 3 + (int) b.get(3);
				else
					rep = 11 + (int) b.get(7);
				if (i + rep > nl + nd)
					return false;
				while (rep--)
					len[i++] = v;
			}
			if (!build(lh, len, nl) || !build(dh, len + nl, nd))
				return false;
		}
		for (;;) {
			int s = decode(b, lh);
			if (s < 0)
				return false;
			if (s < 256) {
				out.push_back((uint8_t) s);
				continue;
			}
			if (s == 256)
				break;
			s -= 257;
			if (s >= 29)
				return false;
			size_t l = LBASE[s] + b.get(LEXT[s]);
			int d = decode(b, dh);
			if (d < 0 || d >= 30)
				return false;
			size_t dist = DBASE[d] + b.get(DEXT[d]);
			if (dist > out.size())
				return false;
			size_t from = out.size() - dist;
			for (size_t k = 0; k < l; k++) {
				uint8_t c = out[from + k];
				out.push_back(c);
			}
		}
		if (b.bad)
			return false;
	} while (!last);
	return !b.bad;
}

static uint32_t crc32(const Bytes &d)
{
	static uint32_t table[256];
	if (!table[1])
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i;
			for (int k = 0; k < 8; k++)
				c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
			table[i] = c;
		}
	uint32_t c = 0xFFFFFFFFu;
	for (uint8_t x : d)
		c = table[(c ^ x) & 0xFF] ^ (c >> 8);
	return c ^ 0xFFFFFFFFu;
}

/* ---- the pack: a zip's entries, or a folder's files ---- */

struct Item {
	std::string name;               /* its path in the pack, with / and in capitals */
	fs::path file;                  /* (a folder's) */
	size_t local;                   /* (a zip's: its local header, sizes, how it is packed) */
	uint32_t csize, size, crc;
	int method;
};

static bool is_open;
static Bytes zip;
static std::vector<Item> items;

static uint32_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24; }

static std::string upper(std::string s)
{
	for (char &c : s)
		c = (char) toupper((unsigned char) c);
	return s;
}

static bool read_zip(std::string &why)
{
	size_t n = zip.size(), e = n;
	for (size_t p = n >= 22 ? n - 22 : 0; n >= 22 && p + 65557 >= n; p--) {
		if (le32(&zip[p]) == 0x06054B50) {
			e = p;
			break;
		}
		if (p == 0)
			break;
	}
	if (e == n) {
		why = "not a zip";
		return false;
	}
	size_t count = le16(&zip[e + 10]), at = le32(&zip[e + 16]);
	for (size_t i = 0; i < count; i++) {
		if (at + 46 > n || le32(&zip[at]) != 0x02014B50) {
			why = "a broken zip";
			return false;
		}
		Item it;
		size_t nlen = le16(&zip[at + 28]);
		if (at + 46 + nlen > n) {
			why = "a broken zip";
			return false;
		}
		it.method = (int) le16(&zip[at + 10]);
		it.crc = le32(&zip[at + 16]);
		it.csize = le32(&zip[at + 20]);
		it.size = le32(&zip[at + 24]);
		it.local = le32(&zip[at + 42]);
		it.name = upper(std::string((const char *) &zip[at + 46], nlen));
		at += 46 + nlen + le16(&zip[at + 30]) + le16(&zip[at + 32]);
		items.push_back(it);
	}
	return true;
}

/* A speech file of the game's shape whose lines are WAV files ("Ultima7Modern speech (PCM WAV)",
 * the pack's 25 matched lines in it as they are): each entry n taken as 01_Matched/SPC_nn_. */
static bool read_spc(std::string &why)
{
	static const char title[] = "Ultima7Modern speech";
	size_t n = zip.size();
	if (n < 0x80 || memcmp(zip.data(), title, sizeof title - 1) != 0)
		return false;
	size_t count = le32(&zip[0x54]);
	if (0x80 + 8 * count > n) {
		why = "a broken speech file";
		return true;
	}
	for (size_t e = 0; e < count; e++) {
		size_t at = le32(&zip[0x80 + 8 * e]), size = le32(&zip[0x84 + 8 * e]);
		if (size < 44 || at + size > n || memcmp(&zip[at], "RIFF", 4) != 0)
			continue;
		Item it;
		char name[40];
		snprintf(name, sizeof name, "01_MATCHED/SPC_%02u_.WAV", (unsigned) e);
		it.name = name;
		it.local = at;
		it.csize = it.size = (uint32_t) size;
		it.crc = 0;
		it.method = -1;
		items.push_back(it);
	}
	return true;
}

static bool read_item(const Item &it, Bytes &out)
{
	out.clear();
	if (it.method == -1) {          /* (a speech file's entry, as it is) */
		out.assign(zip.begin() + (long) it.local, zip.begin() + (long) (it.local + it.size));
		return true;
	}
	if (!it.file.empty()) {
		std::ifstream f(it.file, std::ios::binary);
		out.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
		return !out.empty();
	}
	size_t l = it.local;
	if (l + 30 > zip.size() || le32(&zip[l]) != 0x04034B50)
		return false;
	size_t at = l + 30 + le16(&zip[l + 26]) + le16(&zip[l + 28]);
	if (at + it.csize > zip.size())
		return false;
	if (it.method == 0)
		out.assign(zip.begin() + (long) at, zip.begin() + (long) (at + it.csize));
	else if (it.method == 8) {
		out.reserve(it.size);
		if (!inflate(&zip[at], it.csize, out))
			return false;
	} else
		return false;
	return out.size() == it.size && crc32(out) == it.crc;
}

/* ---- a WAV's samples, its channels' mean ---- */

static bool wav(const Bytes &d, std::vector<float> &x, double &rate)
{
	if (d.size() < 12 || memcmp(&d[0], "RIFF", 4) != 0 || memcmp(&d[8], "WAVE", 4) != 0)
		return false;
	int channels = 0, bits = 0, format = 0;
	for (size_t p = 12; p + 8 <= d.size(); ) {
		size_t size = le32(&d[p + 4]), at = p + 8;
		if (memcmp(&d[p], "fmt ", 4) == 0 && size >= 16 && at + 16 <= d.size()) {
			format = (int) le16(&d[at]);
			channels = (int) le16(&d[at + 2]);
			rate = le32(&d[at + 4]);
			bits = (int) le16(&d[at + 14]);
		} else if (memcmp(&d[p], "data", 4) == 0) {
			if ((format != 1 && format != 0xFFFE) || bits != 16 || channels < 1 || rate <= 0)
				return false;
			size = std::min(size, d.size() - at);
			size_t frames = size / (2 * (size_t) channels);
			x.assign(frames, 0.0f);
			for (size_t i = 0; i < frames; i++) {
				long s = 0;
				for (int c = 0; c < channels; c++)
					s += (int16_t) le16(&d[at + 2 * (i * (size_t) channels + (size_t) c)]);
				x[i] = (float) s / (32768.0f * (float) channels);
			}
			return frames > 0;
		}
		p = at + size + (size & 1);
	}
	return false;
}

/* ---- lining up ---- */

#define ENV 200                         /* the loudness's samples a second */
static const double PI = 3.14159265358979323846;

static std::vector<float> loudness(const std::vector<float> &x, double rate)
{
	size_t n = (size_t) ((double) x.size() * ENV / rate);
	std::vector<float> e(n, 0.0f);
	for (size_t j = 0; j < n; j++) {
		size_t a = (size_t) ((double) j * rate / ENV), b = std::min(x.size(), (size_t) ((double) (j + 1) * rate / ENV));
		double s = 0;
		for (size_t i = a; i < b; i++)
			s += std::fabs(x[i]);
		e[j] = b > a ? (float) (s / (double) (b - a)) : 0.0f;
	}
	return e;
}

/* where in h (a loudness, from lag lo to hi) o's samples from..from+len match best: the place
 * and how well (a correlation, 1 the best) */
static double best_place(const std::vector<float> &o, long from, long len, const std::vector<float> &h, long lo, long hi,
	long &place)
{
	double om = 0;
	for (long j = 0; j < len; j++)
		om += o[(size_t) (from + j)];
	om /= (double) len;
	double best = -2;
	place = lo;
	for (long lag = lo; lag <= hi; lag++) {
		double hm = 0;
		for (long j = 0; j < len; j++) {
			long k = lag + j;
			hm += k >= 0 && k < (long) h.size() ? h[(size_t) k] : 0.0f;
		}
		hm /= (double) len;
		double sxy = 0, sxx = 0, syy = 0;
		for (long j = 0; j < len; j++) {
			long k = lag + j;
			double a = o[(size_t) (from + j)] - om, b = (k >= 0 && k < (long) h.size() ? h[(size_t) k] : 0.0f) - hm;
			sxy += a * b;
			sxx += a * a;
			syy += b * b;
		}
		double c = sxx > 0 && syy > 0 ? sxy / std::sqrt(sxx * syy) : -1;
		if (c > best) {
			best = c;
			place = lag;
		}
	}
	return best;
}

}

namespace hq {

bool open(const fs::path &p, std::string &why)
{
	std::error_code ec;
	items.clear();
	zip.clear();
	if (fs::is_directory(p, ec)) {
		for (fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end;
			!ec && it != end; it.increment(ec)) {
			std::error_code e2;
			if (it.depth() > 4 || !it->is_regular_file(e2))
				continue;
			Item i;
			i.name = upper(fs::relative(it->path(), p, e2).generic_string());
			i.file = it->path();
			i.local = 0;
			i.csize = i.size = i.crc = 0;
			i.method = 0;
			items.push_back(i);
		}
	} else if (fs::is_regular_file(p, ec)) {
		std::ifstream f(p, std::ios::binary);
		zip.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
		why.clear();
		if (read_spc(why)) {
			if (!why.empty())
				return false;
		} else if (!read_zip(why))
			return false;
	} else {
		why = "no such file or folder";
		return false;
	}
	bool any = false;
	for (const Item &i : items)
		any |= i.name.find("01_MATCHED/SPC_") != std::string::npos;
	if (!any) {
		why = "no 01_Matched/SPC_ recordings in it";
		return false;
	}
	is_open = true;
	return true;
}

bool active()
{
	return is_open;
}

std::vector<float> line(const char *where, const char *also, bool backwards, const std::vector<float> &orig,
	double orig_rate, double out_rate)
{
	std::vector<float> none;
	if (!is_open || orig.size() < 2)
		return none;
	const Item *found = nullptr;
	std::string w = upper(where), a = also ? upper(also) : std::string();
	for (const Item &i : items)
		if (i.name.find(w) != std::string::npos && (a.empty() || i.name.find(a) != std::string::npos)
			&& i.name.size() > 4 && i.name.compare(i.name.size() - 4, 4, ".WAV") == 0) {
			found = &i;
			break;
		}
	Bytes d;
	std::vector<float> h;
	double hr = 0;
	if (!found || !read_item(*found, d) || !wav(d, h, hr))
		return none;
	if (backwards)
		std::reverse(h.begin(), h.end());

	/* where it starts, and (a line of 10 s or more) where its end is: its speed */
	std::vector<float> eo = loudness(orig, orig_rate), eh = loudness(h, hr);
	long win = std::min((long) eo.size(), 3L * ENV), at0, at1;
	if (win < ENV / 2)
		return none;
	if (best_place(eo, 0, win, eh, -ENV * 3 / 10, ENV, at0) < 0.6)
		return none;
	double speed = 1;
	long last = (long) eo.size() - win;
	if (last >= 7L * ENV) {
		long expect = at0 + last;
		if (best_place(eo, last, win, eh, expect - ENV * 3 / 4, expect + ENV * 3 / 4, at1) < 0.6)
			return none;
		speed = (double) (at1 - at0) / (double) last;
		if (speed < 0.98 || speed > 1.02)
			return none;
	}

	/* made at out_rate: each sample a windowed sinc's mean of the recording's about it */
	size_t n = (size_t) std::llround((double) orig.size() * out_rate / orig_rate);
	double fc = std::min(0.45 * out_rate * speed, 0.45 * hr) / hr;  /* (cycles a recording's sample) */
	long half = (long) std::ceil(8.0 / (2 * fc));
	std::vector<float> out(n);
	for (size_t i = 0; i < n; i++) {
		double p = ((double) at0 / ENV + (double) i / out_rate * speed) * hr;
		long c = (long) std::floor(p);
		double s = 0, ws = 0;
		for (long k = c - half + 1; k <= c + half; k++) {
			double x = (double) k - p, t = x / (double) half;
			if (t <= -1 || t >= 1)
				continue;
			double sinc = x == 0 ? 1 : std::sin(PI * 2 * fc * x) / (PI * 2 * fc * x);
			double wgt = sinc * (0.42 + 0.5 * std::cos(PI * t) + 0.08 * std::cos(2 * PI * t));
			ws += wgt;
			if (k >= 0 && k < (long) h.size())
				s += wgt * h[(size_t) k];
		}
		out[i] = ws != 0 ? (float) (s / ws) : 0.0f;
	}

	/* as loud as the game's (no more than one sample in 10000 clipped) */
	double so = 0, sh = 0;
	for (float x : orig)
		so += (double) x * x;
	for (float x : out)
		sh += (double) x * x;
	if (sh <= 0)
		return none;
	double gain = std::sqrt((so / (double) orig.size()) / (sh / (double) out.size()));
	std::vector<float> mags(out.size());
	for (size_t i = 0; i < out.size(); i++)
		mags[i] = std::fabs(out[i]);
	size_t q = out.size() - 1 - out.size() / 10000;
	std::nth_element(mags.begin(), mags.begin() + (long) q, mags.end());
	if (mags[q] > 0)
		gain = std::min(gain, 1.0 / mags[q]);
	for (float &x : out)
		x = (float) std::max(-1.0, std::min(1.0, x * gain));
	return out;
}

}
