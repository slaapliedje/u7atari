/* The songs of ENGINE/MUSIC.FLX recorded, for a backend that cannot run the synth (TOS: a 68030
 * would need all its time for it): ENGINE/MUSIC.PCM, each song played by the engine's own OPL2
 * (core/opl.c) as the Jaguar's DSP plays it, then made 8-bit at MUSIC_PCM_RATE.
 *
 * MUSIC.PCM, big-endian:
 *   0   "U7PCM1\0\0"
 *   8   the rate (samples a second)
 *   12  n, the songs' entries (MUSIC.FLX's, empty ones too)
 *   16  n entries of 16 bytes: where its samples start, how many, its loop's tick (60 a
 *       second, from its start; 0xFFFFFFFF: it does not loop), and its scale: the synth's
 *       output is a sample times scale / 256
 *   then the samples, signed 8-bit, each song's scaled to its loudest (a quiet song kept as
 *   finely as a loud one)
 * A song is recorded to its stream's end and a second on (its notes' release, and what plays
 * while the player goes round to its loop or on to the next).
 *
 *   musicpcm MUSIC.FLX MUSIC.PCM      (built alone with -DMUSIC_PCM_MAIN)
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "musicpcm.h"

static uint32_t le32(const uint8_t *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t) p[3] << 24;
}

static uint32_t be32(const uint8_t *p)
{
	return (uint32_t) p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t) (v >> 24);
	p[1] = (uint8_t) (v >> 16);
	p[2] = (uint8_t) (v >> 8);
	p[3] = (uint8_t) v;
}

/* The ticks from a stream's start to byte `to` of it (as opl.c's ticks() counts them). */
static uint32_t ticks_to(const uint8_t *s, uint32_t n, uint32_t to)
{
	uint32_t t = 0;

	for (uint32_t i = 0; i < to && i + 1 < n;) {
		uint8_t b = s[i];
		if (b == 0xff) {
			t++;
			i++;
		} else if (b == 0xfd)
			break;
		else if (b == 0xfe) {
			t += s[i + 1];
			i += 2;
		} else
			i += 2;
	}
	return t;
}

/* One song played, at E_OPL_RATE, 16-bit; *n its samples. */
static int16_t *play(const uint8_t *stream, uint32_t size, uint32_t *n)
{
	uint32_t ring_size = 1;
	while (ring_size < size + 4)
		ring_size <<= 1;
	uint8_t *ring = calloc(ring_size, 1);
	uint32_t room = E_OPL_RATE * 4, got = 0, tail = 0;
	int16_t *out = malloc(room * sizeof *out);
	struct EOplStream s;

	if (ring == NULL || out == NULL) {
		free(ring);
		free(out);
		return NULL;
	}
	memcpy(ring, stream, size);
	memset(&s, 0, sizeof s);
	s.ring = ring;
	s.mask = ring_size - 1;
	s.wr = size;
	e_opl_reset();
	while (tail < E_OPL_RATE) {
		if (got + E_OPL_BLOCK > room) {
			room *= 2;
			int16_t *more = realloc(out, room * sizeof *out);
			if (more == NULL) {
				free(ring);
				free(out);
				return NULL;
			}
			out = more;
		}
		e_opl_block(&s, out + got);
		got += E_OPL_BLOCK;
		if (s.ended || ((s.wr - s.rd) & s.mask) < 2)
			tail += E_OPL_BLOCK;
	}
	free(ring);
	*n = got;
	return out;
}

/* E_OPL_RATE to rate, each output sample the input's mean over its span (a box: the synth's top
 * octave past the new rate's half goes, mostly), 8-bit: the mean * 256 / scale. */
