; The engine test's translucent sprites on Tom's GPU (engine/jaguar/main.c, eb_blend): one frame
; in the engine's runs (engine/core/engine.h), blended into the frame it is drawn over. A pixel
; 238-254 is not a colour but table 254 - pixel of the 17 (XFORM.TBL): the pixel under it looked
; up there as it is (the engine has made the tables hold 255, its E_BLACK, for black on both
; sides). Any other pixel is stored as it is. Lives at $F03200, above shapes_gpu.s at $F03000. Assembled by rmac.
; (The 68000 did this a pixel at a time: a storm's sky of cloud shadows was 1.6 frames a second.)
;
; Parameter block (GPU RAM, $F03EC0; longs): +0 the frame's first run  +1 the surface's pixels
;   +2 its pitch  +3 the hot spot's x  +4 its y  +5 the tables  +6 the clip's width  +7 height
; Every pixel is read and written by the GPU itself: nothing is given to the blitter.
; No interrupts run on the GPU. The cmpq #0 marked "bug 2" answer Atari's GPU/DSP bug 2 (a
; write-only instruction after a write with no read between).
;
; r0 runs  r1 pixels  r2 pitch  r3 x  r4 y  r5 tables  r6 width  r7 height  r8 header
; r9 row  r10 column  r11 length  r12 the run's pixels  r13 first visible  r14 parameters
; r15 count  r16 destination  r17 pixel  r18 the pixel under  r19 table  r20 r21 r25 temps
; r22 FillHead  r23 17  r24 RunLoop  r26 254  r28 RawLoop  r27 FillTail  r29 RawPut  r30 FillLongs

G_CTRL		.equ	$F02114
BLEND_PARAMS	.equ	$F03EC0

		.globl	gpu_blend
		.globl	gpu_blend_end

		.text
		.long
gpu_blend:
		.gpu
		.org	$F03200

		movei	#BLEND_PARAMS,r14
		load	(r14),r0
		load	(r14+1),r1
		load	(r14+2),r2
		load	(r14+3),r3
		load	(r14+4),r4
		load	(r14+5),r5
		load	(r14+6),r6
		load	(r14+7),r7
		moveq	#17,r23
		movei	#254,r26
		movei	#RunLoop,r24
		movei	#RawLoop,r28
		movei	#RawPut,r29
		movei	#FillHead,r22
		movei	#FillLongs,r30
		movei	#FillTail,r27

; ---- a run: where it is, past its pixels ----
RunLoop:
		load	(r0),r8
		addq	#4,r0
		cmpq	#0,r8
		movei	#Done,r21
		jump	EQ,(r21)		; 0: the frame is done
		nop
		move	r8,r9
		sharq	#24,r9			; the row
		move	r8,r10
		shlq	#8,r10
		sharq	#24,r10			; the first column
		move	r8,r11
		shlq	#16,r11
		shrq	#24,r11			; the length
		add	r4,r9			; y
		add	r3,r10			; x
		move	r0,r12			; its pixels
		btst	#0,r8
		jr	NE,Past
		moveq	#4,r20			; a fill's: a long
		cmpq	#0,r20		; (bug 2)
		move	r11,r20
		addq	#3,r20
		shrq	#2,r20
		shlq	#2,r20			; raw: the length, padded to a long
Past:
		add	r20,r0

; ---- clipped: the row in the frame, the columns from first to last ----
		cmpq	#0,r9
		jump	MI,(r24)
		nop
		cmp	r7,r9			; y - height
		jump	PL,(r24)
		nop
		move	r10,r13
		neg	r13			; -x: the first visible, if x is left of the frame
		jr	PL,First
		nop
		cmpq	#0,r13		; (bug 2)
		moveq	#0,r13
First:
		move	r6,r15
		subq	#1,r15
		sub	r10,r15			; the last column of the frame, from x
		move	r11,r20
		subq	#1,r20			; length - 1
		cmp	r20,r15
		jr	MI,Last
		nop
		move	r20,r15
