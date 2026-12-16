/* runs.h: copying and filling a shape run's bytes on the 68030 (main.c's eb_shape;
 * tests/runs_test.c checks them against memcpy and memset). */
#ifndef RUNS_H
#define RUNS_H

#include <stdint.h>

/* A run's n (1 to 32767) bytes, longs first then the rest: most runs are a few pixels, which the
 * library's memcpy and memset spend most of their time setting up for (a 68030 writes a long at
 * any address). */
static inline void run_copy(uint8_t *to, const uint8_t *src, int n)
{
	int longs;
	__asm__ volatile (
		"	move.w	%2,%3\n"
		"	lsr.w	#2,%3\n"
		"	beq.s	2f\n"
		"	subq.w	#1,%3\n"
		"1:	move.l	(%1)+,(%0)+\n"
		"	dbra	%3,1b\n"
		"2:	and.w	#3,%2\n"
		"	beq.s	4f\n"
		"	subq.w	#1,%2\n"
		"3:	move.b	(%1)+,(%0)+\n"
		"	dbra	%2,3b\n"
		"4:\n"
		: "+a" (to), "+a" (src), "+d" (n), "=&d" (longs) :: "cc", "memory");
}

static inline void run_fill(uint8_t *to, uint8_t c, int n)
{
	uint32_t v = c * 0x01010101u;
	int longs;
	__asm__ volatile (
		"	move.w	%1,%3\n"
		"	lsr.w	#2,%3\n"
		"	beq.s	2f\n"
		"	subq.w	#1,%3\n"
		"1:	move.l	%2,(%0)+\n"
		"	dbra	%3,1b\n"
		"2:	and.w	#3,%1\n"
		"	beq.s	4f\n"
		"	subq.w	#1,%1\n"
		"3:	move.b	%2,(%0)+\n"
		"	dbra	%1,3b\n"
		"4:\n"
		: "+a" (to), "+d" (n), "+d" (v), "=&d" (longs) :: "cc", "memory");
}

#endif