static void resample(const int16_t *in, uint32_t n, uint32_t rate, int8_t *out, uint32_t m, int32_t scale)
{
	uint64_t step = ((uint64_t) E_OPL_RATE << 16) / rate;
	for (uint32_t k = 0; k < m; k++) {
		uint64_t a = k * step, b = a + step;
		uint32_t i = (uint32_t) (a >> 16), j = (uint32_t) (b >> 16);
		int32_t sum = 0, count = 0;
		for (uint32_t x = i; x <= j && x < n; x++, count++)
			sum += in[x];
		int32_t v = count ? sum / count : 0;
		v = (v * 256 + (v < 0 ? -scale / 2 : scale / 2)) / scale;
		out[k] = (int8_t) (v > 127 ? 127 : v < -128 ? -128 : v);
	}
}

long music_pcm(const uint8_t *flx, long size, uint8_t **result)
{
	if (size < 0x80 || memcmp(flx, E_MUSIC_TITLE, sizeof E_MUSIC_TITLE - 1) != 0)
		return -1;
	uint32_t count = le32(flx + 0x54);
	if (0x80 + 8 * (long) count > size)
		return -1;
	uint32_t at = 16 + 16 * count, cap = at + 1024 * 1024;
	uint8_t *out = malloc(cap);
	if (out == NULL)
		return -1;
	memcpy(out, "U7PCM1\0\0", 8);
	put32(out + 8, MUSIC_PCM_RATE);
	put32(out + 12, count);
	for (uint32_t e = 0; e < count; e++) {
		uint32_t where = le32(flx + 0x80 + 8 * e), n = le32(flx + 0x84 + 8 * e);
		uint8_t *entry = out + 16 + 16 * e;
		put32(entry, at);
		put32(entry + 4, 0);
		put32(entry + 8, 0xffffffffu);
		put32(entry + 12, 256);
		if (n < 9 || (long) (where + n) > size)
			continue;
		const uint8_t *song = flx + where;
		uint32_t loop = be32(song);
		uint32_t played;
		int16_t *pcm = play(song + 8, n - 8, &played);
		if (pcm == NULL) {
			free(out);
			return -1;
		}
		uint32_t m = (uint32_t) ((uint64_t) played * MUSIC_PCM_RATE / E_OPL_RATE);
		if (at + m > cap) {
			while (at + m > cap)
				cap *= 2;
			uint8_t *more = realloc(out, cap);
			if (more == NULL) {
				free(pcm);
				free(out);
				return -1;
			}
			out = more;
			entry = out + 16 + 16 * e;
		}
		int32_t peak = 1;
		for (uint32_t k = 0; k < played; k++)
			if (pcm[k] > peak || -pcm[k] > peak)
				peak = pcm[k] < 0 ? -pcm[k] : pcm[k];
		int32_t scale = (peak * 256 + 126) / 127;
		resample(pcm, played, MUSIC_PCM_RATE, (int8_t *) out + at, m, scale);
		put32(entry + 12, (uint32_t) scale);
		free(pcm);
		put32(entry + 4, m);
		if (loop != 0xffffffffu && loop >= 8 && loop < n)
			put32(entry + 8, ticks_to(song + 8, n - 8, loop - 8));
		at += m;
	}
	*result = out;
	return (long) at;
}

#ifdef MUSIC_PCM_MAIN
int main(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr, "usage: musicpcm MUSIC.FLX MUSIC.PCM\n");
		return 2;
	}
	FILE *f = fopen(argv[1], "rb");
	if (f == NULL)
		return 1;
	fseek(f, 0, SEEK_END);
	long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t *flx = malloc((size_t) size), *pcm;
	if (flx == NULL || fread(flx, 1, (size_t) size, f) != (size_t) size)
		return 1;
	fclose(f);
	long n = music_pcm(flx, size, &pcm);
	if (n < 0) {
		fprintf(stderr, "musicpcm: %s is not the engine's music\n", argv[1]);
		return 1;
	}
	f = fopen(argv[2], "wb");
	if (f == NULL || fwrite(pcm, 1, (size_t) n, f) != (size_t) n)
		return 1;
	fclose(f);
	printf("%ld bytes\n", n);
	return 0;
}
#endif
