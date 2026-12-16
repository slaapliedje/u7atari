/* runs_test.c: engine/tos/runs.h's run_copy and run_fill against memcpy and memset, for every
 * length 1-400 at every source and destination alignment, with guard bytes either side.
 * Run on the Atari or under Hatari (cmake --build build --target runs_test); prints the result
 * and writes it to RUNS.TXT. */
#include <stdio.h>
#include <string.h>

#include "runs.h"

static uint8_t src[512], got[520], want[520];

int main(void)
{
	unsigned long tests = 0, bad = 0;

	for (int i = 0; i < (int) sizeof src; i++)
		src[i] = (uint8_t) (i * 37 + 11);
	for (int n = 1; n <= 400; n++)
		for (int sa = 0; sa < 4; sa++)
			for (int da = 0; da < 4; da++)
				for (int fill = 0; fill < 2; fill++) {
					memset(got, 0xA5, sizeof got);
					memset(want, 0xA5, sizeof want);
					if (fill) {
						uint8_t c = (uint8_t) (n * 7 + sa);
						run_fill(got + 4 + da, c, n);
						memset(want + 4 + da, c, (size_t) n);
					} else {
						run_copy(got + 4 + da, src + sa, n);
						memcpy(want + 4 + da, src + sa, (size_t) n);
					}
					tests++;
					if (memcmp(got, want, sizeof got) != 0) {
						if (bad < 10)
							printf("bad: n %d src+%d dst+%d %s\r\n", n, sa, da, fill ? "fill" : "copy");
						bad++;
					}
				}
	printf("runs_test: %lu tests, %lu bad\r\n", tests, bad);
	FILE *f = fopen("RUNS.TXT", "w");
	if (f != NULL) {
		fprintf(f, "runs_test: %lu tests, %lu bad\r\n", tests, bad);
		fclose(f);
	}
	return bad != 0;
}