Last:
		sub	r13,r15			; last - first
		jump	MI,(r24)
		addq	#1,r15			; count

; ---- the first visible pixel: pixels + y * pitch + x + first ----
		move	r9,r16
		imult	r2,r16
		add	r10,r16
		add	r13,r16
		add	r1,r16
		btst	#0,r8
		movei	#Fill,r21
		jump	NE,(r21)
		nop

; ---- raw pixels: each as it is, or the one under it through its table ----
		add	r13,r12			; from the first visible
RawLoop:
		loadb	(r12),r17
		addq	#1,r12
		move	r26,r19
		sub	r17,r19			; 254 - pixel: 0-16, a table
		jump	MI,(r29)
		cmp	r23,r19			; (the delay slot)
		jump	PL,(r29)
		nop
		loadb	(r16),r18		; the pixel under
		shlq	#8,r19
		add	r5,r19
		add	r18,r19
		loadb	(r19),r17
		cmpq	#0,r17		; (read before it is stored)
RawPut:
		storeb	r17,(r16)
		subq	#1,r15
		jump	NE,(r28)
		addq	#1,r16
		jump	T,(r24)
		nop

; ---- a fill: its pixel all along, or every pixel under it through the one table: a byte at a
; time up to a long's boundary, then a long at a time (one read and one write of the frame for
; four pixels: a cloud's shadow is fills of 47 pixels on average), then the bytes left ----
Fill:
		loadb	(r12),r17
		move	r26,r19
		sub	r17,r19
		movei	#FillPlain,r21
		jump	MI,(r21)
		cmp	r23,r19			; (the delay slot)
		jump	PL,(r21)
		nop
		shlq	#8,r19
		add	r5,r19			; its table
FillHead:
		btst	#0,r16
		jr	NE,FillByte
		btst	#1,r16			; (the delay slot)
		jr	EQ,FillLongs
		nop
FillByte:
		loadb	(r16),r18
		add	r19,r18
		loadb	(r18),r25
		cmpq	#0,r25		; (read before it is stored)
		storeb	r25,(r16)
		subq	#1,r15
		jump	EQ,(r24)		; the run done
		addq	#1,r16
		jump	T,(r22)
		nop
FillLongs:
		cmpq	#4,r15
		jump	MI,(r27)		; fewer than four left
		nop
		load	(r16),r18		; four pixels, the first in the top byte
		move	r18,r20
		shrq	#24,r20
		add	r19,r20
		loadb	(r20),r17
		shlq	#8,r18
		move	r18,r20
		shrq	#24,r20
		add	r19,r20
		loadb	(r20),r25
		shlq	#8,r17
		or	r25,r17
		shlq	#8,r18
		move	r18,r20
		shrq	#24,r20
		add	r19,r20
		loadb	(r20),r25
		shlq	#8,r17
		or	r25,r17
		shlq	#8,r18
		shrq	#24,r18
		add	r19,r18
		loadb	(r18),r25
		shlq	#8,r17
		or	r25,r17
		store	r17,(r16)
		subq	#4,r15
		jump	T,(r30)
		addq	#4,r16
FillTail:
		cmpq	#0,r15
		jump	EQ,(r24)
		nop
FillLast:
		loadb	(r16),r18
		add	r19,r18
		loadb	(r18),r25
		cmpq	#0,r25		; (read before it is stored)
		storeb	r25,(r16)
		subq	#1,r15
		jr	NE,FillLast
		addq	#1,r16
		jump	T,(r24)
		nop
FillPlain:
		storeb	r17,(r16)
		subq	#1,r15
		jr	NE,FillPlain
		addq	#1,r16
		jump	T,(r24)
		nop

Done:
		load	(r0),r20		; after the last store has gone out
		cmpq	#0,r20		; (read, not written: bug 2)
		moveq	#0,r0			; stop
		movei	#G_CTRL,r1
		store	r0,(r1)
		nop
		nop

		.68000
		.long
gpu_blend_end:
