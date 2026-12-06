/* The original's usecode (STATIC/USECODE), run as its interpreter runs it: what an NPC says when
 * spoken to, what an item does when used. See engine.h (e_uc_).
 *
 * The file is a run of functions, each its number, its size and its body: the body's text (the
 * strings its code points into), its argument and local counts, the numbers of the functions it
 * calls (by index), then its code. They are found by number once (an index of where each is) and
 * read into a code area as they are called, kept for the run.
 *
 * Values are as the original's: lists of atoms, each a number, a string or empty; a lone number
 * is a list of one. Arithmetic and comparison work on the first atoms, as the original's Node
 * does (strings and numbers mixed by its rules). A run keeps its values in an area of its own,
 * let go when it ends.
 *
 * The interpreter stops where the original waits for the player: each line said (E_UC_SAY), each
 * answer asked for (E_UC_ASK: a conversation's converse, and the intrinsics that ask). The backend
 * shows them and resumes it (e_uc_resume).
 *
 * NPCs are referred to as the usecode does: -n for NPC n, the avatar -356.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kinds.h"

#define UC_FUNCTIONS 4096
#define UC_CODE E_UC_CODE        /* the functions a run calls */
#define UC_HEAP E_UC_HEAP        /* the values a run makes */
#define UC_STACK 768
#define UC_FRAMES 48
#define UC_FLAGS 4096
#define UC_ANSWERS 40
#define UC_SAVED 8               /* answer lists put by (PushKeys) */
#define UC_SAY 2048

#define UC_AVATAR (-356)
#define UC_PARTY (-357)
#define UC_ALL (-359)

/* opcodes */
#define OP_FOREACH 0x02
#define OP_CONVERSE 0x04
#define OP_JUMP_IF_FALSE 0x05
#define OP_JUMP 0x06
#define OP_CASE 0x07
#define OP_ADD 0x09
#define OP_SUBTRACT 0x0a
#define OP_DIVIDE 0x0b
#define OP_MULTIPLY 0x0c
#define OP_MODULO 0x0d
#define OP_AND 0x0e
#define OP_OR 0x0f
#define OP_NOT 0x10
#define OP_POP_LOCAL 0x12
#define OP_PUSH_TRUE 0x13
#define OP_PUSH_FALSE 0x14
#define OP_GREATER 0x16
#define OP_LESS 0x17
#define OP_GREATER_EQUAL 0x18
#define OP_LESS_EQUAL 0x19
#define OP_NOT_EQUAL 0x1a
#define OP_SAY_TEXT 0x1c
#define OP_PUSH_TEXT 0x1d
#define OP_MAKE_LIST 0x1e
#define OP_PUSH_INT 0x1f
#define OP_PUSH_LOCAL 0x21
#define OP_EQUAL 0x22
#define OP_CALL 0x24
#define OP_RETURN 0x25
#define OP_PUSH_ELEMENT 0x26
#define OP_RETURN_ALT 0x2c
#define OP_RETURN_VALUE 0x2d
#define OP_FOREACH_START 0x2e
#define OP_SAY_LOCAL 0x2f
#define OP_IN 0x30
#define OP_DEFAULT 0x31
#define OP_RETURN_ZERO 0x32
#define OP_SAY 0x33
#define OP_CFUNCTION 0x38
#define OP_CROUTINE 0x39
#define OP_PUSH_ITEM 0x3e
#define OP_ABORT 0x3f
#define OP_ANSWERED 0x40
#define OP_PUSH_FLAG 0x42
#define OP_POP_FLAG 0x43
#define OP_PUSH_BYTE 0x44
#define OP_POP_ELEMENT 0x46
#define OP_CALL_ITEM 0x47
#define OP_PUSH_EVENT 0x48
#define OP_NULL_ROUTINE 0x49
#define OP_APPEND 0x4a
#define OP_POP_EVENT 0x4b

/* ---- values ---- */

#define A_EMPTY 0
#define A_INT 1
#define A_TEXT 2

struct Atom {
	uint8_t type;
	int16_t n;
	const char *s;
};

struct Val {
	uint16_t len;
	struct Atom one;            /* a list of one, here */
	struct Atom *a;             /* longer ones */
};

static uint8_t *heap;
static uint32_t heap_used;
static int heap_full;

static void *heap_take(uint32_t n)
{
	n = (n + 7) & ~7u;          /* (an atom holds a pointer) */
	if (heap_used + n > UC_HEAP) {
		heap_full = 1;
		return NULL;
	}
	void *p = heap + heap_used;
	heap_used += n;
	return p;
}

static const struct Atom empty_atom = { A_EMPTY, 0, NULL };

static const struct Atom *atom(const struct Val *v, int k)   /* from 0 */
{
	if (k < 0 || k >= v->len)
		return &empty_atom;
	return v->len == 1 ? &v->one : &v->a[k];
}

static struct Val val_int(int n)
{
	struct Val v = { 1, { A_INT, (int16_t) n, NULL }, NULL };
	return v;
}

static struct Val val_text(const char *s)
{
	struct Val v = { 1, { A_TEXT, 0, s }, NULL };
	return v;
}

static struct Val val_empty(void)
{
	struct Val v = { 0, { A_EMPTY, 0, NULL }, NULL };
	return v;
}

static struct Val val_atom(const struct Atom *a)
{
	struct Val v = { 1, *a, NULL };
	return v;
}

/* A list of n atoms (to be filled): its atoms. */
static struct Atom *val_list(struct Val *v, int n)
{
	v->len = (uint16_t) n;
	v->a = NULL;
	if (n <= 1)
		return &v->one;
	v->a = heap_take((uint32_t) n * sizeof *v->a);
	if (v->a == NULL)
		v->len = 0;
	return v->a;
}

static char *heap_text(const char *s, size_t n)
{
	char *t = heap_take((uint32_t) n + 1);
	if (t != NULL) {
		memcpy(t, s, n);
		t[n] = 0;
	}
	return t;
}

/* The original's ParseWholeNumber: the digits at the end of s (spaces after them let be). */
static int whole_number(const char *s, int *out)
{
	int i = (int) strlen(s) - 1, value = 0, scale = 1;

	while (i >= 0 && s[i] == ' ')
		i--;
	if (i < 0)
		return 0;
	int end = i;
	while (i >= 0 && s[i] >= '0' && s[i] <= '9') {
		value += (s[i] - '0') * scale;
		scale *= 10;
		i--;
	}
	if (i == end)
		return 0;
	if (i >= 0 && s[i] == '-')
		value = -value;
	*out = value;
	return 1;
}

static int to_int(const struct Atom *a)
{
	int n;

	if (a->type == A_INT)
		return a->n;
	if (a->type == A_TEXT && whole_number(a->s, &n))
		return n;
	return 0;
}

static int first_int(const struct Val *v)
{
	return to_int(atom(v, 0));
}

/* b op a, as the original's Node::calculate (b this, a other). */
static struct Atom calculate(int op, const struct Atom *b, const struct Atom *a)
{
	struct Atom r = { A_EMPTY, 0, NULL };
	char buf[8];
	int value;

	if (a->type == A_INT) {
		int n = a->n;
		if (b->type == A_INT) {
			r.type = A_INT;
			switch (op) {
			case OP_ADD: r.n = (int16_t) (b->n + n); break;
			case OP_SUBTRACT: r.n = (int16_t) (b->n - n); break;
			case OP_MULTIPLY: r.n = (int16_t) (b->n * n); break;
			case OP_DIVIDE: r.n = (int16_t) (n == 0 ? 0x7fff : b->n / n); break;
			case OP_MODULO: r.n = (int16_t) (n == 0 ? 0x7fff : b->n % n); break;
			}
		} else if (b->type == A_TEXT) {
			r = *b;
			if (op == OP_ADD) {
				snprintf(buf, sizeof buf, "%d", n);
				size_t lb = strlen(b->s);
				char *t = heap_take((uint32_t) (lb + strlen(buf) + 1));
				if (t != NULL) {
					memcpy(t, b->s, lb);
					strcpy(t + lb, buf);
					r.s = t;
				}
			}
		} else {
			r.type = A_INT;
			r.n = (int16_t) (op == OP_ADD ? n : op == OP_SUBTRACT ? -n : 0);
		}
		return r;
	}
	if (a->type == A_TEXT) {
		if (b->type == A_INT) {
			r.type = A_INT;
			r.n = b->n;
			if (whole_number(a->s, &value))
				switch (op) {
				case OP_ADD: r.n = (int16_t) (b->n + value); break;
				case OP_SUBTRACT: r.n = (int16_t) (b->n - value); break;
				case OP_MULTIPLY: r.n = (int16_t) (b->n * value); break;
				case OP_DIVIDE: r.n = (int16_t) (value == 0 ? 0x7fff : b->n / value); break;
				case OP_MODULO: r.n = (int16_t) (value == 0 ? 0x7fff : b->n % value); break;
				}
		} else if (b->type == A_TEXT) {
			r = *b;
			if (op == OP_ADD) {
				size_t lb = strlen(b->s), la = strlen(a->s);
				char *t = heap_take((uint32_t) (lb + la + 1));
				if (t != NULL) {
					memcpy(t, b->s, lb);
					memcpy(t + lb, a->s, la + 1);
					r.s = t;
				}
			}
		} else if (op == OP_ADD)
			r = *a;
		return r;
	}
	if (b->type != A_EMPTY)
		r = *b;
	return r;
}

/* b op a, as the original's Node::compare. */
static int compare(int op, const struct Atom *b, const struct Atom *a)
{
	char buf[8];
	int value, c = 0;

	if (a->type == A_INT) {
		int n = a->n;
		if (b->type == A_INT)
			c = b->n < n ? -1 : b->n > n;
		else if (b->type == A_TEXT) {
			snprintf(buf, sizeof buf, "%d", n);
			c = strcmp(b->s, buf);
			c = c < 0 ? -1 : c > 0;
		} else
			c = 0 < n ? -1 : 0 > n;  /* empty as 0 */
		switch (op) {
		case OP_EQUAL: return c == 0;
		case OP_GREATER: return c > 0;
		case OP_LESS: return c < 0;
		case OP_GREATER_EQUAL: return c >= 0;
		case OP_LESS_EQUAL: return c <= 0;
		case OP_NOT_EQUAL: return c != 0;
		}
		return 0;
	}
	if (a->type == A_TEXT) {
		int a_empty = a->s[0] == 0;
		if (b->type == A_INT) {
			if (!whole_number(a->s, &value))
				return op == OP_NOT_EQUAL;
			c = b->n < value ? -1 : b->n > value;
		} else if (b->type == A_TEXT) {
			c = strcmp(b->s, a->s);
			c = c < 0 ? -1 : c > 0;
		} else
			switch (op) {
			case OP_EQUAL: return a_empty;
			case OP_GREATER: return 0;
			case OP_LESS: return !a_empty;
			case OP_GREATER_EQUAL: return a_empty;
			case OP_LESS_EQUAL: return 1;
			case OP_NOT_EQUAL: return !a_empty;
			}
		switch (op) {
		case OP_EQUAL: return c == 0;
		case OP_GREATER: return c > 0;
		case OP_LESS: return c < 0;
		case OP_GREATER_EQUAL: return c >= 0;
		case OP_LESS_EQUAL: return c <= 0;
		case OP_NOT_EQUAL: return c != 0;
		}
		return 0;
	}
	/* other empty */
	if (b->type == A_INT)
		switch (op) {
		case OP_EQUAL: return b->n == 0;
		case OP_GREATER: return b->n > 0;
		case OP_LESS: return b->n < 0;
		case OP_GREATER_EQUAL: return b->n >= 0;
		case OP_LESS_EQUAL: return b->n <= 0;
		case OP_NOT_EQUAL: return b->n != 0;
		}
	if (b->type == A_TEXT)
		switch (op) {
		case OP_EQUAL: return b->s[0] == 0;
		case OP_GREATER: return b->s[0] != 0;
		case OP_LESS: return 0;
		case OP_GREATER_EQUAL: return 1;
		case OP_LESS_EQUAL: return b->s[0] == 0;
		case OP_NOT_EQUAL: return b->s[0] != 0;
		}
	return op == OP_EQUAL || op == OP_GREATER_EQUAL || op == OP_LESS_EQUAL;
}

static int contains(const struct Val *list, const struct Atom *a)
{
	for (int k = 0; k < list->len; k++)
		if (compare(OP_EQUAL, atom(list, k), a))
			return 1;
	return 0;
}

/* b's atoms then a's. */
static struct Val append(const struct Val *b, const struct Val *a)
{
	struct Val v;
	struct Atom *t = val_list(&v, b->len + a->len);

	if (t == NULL)
		return val_empty();
	for (int k = 0; k < b->len; k++)
		t[k] = *atom(b, k);
	for (int k = 0; k < a->len; k++)
		t[b->len + k] = *atom(a, k);
	return v;
}

/* v with its element index (from 1) made what's first in e, the rest of e after it (the
 * original's setElement), into a new list. */
static struct Val set_element(const struct Val *v, const struct Val *e, int index)
{
	int len = v->len, n;

	if (index < 1)
		return *v;
	if (index > len)
		len = index;
	n = len + (e->len > 1 ? e->len - 1 : 0);
	struct Val r;
	struct Atom *t = val_list(&r, n);
	if (t == NULL)
		return *v;
	int k = 0;
	for (int i = 1; i < index; i++)
		t[k++] = *atom(v, i - 1);
	t[k++] = *atom(e, 0);
	for (int i = 1; i < e->len; i++)
		t[k++] = *atom(e, i);
	for (int i = index + 1; i <= v->len; i++)
		t[k++] = *atom(v, i - 1);
	r.len = (uint16_t) k;
	return r;
}

/* ---- the file ---- */

static int16_t uc_file = -1;
static uint32_t uc_at[UC_FUNCTIONS];       /* each function's place in the file + 1, or 0 */
static uint8_t *code;
static uint32_t code_used;
static uint32_t loaded[UC_FUNCTIONS];      /* this run: its body's place in code + 1, or 0 */
static uint16_t loaded_list[512];
static int nloaded;
static uint8_t flags[UC_FLAGS / 8];

static uint16_t rd16(const uint8_t *p) { return (uint16_t) (p[0] | p[1] << 8); }
static uint8_t listed;          /* uc_at is the dataset's list's, not the file walked */

/* The functions' places from the dataset's list of them (engine.h, E_USECODE_TITLE), if it is
 * there and made of a USECODE of this length, and the file has the first, the middle and the
 * last of them where the list says (a list of another USECODE of the same length). */
static int index_read(int32_t len)
{
	uint8_t part[512];
	int16_t f = e_open_engine("USECODE.IDX");
	int ok = 0;
	uint32_t tried[3][2] = { { 0, 0 }, { 0, 0 }, { 0, 0 } }, count = 0, seen = 0;

	if (f < 0)
		return 0;
	if (plat_file_read(f, part, 40) == 40 && memcmp(part, E_USECODE_TITLE, sizeof E_USECODE_TITLE) == 0
		&& (int32_t) (part[32] | part[33] << 8 | part[34] << 16 | (uint32_t) part[35] << 24) == len) {
		uint32_t left = part[36] | part[37] << 8 | part[38] << 16 | (uint32_t) part[39] << 24;
		ok = left != 0 && left <= UC_FUNCTIONS;
		count = left;
		while (ok && left != 0) {
			uint32_t n = left < sizeof part / 8 ? left : sizeof part / 8;
			if (plat_file_read(f, part, (int32_t) (n * 8)) != (int32_t) (n * 8)) {
				ok = 0;
				break;
			}
			for (uint32_t k = 0; k < n; k++) {
				const uint8_t *p = part + k * 8;
				uint32_t id = p[0] | p[1] << 8 | p[2] << 16 | (uint32_t) p[3] << 24;
				uint32_t at = p[4] | p[5] << 8 | p[6] << 16 | (uint32_t) p[7] << 24;
				/* (a place that with its four bytes is not in the file, one that wraps too, is
				 * refused whatever the function's number) */
				if (len < 4 || at > (uint32_t) len - 4)
					ok = 0;
				else if (id < UC_FUNCTIONS)
					uc_at[id] = at + 1;
				for (int t = 0; t < 3; t++)     /* (of one or two, the same one more than once) */
					if (seen == (t == 0 ? 0 : t == 1 ? count / 2 : count - 1)) {
						tried[t][0] = id;
						tried[t][1] = at;
					}
				seen++;
			}
			left -= n;
		}
		/* (the last one is the file's last, with no room for another after it, as the walk
		 * ends: a list whose count is too low is all true as far as it goes) */
		for (int t = 0; ok && t < 3; t++)
			ok = plat_file_seek(uc_file, (int32_t) tried[t][1], PLAT_SEEK_SET) == (int32_t) tried[t][1]
				&& plat_file_read(uc_file, part, 4) == 4 && rd16(part) == tried[t][0]
				&& tried[t][1] + 4 + rd16(part + 2) <= (uint32_t) len
				&& (t != 2 || tried[t][1] + 4 + rd16(part + 2) + 4 > (uint32_t) len);
		if (!ok)
			memset(uc_at, 0, sizeof uc_at);
	}
	plat_file_close(f);
	return ok;
}

/* The file walked through: each function's place put in at (its number the index). */
static void walk(int32_t len, uint32_t *at_of)
{
	uint8_t head[4];
	int32_t at = 0;

	while (at + 4 <= len) {
		if (plat_file_seek(uc_file, at, PLAT_SEEK_SET) != at || plat_file_read(uc_file, head, 4) != 4)
			break;
		uint16_t id = rd16(head), size = rd16(head + 2);
		if (id < UC_FUNCTIONS)
			at_of[id] = (uint32_t) at + 1;
		at += 4 + size;
	}
}

int e_uc_open(void)
{
	int32_t len;

	if (uc_file >= 0)
		return 1;
	uc_file = e_open_static("USECODE");
	if (uc_file < 0)
		return 0;
	len = plat_file_length(uc_file);
#ifndef E_NO_USECODE_INDEX      /* (a measurement: the file walked, as it was) */
	if (index_read(len)) {
		listed = 1;
#ifdef E_CHECK_PARTS            /* (the check build: the list against the file walked) */
		static uint32_t walked[UC_FUNCTIONS];
		int differ = 0;
		walk(len, walked);
		for (int k = 0; k < UC_FUNCTIONS; k++)
			differ += walked[k] != uc_at[k];
		fprintf(stderr, "USECODECHECK the list of functions: %d differ from the file walked\n", differ);
#endif
		return 1;
	}
#endif
	walk(len, uc_at);
	return 1;
}

/* ---- the original's own faults in its scripts, mended as a function is read in (what the
 * Nitpicker's Delight patch mends in the file itself; the scripts on the card stay the
 * original's). Each is tried against what stands there first, so other scripts than the ones
 * these were found in are left as they are.
 *
 * In place: Iskander Ironheart (0x46b), telling of Kalideth, sets a local he never reads where
 * flag 0x2dc was meant, which Eiko and Amanda wait for: their quest could not be ended.
 * A text pushed made another, put after the function's end (a text is found by its 16-bit place
 * from the function's start):
 * - the potion poured away (0x154): the companion says "<Gender>", the word fetched just before
 *   (milord, milady: 0x909) never put in;
 * - Rankin (0x4fa) has two answers "liqueur", the second (after "she died") always taken for
 *   the first, so that he never comes to what the cube would have him say: it is "vial of
 *   liqueur", as the patch has it;
 * - Tseramed (0x40a) offers the answer "Avatar" beside the avatar's name: for one named Avatar
 *   they are one answer, and his name can never be told (so he cannot be asked to join): then
 *   it is "I'm the Avatar". ---- */

static const struct {
	uint16_t function, at;
	uint8_t was[3], now[3];
} mend_code[] = {
	{ 0x46b, 0x029b, { OP_POP_LOCAL, 4, 0 }, { OP_POP_FLAG, 0xdc, 0x02 } },
};

#define MEND_ALWAYS 0
#define MEND_SEX 1              /* %s: milord or milady */
#define MEND_NAMED_AVATAR 2     /* only for an avatar of that name */
static const struct {
	uint16_t function, at;
	uint8_t when;
	const char *was, *now;
} mend_text[] = {
	{ 0x154, 0x0154, MEND_SEX, "@Those are expensive, <Gender>! ", "@Those are expensive, %s! " },
	{ 0x4fa, 0x025b, MEND_ALWAYS, "liqueur", "vial of liqueur" },
	{ 0x4fa, 0x027b, MEND_ALWAYS, "liqueur", "vial of liqueur" },
	{ 0x4fa, 0x0286, MEND_ALWAYS, "liqueur", "vial of liqueur" },
	{ 0x40a, 0x0270, MEND_NAMED_AVATAR, "Avatar", "I'm the Avatar" },
	{ 0x40a, 0x0277, MEND_NAMED_AVATAR, "Avatar", "I'm the Avatar" },
	{ 0x40a, 0x027f, MEND_NAMED_AVATAR, "Avatar", "I'm the Avatar" },
};

static int named_avatar(void)
{
	static const char avatar[] = "avatar";
	int k = avatar_index(), i = 0;

	if (k < 0)
		return 0;
	for (; avatar[i] != 0; i++)
		if ((npc[k].name[i] | 0x20) != avatar[i])
			return 0;
	return npc[k].name[i] == 0;
}

/* Function id, just read in at body (size bytes, room bytes of the store free after it): its
 * faults mended; the bytes of the store taken after its end. */
static uint32_t mend(uint16_t id, uint8_t *body, uint32_t size, uint32_t room)
{
	uint32_t texts = rd16(body), taken = 0;

	if (texts + 8 > size)
		return 0;
	uint8_t *ops = body + 2 + texts + 6 + rd16(body + 2 + texts + 4) * 2;
	uint32_t len = ops < body + size ? (uint32_t) (body + size - ops) : 0;
	for (unsigned i = 0; i < sizeof mend_code / sizeof mend_code[0]; i++) {
		uint8_t *at = ops + mend_code[i].at;
		if (mend_code[i].function != id || mend_code[i].at + 3u > len || memcmp(at, mend_code[i].was, 3) != 0)
			continue;
		memcpy(at, mend_code[i].now, 3);
	}
	for (unsigned i = 0; i < sizeof mend_text / sizeof mend_text[0]; i++) {
		uint8_t *at = ops + mend_text[i].at;
		char text[48];
		if (mend_text[i].function != id || mend_text[i].at + 3u > len || at[0] != OP_PUSH_TEXT)
			continue;
		uint32_t was = rd16(at + 1), n = (uint32_t) strlen(mend_text[i].was) + 1;
		if (was + n > texts || memcmp(body + 2 + was, mend_text[i].was, n) != 0)
			continue;
		if (mend_text[i].when == MEND_NAMED_AVATAR && !named_avatar())
			continue;
		if (mend_text[i].when == MEND_SEX) {
			int k = avatar_index();
			snprintf(text, sizeof text, mend_text[i].now, k >= 0 && !npc[k].male ? "milady" : "milord");
		} else
			snprintf(text, sizeof text, "%s", mend_text[i].now);
		n = (uint32_t) strlen(text) + 1;
		/* (after the function, at a place 16 bits reach) */
		if (taken + n > room || size + taken - 2 > 0xffff)
			continue;
		memcpy(body + size + taken, text, n);
		at[1] = (uint8_t) (size + taken - 2);
		at[2] = (uint8_t) ((size + taken - 2) >> 8);
		taken += n;
	}
	return taken;
}

/* Function id read in for this run: its body, or NULL. */
static const uint8_t *body_of(uint16_t id)
{
	uint8_t head[4];

	if (id >= UC_FUNCTIONS || uc_at[id] == 0)
		return NULL;
	if (loaded[id])
		return code + loaded[id] - 1;
	uint32_t at = uc_at[id] - 1;
	if (plat_file_seek(uc_file, (int32_t) at, PLAT_SEEK_SET) != (int32_t) at
		|| plat_file_read(uc_file, head, 4) != 4)
		return NULL;
	if (rd16(head) != id) {
		/* another function's head, or none: the list is not this file's after all (index_read
		 * tries three of its places). The file is walked, as without a list, and the function
		 * looked for again; those read in before were each found under their own number. */
		if (!listed)
			return NULL;
		listed = 0;
		eb_log("usecode: a function is not where the list says: the file walked\n");
		memset(uc_at, 0, sizeof uc_at);
		walk(plat_file_length(uc_file), uc_at);
		return body_of(id);
	}
	uint16_t size = rd16(head + 2);
	if (code_used + size + 2 > UC_CODE || nloaded == (int) (sizeof loaded_list / 2))
		return NULL;
	if (plat_file_read(uc_file, code + code_used, size) != size)
		return NULL;
	loaded[id] = code_used + 1;
	loaded_list[nloaded++] = id;
	uint32_t more = mend(id, code + code_used, size, UC_CODE - code_used - size - 2);
	code_used = (code_used + size + more + 1) & ~1u;
	return code + loaded[id] - 1;
}

/* ---- running ---- */

struct Frame {
	const uint8_t *body;        /* the function's body (its text first) */
	const uint8_t *pc;
	const uint8_t *externs;
	int16_t item;
	uint16_t base, nlocals, argc;
};

static struct Run {
	int on;
	struct Val stack[UC_STACK];
	int sp;
	struct Frame frames[UC_FRAMES];
	int depth;
	int16_t event;
	int answered;
	char answer[64];
	int waiting;                /* E_UC_ what it waits for */
	int wait_kind;              /* the intrinsic waiting (0x0a, 0x0b, 0x0c) or 0 for a converse */
	int16_t number[4];          /* a number asked for: low, high, step, initial */
	char say[UC_SAY];
	int8_t book;                /* 2 a scroll, 3 a book being read (BookMode), else 0 */
	int16_t sign;               /* the sign's gump (DisplayRunes), its lines in say */
	int speaker, speaker_frame;
	int face[2], face_frame[2], speaking;      /* the two places faces are shown in */
} run;

static int avatar_work = -1;    /* the work SetWorkType gave the avatar (14: sleep), till NapTime */
static uint8_t faded;           /* FadePalette's: the screen faded out */
static uint8_t restart;         /* RestartGame's: the backend to begin it all again */
static void request(int function, int item, int event);
static void script_post(int ref, const struct Val *list, int delay);

static const char *answers[UC_ANSWERS];
static int nanswers;
static const char *saved[UC_SAVED][UC_ANSWERS];
static int nsaved[UC_SAVED], depth_saved;

static void answer_add(const char *s)
{
	for (int k = 0; k < nanswers; k++)
		if (!strcmp(answers[k], s))
			return;
	if (nanswers < UC_ANSWERS)
		answers[nanswers++] = s;
}

static void answer_remove(const char *s)
{
	for (int k = 0; k < nanswers; k++)
		if (!strcmp(answers[k], s)) {
			memmove(&answers[k], &answers[k + 1], (size_t) (nanswers - k - 1) * sizeof answers[0]);
			nanswers--;
			return;
		}
}

static void say_append(const char *s)
{
	size_t n = strlen(run.say), m = strlen(s);

	if (n + m >= sizeof run.say)
		m = sizeof run.say - 1 - n;
	memcpy(run.say + n, s, m);
	run.say[n + m] = 0;
}

/* A value as said: its atoms one after another. */
static void say_value(const struct Val *v)
{
	char buf[8];

	for (int k = 0; k < v->len; k++) {
		const struct Atom *a = atom(v, k);
		if (a->type == A_TEXT)
			say_append(a->s);
		else if (a->type == A_INT) {
			snprintf(buf, sizeof buf, "%d", a->n);
			say_append(buf);
		}
	}
}

static int flag_get(int n)
{
	return n >= 0 && n < UC_FLAGS ? flags[n >> 3] >> (7 - (n & 7)) & 1 : 0;
}

static void flag_set(int n, int on)
{
	if (n < 0 || n >= UC_FLAGS)
		return;
	if (on)
		flags[n >> 3] |= (uint8_t) (0x80 >> (n & 7));
	else
		flags[n >> 3] &= (uint8_t) ~(0x80 >> (n & 7));
}

/* ---- NPCs and the party, as the usecode refers to them ---- */

#define PARTY_MOST 9
static int16_t party[PARTY_MOST];  /* the party: NPC indices, the avatar first */
static int nparty;
/* The original's AvatarDontMove (item flag 16, its OSTIA file's first byte): the avatar not
 * drawn and the pad not taken while set. A new game's begins set; the opening's moongate
 * clears it. */
static uint8_t dont_move;
/* The original's EarthquakeCount (Earthquake): game frames still to shake, the screen jolted and
 * sound 60 each. Both saved (OSTA): as they were, the world's start past. */
static uint8_t quake, ostia_saved[2];
/* The usecode's timers (the original's UsecodeTimers, GetClock and SetClock): the game hour each
 * was set at. Saved (TIMR). */
#define UC_TIMERS 12
static int16_t timers[UC_TIMERS];

static int npc_of_ref(int ref)
{
	int number = ref == UC_AVATAR ? 0 : ref < 0 ? -ref : -1;

	for (int k = 0; k < nnpc && number >= 0; k++)
		if (npc[k].number == number)
			return k;
	return -1;
}

static int ref_of_npc(int k)
{
	return k < 0 ? 0 : npc[k].number == 0 ? UC_AVATAR : -npc[k].number;
}

/* The item a number is, in the world (not an NPC): 1. */
static int put_ref(int ref);

static int thing_of(int ref, struct EThing *t)
{
	ref = put_ref(ref);         /* (one taken up and put in the world in this run: the world's
	                             * item, as a prism set on its pedestal by the Black Gate) */
	return ref > 0 && ref < 0x4000 && e_ref_thing(ref, t);
}

/* What NPCs carry (held.c): their numbers from HELD_REF up. */
#define HELD_REF E_HELD_REF
#define NOWHERE (-32768)
static struct { int16_t function, item, event; uint8_t set; } pending;   /* PathRunUsecode's */
static int dragged = -1;        /* the item made or taken up, to be put somewhere (the original's
                                 * item being dragged), or -1 */
/* Items taken up and put in the world in this run (PopToMap): the original's item is the same
 * one, the engine's a new world item; a script posted on it after goes to the world's. */
#define PUT 4
static struct { int16_t held, world; } put[PUT];
static int nput;
static int put_ref(int ref)
{
	for (int k = 0; k < nput; k++)
		if (put[k].held == ref)
			return put[k].world;
	return ref;
}

static int held_of(int ref)
{
	return ref >= HELD_REF && e_held_ok(ref - HELD_REF) ? ref - HELD_REF : -1;
}

static int ref_of_held(int i)
{
	return i < 0 ? 0 : HELD_REF + i;
}

/* Where ref puts what it is given (e_held_'s in: an NPC, a held container), or NOWHERE. */
static int in_of_ref(int ref)
{
	int k = npc_of_ref(ref), i = held_of(ref);

	struct EThing t;
	int d;

	if (k >= 0)
		return E_HELD_ON(npc[k].number);
	if (i >= 0)
		return i;
	/* a container in the world: its contents read in */
	if (thing_of(ref, &t) && e_shape_class(t.tf & 0x3ff) == 6 && (d = e_container_fill(&t)) >= 0)
		return E_HELD_WORLD(d);
	return NOWHERE;
}

/* The strength of the NPC that what is put in "in" comes to (0: none). */
static int strength_for(int in)
{
	int owner = E_HELD_IS_NPC(in) ? E_HELD_ON(0) - in : in >= 0 ? e_held_owner(in) : -1;

	for (int k = 0; k < nnpc && owner >= 0; k++)
		if (npc[k].number == owner)
			return npc[k].strength;
	return 0;
}

int e_uc_strength(int number)
{
	return strength_for(E_HELD_ON(number));
}

/* Where what ref refers to is (an NPC, the avatar where the world step has it; an item, a held
 * one where its NPC is): 1. */
static int place_of_ref(int ref, int *x, int *y, int *z)
{
	int k = npc_of_ref(ref);
	struct EThing t;

	if (held_of(ref) >= 0 && e_held_owner(held_of(ref)) >= 0)
		k = npc_of_ref(e_held_owner(held_of(ref)) == 0 ? UC_AVATAR : -e_held_owner(held_of(ref)));

	if (k < 0 && thing_of(ref, &t)) {
		*x = t.x;
		*y = t.y;
		*z = t.z;
		return 1;
	}
	if (k < 0)
		return 0;
	if (k == avatar_index()) {
		*x = me_x;
		*y = me_y;
	} else {
		*x = npc[k].x;
		*y = npc[k].y;
	}
	*z = npc[k].z;
	return 1;
}

static int in_party(int k)
{
	for (int j = 0; j < nparty; j++)
		if (party[j] == k)
			return 1;
	return 0;
}

/* All NPC k carries made free to take, or not. */
static void carried_okay(int k, int on)
{
	int in = E_HELD_ON(npc[k].number);

	for (int h = e_held_find(in, -1, -1, -1, -1); h >= 0; h = e_held_find(in, -1, -1, -1, h))
		if (e_held_in(h) == in)
			e_held_set_okay(h, on);
}

static void party_add(int k)
{
	if (k >= 0 && !in_party(k) && nparty < PARTY_MOST) {
		party[nparty++] = (int16_t) k;
		npc[k].status |= 0x0800;
		kind_join(k, 1);
		carried_okay(k, 1);     /* (the original's: what it carries the party's now) */
	}
}

int e_uc_avatar_male(void)
{
	int k = avatar_index();

	return k < 0 || npc[k].male;
}

int e_uc_party_number(int j)
{
	return j >= 0 && j < nparty ? npc[party[j]].number : -1;
}

int uc_party(int j)
{
	return j >= 0 && j < nparty ? party[j] : -1;
}

int e_uc_in_party(int number)
{
	for (int k = 0; k < nnpc; k++)
		if (npc[k].number == number)
			return in_party(k);
	return 0;
}

int e_uc_join(int number)
{
	for (int k = 0; k < nnpc; k++)
		if (npc[k].number == number) {
			party_add(k);
			return in_party(k);
		}
	return 0;
}

static void party_remove(int k)
{
	for (int j = 1; j < nparty; j++)
		if (party[j] == k) {
			memmove(&party[j], &party[j + 1], (size_t) (nparty - j - 1) * sizeof party[0]);
			nparty--;
			npc[k].status &= (uint16_t) ~0x0800;
			kind_join(k, 0);
			carried_okay(k, 0);
		}
}

void uc_party_leave(int k)
{
	party_remove(k);
}

/* ---- the intrinsics ---- */

static uint8_t told[0x100];     /* intrinsics not done yet, told once */
static int light_spell;         /* (CauseLight's ticks, counted in the dark) */
static int vehicle_ref, sailor_ref, barge_ref;     /* (flags 10, 20, 26: the original's CurrentVehicle, ActiveSailor, ActiveBarge) */
static int camera_ref;          /* the item the view is centred on (Camera_setCenterOn; 0: the avatar) */
static int speech_track = -1;   /* the speech last asked for (the original's SpeechTrack) */

void e_uc_speech(int track)
{
	/* (the original's Speech::play: the voice, else its text, ShowSpeechText 0x614 for the track) */
	speech_track = track;
	if (!e_speech_play(track))
		e_uc_request_function(0x614, 0, 1);
}

/* What a target value is (an item, or GetTarget's [item, x, y, z]): the NPC (index), else -1 and
 * the spot (and the item there, else 0). */
static int target_of(const struct Val *v, int *x, int *y, int *z, int *ref)
{
	int r = first_int(v), k = r != 0 ? npc_of_ref(r) : -1;

	*ref = 0;
	if (k >= 0)
		return k;
	if (r != 0 && place_of_ref(r, x, y, z)) {
		*ref = r;
		return -1;
	}
	*x = to_int(atom(v, 1));
	*y = to_int(atom(v, 2));
	*z = to_int(atom(v, 3));
	return -1;
}

static int arg_int(const struct Val *args, int n)  /* from 1 */
{
	return first_int(&args[-n]);
}

/* An intrinsic. 1 when it waits for the player (E_UC_ASK set; its result pushed on resuming). */
int e_uc_trace;

static int scripts_of(int ref);

/* The original's PlacePartyAround: the avatar at x, y, z, each of the others on the first cell
 * about it it can stand on (or there too); those told to wait stay (MoveObject, TeleportParty). */
static void place_party(int x, int y, int z);

void e_uc_place_party(int x, int y, int z)
{
	place_party(x, y, z);
}

static void place_party(int x, int y, int z)
{
	static const int8_t dx[8] = { 0, 1, 1, 1, 0, -1, -1, -1 }, dy[8] = { -1, -1, 0, 1, 1, 1, 0, -1 };

	kind_put(avatar_index(), x, y, z);
	for (int j = 0; j < nparty; j++) {
		int m = party[j], d;
		if (m == avatar_index() || (doing[m].depth && doing[m].level[0].kind == K_WAIT))
			continue;
		for (d = 0; d < 8; d++)
			if (e_can_stand(npc[m].tf, (int16_t) (x + dx[d]), (int16_t) (y + dy[d]), (uint8_t) z))
				break;
		if (d < 8)
			kind_put(m, x + dx[d], y + dy[d], z);
		else
			kind_put(m, x, y, z);
	}
}

/* The virtue stones' marks (Mark: where the avatar stood, kept by the stone's frame, the
 * original's in the stone itself; saved, MARK). */
static struct Mark { int16_t x, y; uint8_t z, set; } marks[8];
static struct Mark marks_saved[8];      /* (saved and read through: a load begins the world, marks
                                         * cleared, after it is read) */

static int intrinsic(int num, struct Val *args, int argc, struct Val *ret)
{
	int k;

	*ret = val_empty();
	if (e_uc_trace) {
		char text[200];
		int at = snprintf(text, sizeof text, "uc: 0x%02x(", num);
		for (int a = 1; a <= argc && at < 150; a++) {
			const struct Val *v = &args[-a];
			if (v->len <= 1)
				at += snprintf(text + at, sizeof text - (size_t) at, "%s%d", a > 1 ? "," : "", arg_int(args, a));
			else
				for (int e = 0; e < v->len && at < 150; e++)
					at += snprintf(text + at, sizeof text - (size_t) at, "%s%s%d%s", a > 1 && e == 0 ? "," : "",
						e == 0 ? "[" : " ", atom(v, e)->n, e == v->len - 1 ? "]" : "");
		}
		snprintf(text + at, sizeof text - (size_t) at, ")\n");
		eb_log(text);
	}
	switch (num) {
	case 0x00:                  /* Random: 1 to n */
		k = arg_int(args, 1);
		*ret = val_int(k > 0 ? rnd(k) + 1 : 1);
		return 0;
	case 0x03: {                /* SetSpeaker: npc's face, frame */
		k = arg_int(args, 1);
		run.speaker = k == UC_AVATAR ? 0 : k < 0 ? -k : k;
		run.speaker_frame = arg_int(args, 2);
		/* its place: where it is shown already, else a free one, else the one not speaking */
		int place = run.face[0] == run.speaker ? 0 : run.face[1] == run.speaker ? 1
			: run.face[0] < 0 ? 0 : run.face[1] < 0 ? 1 : !run.speaking;
		run.face[place] = run.speaker;
		run.face_frame[place] = run.speaker_frame;
		run.speaking = place;
		return 0;
	}
	case 0x04:                  /* CloseSpeaker */
		k = arg_int(args, 1);
		k = k == UC_AVATAR ? 0 : k < 0 ? -k : k;
		for (int j = 0; j < 2; j++)
			if (run.face[j] == k)
				run.face[j] = -1;
		if (run.face[run.speaking] < 0)
			run.speaking = run.face[!run.speaking] >= 0 ? !run.speaking : 0;
		run.speaker = run.face[run.speaking];
		return 0;
	case 0x91:                  /* ResetConvFace: the first speaker back */
		if (run.face[0] >= 0)
			run.speaking = 0;
		return 0;
	case 0x05:                  /* TurnOn: answers offered */
	case 0x06:                  /* TurnOff: answers withdrawn */
		for (k = 0; k < args[-1].len; k++) {
			const struct Atom *a = atom(&args[-1], k);
			if (a->type != A_TEXT)
				continue;
			if (num == 0x05)
				answer_add(a->s);
			else
				answer_remove(a->s);
		}
		return 0;
	case 0x07:                  /* PushKeys */
		if (depth_saved < UC_SAVED) {
			memcpy(saved[depth_saved], answers, (size_t) nanswers * sizeof answers[0]);
			nsaved[depth_saved++] = nanswers;
		}
		nanswers = 0;
		return 0;
	case 0x08:                  /* PopKeys */
		if (depth_saved > 0) {
			depth_saved--;
			nanswers = nsaved[depth_saved];
			memcpy(answers, saved[depth_saved], (size_t) nanswers * sizeof answers[0]);
		}
		return 0;
	case 0x09:                  /* ClearKeys */
		nanswers = 0;
		return 0;
	case 0x0a:                  /* GetInput: an answer picked, among those in the list given */
	case 0x0b:                  /* GetOrdInput: ... its place */
		if (argc >= 1 && args[-1].len > 0) {
			/* the list given is offered alone, the answers as they were after */
			if (depth_saved < UC_SAVED) {
				memcpy(saved[depth_saved], answers, (size_t) nanswers * sizeof answers[0]);
				nsaved[depth_saved++] = nanswers;
			}
			nanswers = 0;
			for (k = 0; k < args[-1].len; k++)
				if (atom(&args[-1], k)->type == A_TEXT)
					answer_add(atom(&args[-1], k)->s);
			run.wait_kind = num | 0x100;
		} else
			run.wait_kind = num;
		run.waiting = E_UC_ASK;
		return 1;
	case 0x1b:                  /* GetNpcObject */
	case 0x3a:                  /* GetNpcNumber */
		k = arg_int(args, 1);
		*ret = val_int(k == 0 ? ref_of_npc(avatar_index()) : k);
		return 0;
	case 0x1c:                  /* GetWorkType */
		k = npc_of_ref(arg_int(args, 1));
		*ret = val_int(k >= 0 && doing[k].depth ? doing[k].level[0].kind : 0);
		return 0;
	case 0x1d:                  /* SetWorkType: npc, work (the avatar's: the bed NapTime gives, 14) */
		k = npc_of_ref(arg_int(args, 1));
		if (k >= 0 && k == avatar_index())
			avatar_work = arg_int(args, 2);
		else if (k >= 0)
			kind_period(k, arg_int(args, 2));
		return 0;
	case 0x1e:                  /* JoinParty */
		party_add(npc_of_ref(arg_int(args, 1)));
		return 0;
	case 0x1f:                  /* LeaveParty */
		party_remove(npc_of_ref(arg_int(args, 1)));
		return 0;
	case 0x20:                  /* GetNpcProp: npc, property */
		k = npc_of_ref(arg_int(args, 1));
		if (k >= 0) {
			static const uint8_t no = 0;
			const uint8_t *p = &no;
			uint8_t female = !npc[k].male;
			switch (arg_int(args, 2)) {
			case 0: p = &npc[k].strength; break;
			case 1: p = &npc[k].dexterity; break;
			case 2: p = &npc[k].intelligence; break;
			case 3: p = &npc[k].hit_points; break;
			case 4: p = &npc[k].combat; break;
			case 5: p = &npc[k].mana; break;
			case 6: p = &npc[k].magic; break;
			case 7:             /* training points, experience */
			case 8:
				*ret = val_int(k < E_NPCS_MOST ? arg_int(args, 2) == 7 ? (int) (e_npc_more[k] >> 24)
					: (int) E_EXPERIENCE(e_npc_more[k]) : 0);
				return 0;
			case 9:             /* food */
				*ret = val_int(E_FOOD(&npc[k]));
				return 0;
			case 10: p = &female; break;
			}
			*ret = val_int(*p);
		}
		return 0;
	case 0x22:                  /* GetAvatarRef */
		*ret = val_int(UC_AVATAR);
		return 0;
	case 0x23:                  /* GetPartyList: the members, the avatar last */
	case 0x8d: {
		struct Atom *t = val_list(ret, nparty);
		for (k = 0; t != NULL && k < nparty; k++) {
			t[k].type = A_INT;
			t[k].n = (int16_t) ref_of_npc(party[nparty - 1 - k]);
			t[k].s = NULL;
		}
		return 0;
	}
	case 0x27: {                /* GetNPCName */
		struct Atom *t = val_list(ret, args[-1].len);
		for (k = 0; t != NULL && k < args[-1].len; k++) {
			int j = npc_of_ref(to_int(atom(&args[-1], k)));
			t[k].type = A_TEXT;
			t[k].n = 0;
			t[k].s = j >= 0 ? npc[j].name : "";
		}
		return 0;
	}
	case 0x38:                  /* GetHour */
		*ret = val_int(e_world_minutes() / 60);
		return 0;
	case 0x39:                  /* GameMinute */
		*ret = val_int(e_world_minutes() % 60);
		return 0;
	case 0x5a:                  /* AvatarSex: 1 for a woman */
		k = avatar_index();
		*ret = val_int(k >= 0 && !npc[k].male);
		return 0;
	case 0x5e:                  /* GetArraySize */
		*ret = val_int(args[-1].len);
		return 0;
	case 0x68:                  /* MouseExists */
		*ret = val_int(1);      /* (so Iolo does not tell the avatar to buy one) */
		return 0;
	case 0x88: {                /* GetItemFlag: item, flag */
		/* asleep, charmed, cursed, dead, 5, in the party, paralyzed, poisoned, protected */
		static const uint16_t bit[10] = { 0, 0x80, 0x100, 0x200, 0x8000, 0x400, 0x800, 0x1000,
			0x2000, 0x4000 };
		int f = arg_int(args, 2);
		k = npc_of_ref(arg_int(args, 1));
		if (f == 0)             /* invisible: an NPC's */
			*ret = val_int(k >= 0 && (npc[k].flags & 1));
		else if (f == 11) {     /* okay to take: an item's */
			struct EThing t;
			int h = held_of(arg_int(args, 1));
			*ret = val_int(h >= 0 ? e_held_okay(h) : k < 0 && thing_of(arg_int(args, 1), &t)
				? e_thing_okay(&t) : 1);
		} else if (f == 6)
			*ret = val_int(k >= 0 && in_party(k));
		else if (f == 10)       /* on a moving barge: the vehicle (whichever item) */
			*ret = val_int(vehicle_ref);
		else if (f == 20)       /* the active sailor */
			*ret = val_int(sailor_ref);
		else if (f == 26)       /* the active barge */
			*ret = val_int(barge_ref);
		else if (f == 21) {     /* okay to land: the item's barge */
			int x, y, z, b = e_barge_of_ref(arg_int(args, 1));
			if (b < 0 && place_of_ref(arg_int(args, 1), &x, &y, &z))
				b = e_barge_under((int16_t) x, (int16_t) y);
			*ret = val_int(b >= 0 && e_barge_okay_to_land(b));
		} else if (f == 16)
			*ret = val_int(dont_move);
		else if (k >= 0 && f >= 1 && f <= 9)
			*ret = val_int((npc[k].status & bit[f]) != 0);
		else
			*ret = val_int(0);
		return 0;
	}
	case 0x10:                  /* DieRoll: low to high */
		k = arg_int(args, 2) - arg_int(args, 1) + 1;
		*ret = val_int(arg_int(args, 1) + (k > 0 ? rnd(k) : 0));
		return 0;
	case 0x18: {                /* GetCoord: x, y, z */
		int x, y, z;
		if (!place_of_ref(arg_int(args, 1), &x, &y, &z))
			return 0;
		struct Atom *t = val_list(ret, 3);
		if (t != NULL) {
			int c[3] = { x, y, z };
			for (k = 0; k < 3; k++) {
				t[k].type = A_INT;
				t[k].n = (int16_t) c[k];
				t[k].s = NULL;
			}
		}
		return 0;
	}
	case 0x19: {                /* GetDist: the greater of the deltas across and down */
		int x0, y0, z0, x1, y1, z1;
		*ret = val_int(place_of_ref(arg_int(args, 1), &x0, &y0, &z0)
			&& place_of_ref(arg_int(args, 2), &x1, &y1, &z1) ? far_of(x0, y0, x1, y1) : 0);
		return 0;
	}
	case 0x21:                  /* SetNpcProp: npc, property, by */
		k = npc_of_ref(arg_int(args, 1));
		if (k >= 0) {
			uint8_t *p = NULL;
			switch (arg_int(args, 2)) {
			case 0: p = &npc[k].strength; break;
			case 1: p = &npc[k].dexterity; break;
			case 2: p = &npc[k].intelligence; break;
			case 3: p = &npc[k].hit_points; break;
			case 4: p = &npc[k].combat; break;
			case 5: p = &npc[k].mana; break;
			case 6: p = &npc[k].magic; break;
			case 7:             /* training points */
				if (k < E_NPCS_MOST) {
					int t = (int) (e_npc_more[k] >> 24) + arg_int(args, 3);
					t = t < 0 ? 0 : t > 255 ? 255 : t;
					e_npc_more[k] = (e_npc_more[k] & 0xffffff) | (uint32_t) t << 24;
				}
				break;
			case 8:             /* experience: awarded (half, and its training points) */
				kind_award(k, arg_int(args, 3));
				break;
			case 9:             /* food (Npc_changeFood: 0-31) */
				E_SET_FOOD(&npc[k], E_FOOD(&npc[k]) + arg_int(args, 3));
				break;
			}
			if (p != NULL)
				*p = (uint8_t) (*p + arg_int(args, 3));
		}
		return 0;
	case 0x28: {                /* CountObjects: in an NPC, a container or the party; type,
	                             * quality, frame (UC_ALL: any) */
		int who = arg_int(args, 1), type = arg_int(args, 2), q = arg_int(args, 3), f = arg_int(args, 4);
		int n = 0;
		type = type == UC_ALL ? -1 : type;
		q = q == UC_ALL ? -1 : q;
		f = f == UC_ALL ? -1 : f;
		if (who == UC_PARTY)
			for (k = 0; k < nparty; k++)
				n += e_held_count(E_HELD_ON(npc[party[k]].number), type, q, f);
		else if (in_of_ref(who) != NOWHERE)
			n = e_held_count(in_of_ref(who), type, q, f);
		*ret = val_int(n);
		return 0;
	}
	case 0x2a: {                /* GetContItems: container, type, quality, frame */
		int in = in_of_ref(arg_int(args, 1)), type = arg_int(args, 2), q = arg_int(args, 3);
		int f = arg_int(args, 4), n = 0;
		int16_t refs[48];
		type = type == UC_ALL ? -1 : type;
		q = q == UC_ALL ? -1 : q;
		f = f == UC_ALL ? -1 : f;
		for (k = in == NOWHERE ? -1 : e_held_find(in, type, q, f, -1); k >= 0 && n < 48;
			k = e_held_find(in, type, q, f, k))
			refs[n++] = (int16_t) ref_of_held(k);
		struct Atom *t = val_list(ret, n);
		for (k = 0; t != NULL && k < n; k++) {
			t[k].type = A_INT;
			t[k].n = refs[k];
			t[k].s = NULL;
		}
		return 0;
	}
	case 0x2b: {                /* RemovePartyItems: count, type, quality, frame; 0 when the
	                             * party has too few */
		int count = arg_int(args, 1), type = arg_int(args, 2), q = arg_int(args, 3), f = arg_int(args, 4);
		int have = 0;
		q = q == UC_ALL ? -1 : q;
		f = f == UC_ALL ? -1 : f;
		for (k = 0; k < nparty; k++)
			have += e_held_count(E_HELD_ON(npc[party[k]].number), type, q, f);
		if (have < count) {
			*ret = val_int(0);
			return 0;
		}
		for (k = 0; k < nparty && count > 0; k++) {
			int in = E_HELD_ON(npc[party[k]].number), i;
			while (count > 0 && (i = e_held_find(in, type, q, f, -1)) >= 0) {
				int n = e_held_quantity(i);
				if (n <= count) {
					count -= n;
					e_held_remove(i);
				} else {
					e_held_set_quantity(i, n - count);
					count = 0;
				}
			}
		}
		*ret = val_int(1);
		return 0;
	}
	case 0x2c: {                /* AddPartyItems: count, type, quality, frame, temporary; the
	                             * members who took some (a stack of at most 100 at a time,
	                             * each to the first who can carry it) */
		int count = arg_int(args, 1), type = arg_int(args, 2) & 0x3ff, q = arg_int(args, 3);
		int f = arg_int(args, 4), member = 0, mask = 0, n = 0;
		int16_t refs[PARTY_MOST];
		/* (the jug Lady Jehanne and Betra sell: their tables, 0x8a1 and 0x853, have 6 for its
		 * type and any frame, where the bottle's (616) frame 6, the jug, was meant: a ground
		 * tile's type is no item, and the original gives a thing that cannot be got rid of) */
		if (type == 6 && f == UC_ALL) {
			type = 616;
			f = 6;
		}
		f = f == UC_ALL ? 0 : f;
		q = q == UC_ALL ? 0 : q;
		if (count <= 0) {
			*ret = val_int(1);
			return 0;
		}
		if (f >= e_shape_frames((uint16_t) type))
			f = 0;
		while (count > 0 && member < nparty) {
			int counted = e_shape_class(type) == 3, amount = counted ? (count > 100 ? 100 : count) : 1;
			int i = e_held_add((uint16_t) (type | f << 10), (uint8_t) (counted ? 0x80 : q), E_HELD_LOOSE);
			if (i < 0)
				break;
			if (counted)
				e_held_set_quantity(i, amount);
			int in = E_HELD_ON(npc[party[member]].number);
			if (e_held_place(i, in, strength_for(in)) != 0) {
				e_held_remove(i);
				member++;
			} else {
				mask |= 1 << member;
				count -= amount;
			}
		}
		for (k = nparty - 1; k >= 0; k--)
			if (mask & 1 << k)
				refs[n++] = (int16_t) ref_of_npc(party[k]);
		if (n == 0) {
			*ret = val_int(0);
			return 0;
		}
		struct Atom *t = val_list(ret, n);
		for (k = 0; t != NULL && k < n; k++) {
			t[k].type = A_INT;
			t[k].n = refs[k];
			t[k].s = NULL;
		}
		return 0;
	}
	case 0x24:                  /* CreateNewObject: type; it is then the one to put somewhere */
		if (e_held_ok(dragged) && e_held_in(dragged) == E_HELD_LOOSE)
			e_held_remove(dragged);
		dragged = e_held_add((uint16_t) (arg_int(args, 1) & 0x3ff), 0, E_HELD_LOOSE);
		if (dragged >= 0 && e_shape_class(arg_int(args, 1) & 0x3ff) == 3)
			e_held_set_quality(dragged, 1);
		e_held_set_okay(dragged, 1);    /* (the original's: made free to take) */
		*ret = val_int(ref_of_held(dragged));
		return 0;
	case 0x25: {                /* SetLastCreated: an item taken up, to be put somewhere */
		struct EThing t;
		int i = held_of(arg_int(args, 1));
		*ret = val_int(0);
		if (e_held_ok(dragged) && e_held_in(dragged) == E_HELD_LOOSE && dragged != i)
			e_held_remove(dragged);
		dragged = -1;
		if (i >= 0) {
			e_held_place(i, E_HELD_LOOSE, 0);
			dragged = i;
		} else if (thing_of(arg_int(args, 1), &t)) {
			int q = e_thing_quality(&t), free = e_thing_okay(&t);
			if (e_thing_remove(&t))
				dragged = e_held_add(t.tf, (uint8_t) (q < 0 ? 0 : q), E_HELD_LOOSE);
			if (dragged >= 0 && !free)
				e_held_set_okay(dragged, 0);
		}
		*ret = val_int(dragged >= 0);
		return 0;
	}
	case 0x26: {                /* PopToMap: the item taken up put at x, y, z (one value: gone) */
		const struct Val *where = &args[-1];
		struct EThing t;
		*ret = val_int(0);
		if (!e_held_ok(dragged) || e_held_in(dragged) != E_HELD_LOOSE)
			return 0;
		if (where->len == 3 && !e_thing_add(e_held_tf(dragged), (int16_t) to_int(atom(where, 0)),
				(int16_t) to_int(atom(where, 1)), (uint8_t) to_int(atom(where, 2)), &t))
			return 0;
		if (where->len != 1 && where->len != 3)
			return 0;
		if (where->len == 3) {
			if (nput == PUT)
				memmove(&put[0], &put[1], (PUT - 1) * sizeof put[0]);
			else
				nput++;
			put[nput - 1].held = (int16_t) ref_of_held(dragged);
			put[nput - 1].world = (int16_t) e_thing_ref(&t);
		}
		e_held_remove(dragged);
		dragged = -1;
		*ret = val_int(1);
		return 0;
	}
	case 0x36: {                /* PopToNPC: the item taken up given to an NPC or container */
		int in = in_of_ref(arg_int(args, 1));
		*ret = val_int(0);
		if (!e_held_ok(dragged) || in == NOWHERE || e_held_place(dragged, in, strength_for(in)) != 0)
			return 0;
		if (e_shape_class(e_held_tf(dragged) & 0x3ff) == 3)
			e_held_set_quality(dragged, 0x80 | e_held_quantity(dragged));
		dragged = -1;
		*ret = val_int(1);
		return 0;
	}
	case 0x67:                  /* WearingFellowship: the medallion's frame 1 on the avatar */
		for (k = e_held_find(E_HELD_ON(0), 955, -1, 1, -1); k >= 0; k = e_held_find(E_HELD_ON(0), 955, -1, 1, k))
			if (e_held_in(k) == E_HELD_ON(0))
				break;
		*ret = val_int(k >= 0);
		return 0;
	case 0x33:                  /* ClickOnItem: what the player points at, [item, x, y, z] */
		run.wait_kind = num;
		run.waiting = E_UC_TARGET;
		return 1;
	case 0x0c:                  /* InputNumericValue: low, high, step, initial */
		for (k = 0; k < 4; k++)
			run.number[k] = (int16_t) arg_int(args, k + 1);
		run.wait_kind = num;
		run.waiting = E_UC_NUMBER;
		return 1;
	case 0x2f: {                /* IsNPCNear: on the screen, and (an NPC) awake */
		int x, y, z;
		k = npc_of_ref(arg_int(args, 1));
		*ret = val_int(place_of_ref(arg_int(args, 1), &x, &y, &z) && x >= me_x - 20 && x < me_x + 20
			&& y >= me_y - 12 && y < me_y + 13 && (k < 0 || !(npc[k].status & 0x8080)));
		return 0;
	}
	case 0x37:                  /* IsDead */
		k = npc_of_ref(arg_int(args, 1));
		*ret = val_int(k >= 0 && (npc[k].status & 0x8000) != 0);
		return 0;
	case 0x3b:                  /* GetTime: the part of the day, an eighth */
		*ret = val_int(e_world_minutes() / 180);
		return 0;
	case 0x3c:                  /* GetAlignment */
		k = npc_of_ref(arg_int(args, 1));
		*ret = val_int(k >= 0 ? (npc[k].status & 0x18) >> 3 : 0);
		return 0;
	case 0x3d:                  /* SetAlignment */
		k = npc_of_ref(arg_int(args, 1));
		if (k >= 0)
			npc[k].status = (uint16_t) ((npc[k].status & ~0x18u) | ((arg_int(args, 2) << 3) & 0x18));
		return 0;
	case 0x89:                  /* SetItemFlag, ClearItemFlag: an NPC's (the status bits) */
	case 0x8a: {
		static const uint16_t bit[10] = { 0, 0x80, 0x100, 0x200, 0x8000, 0x400, 0x800, 0x1000,
			0x2000, 0x4000 };
		int f = arg_int(args, 2);
		if (f == 16) {
			dont_move = (uint8_t) (num == 0x89);    /* (the avatar's, whichever item) */
			return 0;
		}
		if (f == 10 || f == 20 || f == 26) {
			/* the vehicle, the sailor, the barge: the item given (whoever it is set on) */
			int v = num == 0x89 ? arg_int(args, 1) : 0;
			if (f == 10)
				vehicle_ref = v;
			else if (f == 20)
				sailor_ref = v;
			else
				barge_ref = v;
			return 0;
		}
		if (f == 11) {          /* okay to take: a held item's, a world container's */
			int h = held_of(arg_int(args, 1));
			struct EThing t;
			if (h >= 0)
				e_held_set_okay(h, num == 0x89);
			else if (npc_of_ref(arg_int(args, 1)) < 0 && thing_of(arg_int(args, 1), &t))
				e_thing_set_okay(&t, num == 0x89);
			return 0;
		}
		k = npc_of_ref(arg_int(args, 1));
		if (k < 0)
			return 0;
		if (f == 0) {
			if (num == 0x89)
				npc[k].flags |= 1;
			else
				npc[k].flags &= (uint8_t) ~1;
		} else if (f == 6) {
			if (num == 0x89)
				party_add(k);
			else
				party_remove(k);
		} else if (f == 2) {
			if (num == 0x89)
				kind_charm(k, 1);       /* (the original's: to the good side) */
			else
				kind_uncharm(k);
		} else if (f >= 1 && f <= 9) {
			if (num == 0x89)
				npc[k].status |= bit[f];
			else
				npc[k].status &= (uint16_t) ~bit[f];
			if (f == 4 && num == 0x8a && k == avatar_index())
				dont_move = 0;  /* (the avatar alive again, after its death: back in the world) */
		}
		return 0;
	}
	case 0x0d: {                /* SetItemShape: item, type (the original's order) */
		struct EThing t;
		int i = held_of(arg_int(args, 1));
		if (i >= 0)
			e_held_set_tf(i, (uint16_t) ((e_held_tf(i) & ~0x3ffu) | (arg_int(args, 2) & 0x3ff)));
		else if (thing_of(arg_int(args, 1), &t))
			e_thing_set(&t, (uint16_t) ((t.tf & ~0x3ffu) | (arg_int(args, 2) & 0x3ff)));
		return 0;
	}
	case 0x0e: {                /* FindNearest: item, type, distance (-1: 20) */
		int x, y, z, type = arg_int(args, 2), far = arg_int(args, 3);
		static struct EThing found[48];
		if (far == -1)
			far = 20;
		*ret = val_int(0);
		if (type < 0 || !place_of_ref(arg_int(args, 1), &x, &y, &z))
			return 0;
		int n = e_things((uint16_t) type, (int16_t) (x - far), (int16_t) (y - far), (int16_t) (x + far),
			(int16_t) (y + far), found, 48), best = -1, best_far = 0;
		for (k = 0; k < n; k++) {
			int d = far_of(x, y, found[k].x, found[k].y);
			if (best < 0 || d < best_far) {
				best = k;
				best_far = d;
			}
		}
		if (best >= 0)
			*ret = val_int(e_thing_ref(&found[best]));
		return 0;
	}
	case 0x0f:                  /* Sfx: at the avatar */
		e_sound(arg_int(args, 1), me_x, me_y);
		return 0;
	case 0x11:                  /* GetItemShape */
	case 0x12: {                /* GetItemFrame */
		struct EThing t;
		k = npc_of_ref(arg_int(args, 1));
		uint16_t tf = k >= 0 ? npc[k].tf : held_of(arg_int(args, 1)) >= 0 ? e_held_tf(held_of(arg_int(args, 1)))
			: thing_of(arg_int(args, 1), &t) ? t.tf : 0;
		*ret = val_int(num == 0x11 ? tf & 0x3ff : tf >> 10 & 31);
		return 0;
	}
	case 0x13: {                /* SetItemFrame: item, frame */
		struct EThing t;
		int i = held_of(arg_int(args, 1));
		if (i >= 0)
			e_held_set_tf(i, (uint16_t) ((e_held_tf(i) & ~(31u << 10)) | (uint16_t) (arg_int(args, 2) & 31) << 10));
		else if (thing_of(arg_int(args, 1), &t))
			e_thing_set(&t, (uint16_t) ((t.tf & ~(31u << 10)) | (uint16_t) (arg_int(args, 2) & 31) << 10));
		return 0;
	}
	case 0x6b: {                /* GetItemFrameRot: item: its frame (32 on: turned) */
		struct EThing t;
		int i = held_of(arg_int(args, 1)), tf = -1;
		k = npc_of_ref(arg_int(args, 1));
		if (k >= 0)
			tf = npc[k].tf;
		else if (i >= 0)
			tf = e_held_tf(i);
		else if (thing_of(arg_int(args, 1), &t))
			tf = t.tf;
		*ret = val_int(tf < 0 ? 0 : (tf >> 10 & 31) | (tf & 0x8000 ? 32 : 0));
		return 0;
	}
	case 0x6c: {                /* SetItemFrameRot: item, frame (0-63, 32: turned) */
		struct EThing t;
		int v = arg_int(args, 2) & 63, i = held_of(arg_int(args, 1));
		k = npc_of_ref(arg_int(args, 1));
		if (k >= 0)
			kind_script_frame(k, v);
		else if (i >= 0)
			e_held_set_tf(i, (uint16_t) ((e_held_tf(i) & 0x3ff) | v << 10));
		else if (thing_of(arg_int(args, 1), &t))
			e_thing_set(&t, (uint16_t) ((t.tf & 0x3ff) | v << 10));
		return 0;
	}
	case 0x59:                  /* Earthquake: game frames to shake */
		quake = (uint8_t) (arg_int(args, 1) < 0 ? 0 : arg_int(args, 1) > 255 ? 255 : arg_int(args, 1));
		return 0;
	case 0x70:                  /* RestoreMouseCursor (no mouse) */
		return 0;
	case 0x14:                  /* GetQuality */
	case 0x16: {                /* GetItemQuantity (its quality byte, for those counted) */
		struct EThing t;
		int i = held_of(arg_int(args, 1));
		if (i >= 0) {
			*ret = val_int(num == 0x14 ? e_held_quality(i) : e_held_quantity(i));
			return 0;
		}
		k = thing_of(arg_int(args, 1), &t) ? e_thing_quality(&t) : 0;
		*ret = val_int(k < 0 ? 0 : num == 0x16 && k == 0 ? 1 : k);
		return 0;
	}
	case 0x15: {                /* SetQuality: item, quality; whether it has one */
		struct EThing t;
		int ref = put_ref(arg_int(args, 1));    /* (one made and put in the world in this run: the
		                                         * Orb of the Moons' gate, its quality where it leads) */
		if (held_of(ref) < 0 && thing_of(ref, &t))
			*ret = val_int(e_thing_set_quality(&t, (uint8_t) arg_int(args, 2)));
		else
			*ret = val_int(e_held_set_quality(held_of(ref), arg_int(args, 2)));
		return 0;
	}
	case 0x17:                  /* SetQuantity: item, count; whether it has one */
		*ret = val_int(e_held_set_quantity(held_of(arg_int(args, 1)), arg_int(args, 2)));
		return 0;
	case 0x31:                  /* IsNpc */
		*ret = val_int(npc_of_ref(arg_int(args, 1)) >= 0);
		return 0;
	case 0x35: {                /* FindNearby: item or place, type, radius, flags */
		static struct EThing found[64];
		int x, y, z, type = arg_int(args, 2), r = arg_int(args, 3), n = 0;
		int16_t refs[80];
		const struct Val *where = &args[-1];
		if (where->len == 1) {
			if (!place_of_ref(first_int(where), &x, &y, &z))
				return 0;
		} else if (where->len >= 2) {
			x = to_int(atom(where, where->len == 4 ? 1 : 0));
			y = to_int(atom(where, where->len == 4 ? 2 : 1));
		} else
			return 0;
		if (type == UC_ALL || type < 0) {
			/* all about. Unless only people are asked for (the mask's 4 or 8), the things
			 * that can be moved: a barge's script tells a carpet from a cart and a ship by what
			 * lies about its rider, a drawbridge's whether anything is on it */
			int m = arg_int(args, 4) & 12 ? 0 : e_things_far(E_THINGS_ANY, (int16_t) (x - r), (int16_t) (y - r),
				(int16_t) (x + r), (int16_t) (y + r), found, 64);
			for (k = 0; k < m; k++) {
				int ref = e_thing_ref(&found[k]);
				if (ref != 0)
					refs[n++] = (int16_t) ref;
			}
			/* and the NPCs (what the conversations look for) */
			for (k = 0; k < nnpc && n < 80; k++) {
				int nx, ny, nz;
				if (place_of_ref(ref_of_npc(k), &nx, &ny, &nz) && far_of(x, y, nx, ny) <= r)
					refs[n++] = (int16_t) ref_of_npc(k);
			}
		} else {
			int m = e_things_far((uint16_t) type, (int16_t) (x - r), (int16_t) (y - r), (int16_t) (x + r),
				(int16_t) (y + r), found, 48);
			for (k = 0; k < m; k++)
				refs[n++] = (int16_t) e_thing_ref(&found[k]);
			for (k = 0; k < nnpc && n < 48; k++)
				if ((npc[k].tf & 0x3ff) == type && !(npc[k].status & 0x8000) && far_of(x, y, npc[k].x, npc[k].y) <= r)
					refs[n++] = (int16_t) ref_of_npc(k);    /* (not the dead: gone from the world, a
					                                         * body left; the Tetrahedron's guardian) */
		}
		struct Atom *t = val_list(ret, n);
		for (k = 0; t != NULL && k < n; k++) {
			t[k].type = A_INT;
			t[k].n = refs[k];
			t[k].s = NULL;
		}
		return 0;
	}
	case 0x40: {                /* ItemSay: item, text (over an NPC) */
		k = npc_of_ref(arg_int(args, 1));
		const struct Atom *a = atom(&args[-2], 0);
		if (k >= 0 && a->type == A_TEXT)
			e_bark(k == avatar_index() ? 0 : in_slot(k), a->s, 15 * TICK_BLANKS);
		return 0;
	}
	case 0x6f: {                /* RemoveItem */
		struct EThing t;
		int i = held_of(arg_int(args, 1));
		if (i >= 0) {
			e_held_remove(i);
			if (i == dragged)
				dragged = -1;
		} else if (thing_of(arg_int(args, 1), &t))
			e_thing_remove(&t);
		return 0;
	}
	case 0x86: {                /* PlaySoundEffect2: sound, item */
		int x, y, z;
		if (place_of_ref(arg_int(args, 2), &x, &y, &z))
			e_sound(arg_int(args, 1), (int16_t) x, (int16_t) y);
		return 0;
	}
	case 0x30: {                /* FindNearbyAvatar: the items of a type about the avatar */
		static struct EThing found[48];
		int16_t wx0, wy0, wx1, wy1;
		e_near_window(&wx0, &wy0, &wx1, &wy1);
		int type = arg_int(args, 1), nn = 0;
		int16_t who[16];
		int n = type < 0 ? 0 : e_things((uint16_t) type, wx0, wy0, wx1, wy1, found, 48);
		/* (and the NPCs of the type there: the wisps the Emps' whistle calls) */
		for (k = 0; k < nnpc && nn < 16 && type >= 0; k++)
			if ((npc[k].tf & 0x3ff) == type && !(npc[k].status & 0x8000) && npc[k].x >= wx0 && npc[k].x <= wx1
				&& npc[k].y >= wy0 && npc[k].y <= wy1)
				who[nn++] = (int16_t) ref_of_npc(k);
		struct Atom *t = val_list(ret, n + nn);
		for (k = 0; t != NULL && k < n + nn; k++) {
			t[k].type = A_INT;
			t[k].n = k < n ? (int16_t) e_thing_ref(&found[k]) : who[k - n];
			t[k].s = NULL;
		}
		return 0;
	}
	case 0x3e: {                /* MoveObject: item (the party: all of it), [x, y, z] */
		const struct Val *to = &args[-2];
		struct EThing t, put;
		if (to->len < 3)
			return 0;
		int x = to_int(atom(to, 0)), y = to_int(atom(to, 1)), z = to_int(atom(to, 2));
		if (arg_int(args, 1) == UC_PARTY) {
			place_party(x, y, z);
			return 0;
		}
		k = npc_of_ref(arg_int(args, 1));
		if (k >= 0)
			kind_put(k, x, y, z);
		else if (thing_of(arg_int(args, 1), &t) && e_thing_remove(&t))
			e_thing_add(t.tf, (int16_t) x, (int16_t) y, (uint8_t) z, &put);
		return 0;
	}
	case 0x1a:                  /* GetDir (FindDirection): as DirectionFrom */
	case 0x87: {                /* DirectionFrom: item, to an item or [x, y]: 0-7, north clockwise */
		int x, y, z, tx, ty, tz;
		const struct Val *to = &args[-2];
		*ret = val_int(0);
		if (!place_of_ref(arg_int(args, 1), &x, &y, &z))
			return 0;
		if (to->len >= 2) {
			tx = to_int(atom(to, 0));
			ty = to_int(atom(to, 1));
		} else if (!place_of_ref(first_int(to), &tx, &ty, &tz))
			return 0;
		int dx = tx - x, dy = ty - y, ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
		/* within half a step of a side: that side; else the corner between */
		int sx = ax * 2 < ay ? 0 : dx < 0 ? -1 : dx > 0, sy = ay * 2 < ax ? 0 : dy < 0 ? -1 : dy > 0;
		k = e_way_of(sx, sy);
		*ret = val_int(k < 0 ? 0 : k);
		return 0;
	}
	case 0x29: {                /* FindItem: where ([x, y, z]: that cell; the party: what it carries;
	                             * UC_ALL: about the view; an NPC or container: in it), type,
	                             * quality, frame (UC_ALL: any): the first found, or 0 */
		int type = arg_int(args, 2), q = arg_int(args, 3), f = arg_int(args, 4), x, y, z;
		const struct Val *where = &args[-1];
		type = type == UC_ALL ? -1 : type;
		q = q == UC_ALL ? -1 : q;
		f = f == UC_ALL ? -1 : f;
		*ret = val_int(0);
		if (where->len == 3 || (where->len == 1 && first_int(where) == UC_ALL)) {
			static struct EThing found[24];
			int16_t x0, y0, x1, y1;
			if (where->len == 3) {
				x0 = x1 = (int16_t) to_int(atom(where, 0));
				y0 = y1 = (int16_t) to_int(atom(where, 1));
			} else
				e_near_window(&x0, &y0, &x1, &y1);
			int n = type >= 0 ? e_things((uint16_t) type, x0, y0, x1, y1, found, 24) : 0;
			for (k = 0; k < n; k++)
				if ((f < 0 || (found[k].tf >> 10 & 31) == f) && (q < 0 || e_thing_quality(&found[k]) == q)) {
					*ret = val_int(e_thing_ref(&found[k]));
					break;
				}
			(void) x, (void) y, (void) z;
			return 0;
		}
		int who = first_int(where), i = -1;
		if (who == UC_PARTY) {
			for (k = 0; k < nparty && i < 0; k++)
				i = e_held_find(E_HELD_ON(npc[party[k]].number), type, q, f, -1);
		} else if (in_of_ref(who) != NOWHERE)
			i = e_held_find(in_of_ref(who), type, q, f, -1);
		if (i >= 0)
			*ret = val_int(E_HELD_REF + i);
		return 0;
	}
	case 0x42: {                /* GetLift (Item_getZ): its level */
		int x, y, z;
		*ret = val_int(place_of_ref(arg_int(args, 1), &x, &y, &z) ? z : 0);
		return 0;
	}
	case 0x43: {                /* SetLift: the item to level z where it is */
		int x, y, z;
		struct EThing t;
		int lift = arg_int(args, 2);
		k = npc_of_ref(arg_int(args, 1));
		if (!place_of_ref(arg_int(args, 1), &x, &y, &z) || lift < 0 || lift > 15)
			return 0;
		if (k >= 0)
			kind_put(k, x, y, lift);
		else if (thing_of(arg_int(args, 1), &t))
			e_thing_lift(&t, (uint8_t) lift);   /* (the same item after: a portcullis raised a
			                                     * level at a time by its script, 0x607) */
		return 0;
	}
	case 0x4a: {                /* RollToWin: attack, defence (the original's: 1-30; 1 loses, 30
	                             * wins, else roll + attack - defence at least 15) */
		int roll = rnd(30) + 1;
		*ret = val_int(roll == 1 ? 0 : roll == 30 ? 1 : roll + (int8_t) arg_int(args, 1) - (int8_t) arg_int(args, 2) >= 15);
		return 0;
	}
	case 0x5f: {                /* MarkStone: the stone marked where the avatar stands */
		int x, y, z;
		struct EThing t;
		int i = held_of(arg_int(args, 1));
		uint16_t tf = i >= 0 ? e_held_tf(i) : thing_of(arg_int(args, 1), &t) ? t.tf : 0;
		if (tf != 0 && place_of_ref(UC_AVATAR, &x, &y, &z)) {
			int m = tf >> 10 & 7;
			marks[m].x = (int16_t) x;
			marks[m].y = (int16_t) y;
			marks[m].z = (uint8_t) z;
			marks[m].set = 1;
		}
		return 0;
	}
	case 0x60: {                /* RecallStone: the party to the stone's mark (unmarked, one lying in
	                             * the world: where it lies) */
		struct EThing t;
		int i = held_of(arg_int(args, 1));
		uint16_t tf = i >= 0 ? e_held_tf(i) : thing_of(arg_int(args, 1), &t) ? t.tf : 0;
		int m = tf >> 10 & 7;
		if (tf != 0 && marks[m].set)
			place_party(marks[m].x, marks[m].y, marks[m].z);
		else if (i < 0 && tf != 0)
			place_party(t.x, t.y, t.z);
		return 0;
	}
	case 0x7f: {                /* BarkInGump (ItemSay2): a line over the item in its gump (said over
	                             * it where it is, as a bark: the gumps' own not yet) */
		const struct Atom *a = atom(&args[-2], 0);
		int x, y, z;
		struct EThing t;
		k = npc_of_ref(arg_int(args, 1));
		if (a->type != A_TEXT)
			return 0;
		if (k >= 0)
			e_bark(k == avatar_index() ? 0 : in_slot(k), a->s, 15 * TICK_BLANKS);
		else if (thing_of(arg_int(args, 1), &t))
			e_bark_item(t.tf, t.x, t.y, t.z, a->s, 15 * TICK_BLANKS);
		else if (place_of_ref(UC_AVATAR, &x, &y, &z))
			e_bark(0, a->s, 15 * TICK_BLANKS);
		return 0;
	}
	case 0x80:                  /* CloseGump: the item's gump shut (the gumps all: one item's not
	                             * told apart yet) */
		e_inv_close();
		return 0;
	case 0x8b:                  /* SetPathFailure: the function run when a path fails (PathRunUsecode
	                             * walks none here: it never fails) */
		return 0;
	case 0x8f:                  /* PlaySpeechWait: the track played (not waited for here), or 0 */
		speech_track = arg_int(args, 1);
		*ret = val_int(e_speech_play(speech_track));
		return 0;
	case 0x96: {                /* AOrAn: "an" before a vowel, else "a" */
		const struct Atom *a = atom(&args[-1], 0);
		char c = a->type == A_TEXT && a->s != NULL ? a->s[0] : 0;
		*ret = val_text(strchr("AEIOUaeiou", c) != NULL && c ? "an" : "a");
		return 0;
	}
	case 0x55:                  /* BookMode: what is said next is read in the item's book or scroll */
		k = held_of(arg_int(args, 1));
		{
			struct EThing t;
			int type = k >= 0 ? e_held_tf(k) & 0x3ff : thing_of(arg_int(args, 1), &t) ? t.tf & 0x3ff : 0;
			run.book = type == 797 ? 2 : 3;
		}
		return 0;
	case 0x32: {                /* DisplayRunes: gump, its lines: a sign shown till it is let go */
		const struct Val *lines = &args[-2];
		size_t at = 0;
		run.say[0] = 0;
		for (k = 0; k < lines->len && at + 2 < sizeof run.say; k++) {
			const struct Atom *a = atom(lines, k);
			if (a->type != A_TEXT)
				continue;
			int w = snprintf(run.say + at, sizeof run.say - at, "%s%s", at ? "\r" : "", a->s);
			at = w < 0 ? at : at + (size_t) w >= sizeof run.say ? sizeof run.say - 1 : at + (size_t) w;
		}
		run.sign = (int16_t) arg_int(args, 1);
		run.wait_kind = num;
		run.waiting = E_UC_SIGN;
		return 1;
	}
	case 0x62:                  /* IsPcInside */
		*ret = val_int(e_inside());
		return 0;
	case 0x69:                  /* GetSpeechTrack: the last asked for */
		*ret = val_int(speech_track);
		return 0;
	case 0x6e: {                /* GetContainer: what a held item is in (an NPC, a container) */
		int i = held_of(arg_int(args, 1)), in = e_held_in(i);
		*ret = val_int(i < 0 || in == E_HELD_LOOSE ? 0 : in >= 0 ? ref_of_held(in)
			: E_HELD_IS_WORLD(in) ? E_HELD_WORLD(0) - in + 1
			: E_HELD_ON(0) - in == 0 ? UC_AVATAR : -(E_HELD_ON(0) - in));
		return 0;
	}
	case 0x72: {                /* IsReadied: npc, slot, type, frame (held on it: slots not kept) */
		int in = in_of_ref(arg_int(args, 1)), type = arg_int(args, 3), f = arg_int(args, 4);
		*ret = val_int(0);
		for (k = in == NOWHERE ? -1 : e_held_find(in, type, -1, f == UC_ALL ? -1 : f, -1); k >= 0;
			k = e_held_find(in, type, -1, f == UC_ALL ? -1 : f, k))
			if (e_held_in(k) == in)
				*ret = val_int(1);
		return 0;
	}
	case 0x7d:                  /* PathRunUsecode: [x, y, z], function, item, event: the walk not
	                             * walked (the item used is at hand), the function run after */
		pending.function = (int16_t) arg_int(args, 2);
		pending.item = (int16_t) put_ref(arg_int(args, 3));    /* (one made and put in the world in
		                                                         * this run: the world's, as the Orb of
		                                                         * the Moons' gate; the run after has
		                                                         * no other way to it) */
		pending.event = (int16_t) arg_int(args, 4);
		pending.set = 1;
		*ret = val_int(1);
		return 0;
	case 0x85: {                /* IsNotBlocked: [x, y, z], type, frame: it fits there */
		const struct Val *at = &args[-1];
		if (at->len < 3) {
			*ret = val_int(0);
			return 0;
		}
		uint16_t tf = (uint16_t) ((arg_int(args, 2) & 0x3ff) | (arg_int(args, 3) & 31) << 10);
		*ret = val_int(e_can_stand(tf, (int16_t) to_int(atom(at, 0)), (int16_t) to_int(atom(at, 1)),
			(uint8_t) to_int(atom(at, 2))));
		return 0;
	}
	case 0x65:                  /* GetClock: hours since timer n was set */
		k = arg_int(args, 1);
		*ret = val_int(k >= 0 && k < UC_TIMERS ? e_world_hours() - timers[k] : 0);
		return 0;
	case 0x66:                  /* SetClock: timer n set to now */
		k = arg_int(args, 1);
		if (k >= 0 && k < UC_TIMERS)
			timers[k] = (int16_t) e_world_hours();
		return 0;
	case 0x3f:                  /* RemoveNpc: told to wait and sent to lunch (out of the world) */
		kind_lunch(npc_of_ref(arg_int(args, 1)));
		return 0;
	case 0x93: {                /* GetDeadParty: the bodies of the party's dead */
		static struct EThing found[12];
		int n = kind_dead_party(found, 12);
		struct Atom *t = val_list(ret, n);
		for (k = 0; t != NULL && k < n; k++) {
			t[k].type = A_INT;
			t[k].n = (int16_t) e_thing_ref(&found[k]);
			t[k].s = NULL;
		}
		return 0;
	}
	case 0x51: {                /* Resurrect: the NPC a body stands for raised: 1 */
		struct EThing t;
		int r = thing_of(arg_int(args, 1), &t) ? kind_resurrect(&t) : -1;
		if (r >= 0 && (r & 0x1000))
			party_add(r & 0xfff);
		*ret = val_int(r >= 0);
		return 0;
	}
	case 0x83:                  /* ResetPalette: as it was (a fade undone) */
		faded = 0;
		return 0;
	case 0x73:                  /* RestartGame: the game over, begun again from the start */
		restart = 1;
		return 0;
	case 0x75:                  /* EndGame: the game over; won, the ending played (the original's
	                             * exit to ENDGAME.EXE, the date kept), else "The End"; then the
	                             * program begun again (the ending at its start, then the menu) */
		e_ending_set(arg_int(args, 1) ? E_ENDING_WON : E_ENDING_LOST, e_world_hours() / 24);
		restart = 1;
		return 0;
	case 0x49:                  /* KillNpc: dead, its body left (not the avatar's yet) */
		k = npc_of_ref(arg_int(args, 1));
		if (k >= 0 && k != avatar_index())
			kind_kill(k);
		return 0;
	case 0x44:                  /* GetWeather */
		*ret = val_int(e_weather_type());
		return 0;
	case 0x45:                  /* SetWeather */
		e_weather_set(arg_int(args, 1) & 255);
		return 0;
	case 0x5d:                  /* Lightning: its flash */
		e_flash_lightning();
		return 0;
	case 0x95:                  /* Telekinesis: the next use at a distance (uses are not kept near yet) */
		return 0;
	case 0x58: {                /* GetBarge: the barge whose deck the item is on (its marker), else 0 */
		int x, y, z, b = -1;
		if (place_of_ref(arg_int(args, 1), &x, &y, &z))
			b = e_barge_under((int16_t) x, (int16_t) y);
		*ret = val_int(b >= 0 ? e_barge_ref(b) : 0);
		return 0;
	}
	case 0x6d: {                /* OnBarge: the whole party on the avatar's barge */
		int x, y, z, b = -1, on = 1;
		if (place_of_ref(-356, &x, &y, &z))
			b = e_barge_under((int16_t) x, (int16_t) y);
		for (int j = 0; j < nparty && b >= 0; j++)
			if (!place_of_ref(ref_of_npc(party[j]), &x, &y, &z) || e_barge_under((int16_t) x, (int16_t) y) != b)
				on = 0;             /* (ref_of_npc: the avatar is of the party, and number 0) */
		*ret = val_int(b >= 0 && on);
		return 0;
	}
	case 0x79: {                /* Kernel_getNumProcesses: the scripts the item has posted */
		*ret = val_int(scripts_of(put_ref(arg_int(args, 1))));
		return 0;
	}
	case 0x92: {                /* Camera_setCenterOn: the view centred on the item (the avatar: back) */
		int x, y, z, r = put_ref(arg_int(args, 1));
		camera_ref = r != 0 && r != -356 && npc_of_ref(r) != avatar_index() && place_of_ref(r, &x, &y, &z) ? r : 0;
		return 0;
	}
	case 0x74:                  /* StartSpeech: the track played, 1 (0: none, the caller shows its text) */
		speech_track = arg_int(args, 1);
		*ret = val_int(e_speech_play(speech_track));
		return 0;
	case 0x81:                  /* InGumpMode */
		*ret = val_int(0);
		return 0;
	case 0x8e:                  /* InCombat: one about fighting (the original's battle music on) */
		*ret = val_int(kind_in_combat());
		return 0;
	case 0x90: {                /* IsWater: [x, y, z]: the ground there water */
		const struct Val *where = &args[-1];
		*ret = val_int(where->len >= 2 && e_is_water(to_int(atom(where, 0)), to_int(atom(where, 1))));
		return 0;
	}
	case 0x48: {                /* DisplayMap: the map of Britannia till a key; a cross at the
	                             * avatar when the party has a sextant (650) and it is out of doors */
		int x, y, z, sextant = e_held_count(E_HELD_ON(0), 650, -1, -1);
		for (k = 0; k < nparty; k++)
			if (npc[party[k]].number != 0)
				sextant += e_held_count(E_HELD_ON(npc[party[k]].number), 650, -1, -1);
		if (place_of_ref(-356, &x, &y, &z))
			e_view_open(E_FAR_MAP, (int16_t) x, (int16_t) y, sextant && e_follow(0) == 15 ? 0 : -1, 0);
		*ret = val_int(0);
		return 0;
	}
	case 0x4b:                  /* SetAttackMode: npc, mode (into combat so: 7 fleeing) */
		kind_attack_mode(npc_of_ref(arg_int(args, 1)), arg_int(args, 2));
		return 0;
	case 0x4c:                  /* SetOppressor: npc, the one it flees or answers */
		kind_oppressor(npc_of_ref(arg_int(args, 1)), npc_of_ref(arg_int(args, 2)));
		return 0;
	case 0x41:                  /* SetToAttack: who, what (an item, or GetTarget's [item, x, y, z]), weapon */
	case 0x54: {                /* AttackObject: who strikes what with the weapon, now */
		int x = 0, y = 0, z = 0, r, t = target_of(&args[-2], &x, &y, &z, &r);
		k = npc_of_ref(arg_int(args, 1));
		*ret = val_int(k < 0 ? 0 : num == 0x41 ? kind_set_attack(k, t, x, y, z, r, arg_int(args, 3))
			: kind_strike(k, t, x, y, z, r, arg_int(args, 3)));
		return 0;
	}
	case 0x76: {                /* FireProjectile: from, way, missile, speed, weapon, ammunition */
		int x, y, z;
		if (place_of_ref(arg_int(args, 1), &x, &y, &z))
			kind_fire_from(x, y, z + 2, arg_int(args, 2), arg_int(args, 3), arg_int(args, 4), arg_int(args, 5),
				arg_int(args, 6));
		return 0;
	}
	case 0x71:                  /* ReduceHealth: who, how much, (its kind) */
		kind_reduce(npc_of_ref(arg_int(args, 1)), arg_int(args, 2));
		return 0;
	case 0x61:                  /* ApplyDamage: strength, damage, (its kind), who: what it took */
		*ret = val_int(kind_deal(npc_of_ref(arg_int(args, 4)), arg_int(args, 1), arg_int(args, 2)));
		return 0;
	case 0x47:                  /* Summon: a monster of the type on our side, beside the avatar */
		k = kind_summon(arg_int(args, 1));
		*ret = val_int(k >= 0 ? -(int) npc[k].number : 0);
		return 0;
	case 0x4d:                  /* Clone: another of the NPC's kind on our side */
		k = npc_of_ref(arg_int(args, 1));
		if (k >= 0 && (k = kind_summon(npc[k].tf & 0x3ff)) >= 0)
			*ret = val_int(-(int) npc[k].number);
		return 0;
	case 0x56:                  /* StopTime: ticks (all but the avatar held) */
		e_world_stop_time(arg_int(args, 1));
		return 0;
	case 0x57:                  /* CauseLight: ticks (no darkness yet: kept only) */
		light_spell = arg_int(args, 1);
		return 0;
	case 0x52: {                /* AddSpell: spell, (mode), book; whether it was new */
		int i = held_of(arg_int(args, 3)), q;
		*ret = val_int(0);
		if (i >= 0 && (e_held_tf(i) & 0x3ff) == 761) {
			if ((q = e_held_byte(i)) == 0 && (q = e_book_read(NULL, 0)) != 0)
				e_held_set_byte(i, q);  /* (an empty one: its book begun) */
			*ret = val_int(e_book_add(q, arg_int(args, 1)));
		}
		return 0;
	}
	case 0x5b:                  /* Armageddon */
		kind_armageddon();
		return 0;
	case 0x53:                  /* SpriteEffect: sprite, x, y, dx, dy, frame, life */
		e_sprite_play(arg_int(args, 1), (int16_t) arg_int(args, 2), (int16_t) arg_int(args, 3),
			arg_int(args, 4), arg_int(args, 5), arg_int(args, 6), arg_int(args, 7));
		return 0;
	case 0x7b: {                /* ObjSpriteEffect: item, sprite, x, y, dx, dy, frame, life (on it) */
		int x, y, z;
		if (place_of_ref(arg_int(args, 1), &x, &y, &z))
			e_sprite_play_on(arg_int(args, 2), (int16_t) x, (int16_t) y, (uint8_t) z, arg_int(args, 3),
				arg_int(args, 4), arg_int(args, 5), arg_int(args, 6), arg_int(args, 7), arg_int(args, 8));
		return 0;
	}
	case 0x4f: {                /* DisplayArea: [x, y, z]: the world there till a key, the roofs
	                             * over z lifted */
		const struct Val *where = &args[-1];
		if (where->len >= 2)
			e_view_open(E_FAR_AREA, (int16_t) to_int(atom(where, 0)), (int16_t) to_int(atom(where, 1)),
				where->len >= 3 ? to_int(atom(where, 2)) : 15, 0);
		return 0;
	}
	case 0x50: {                /* WizardEye: turns: the view moved about from the avatar's */
		int x, y, z;
		if (place_of_ref(-356, &x, &y, &z))
			e_view_open(E_FAR_EYE, (int16_t) x, (int16_t) y, 15, arg_int(args, 1));
		return 0;
	}
	case 0x63: {                /* SetOrrery: [x, y], phase: the planets about the Britannia near */
		static const int8_t at[8][10][2] = {   /* (the original's: each planet's place by phase) */
			{ {2, -3}, {3, -1}, {3, 1}, {1, 3}, {-2, 3}, {-4, 1}, {-4, -1}, {-4, -2}, {-3, -3}, {0, -4} },
			{ {3, -3}, {4, -1}, {3, 2}, {1, 4}, {-2, 4}, {-5, 1}, {-5, -1}, {-4, -3}, {-3, -4}, {0, -5} },
			{ {1, -6}, {-5, -3}, {-3, 4}, {4, 3}, {5, -2}, {-5, -3}, {-3, 4}, {4, 3}, {5, -2}, {1, -6} },
			{ {6, -2}, {3, 6}, {-5, 4}, {-5, -3}, {5, -4}, {6, 3}, {-3, 6}, {-6, 1}, {-3, -5}, {1, -6} },
			{ {7, -1}, {7, 2}, {2, 7}, {-4, 6}, {-7, 2}, {-7, -2}, {-6, -4}, {-5, -5}, {-1, -7}, {1, -7} },
			{ {8, 1}, {4, 7}, {-2, 8}, {-7, 4}, {-8, 1}, {-7, -4}, {-5, -6}, {-3, -7}, {0, -8}, {1, -8} },
			{ {-4, 8}, {-8, 4}, {-9, 1}, {-9, -1}, {-8, -4}, {-7, -6}, {-7, -6}, {-4, -8}, {-1, -9}, {1, -9} },
			{ {9, -2}, {8, 5}, {2, 9}, {-4, 9}, {-8, 6}, {-10, 1}, {-10, -2}, {-8, -6}, {-5, -9}, {-1, -10} }
		};
		const struct Val *near = &args[-1];
		int phase = arg_int(args, 2);
		struct EThing found[24];
		if (near->len < 2 || phase < 0 || phase > 9)
			return 0;
		int nx = to_int(atom(near, 0)), ny = to_int(atom(near, 1)), best = -1, bd = 26;
		int n = e_things(765, (int16_t) (nx - 25), (int16_t) (ny - 25), (int16_t) (nx + 25), (int16_t) (ny + 25), found, 24);
		for (int j = 0; j < n; j++) {
			int d = abs(found[j].x - nx) > abs(found[j].y - ny) ? abs(found[j].x - nx) : abs(found[j].y - ny);
			if (d < bd)
				bd = d, best = j;
		}
		if (best < 0)
			return 0;
		int x = found[best].x, y = found[best].y;
		/* the planets there taken away (not the sun, frame 8), put again where the phase has them */
		n = e_things(988, (int16_t) (x - 25), (int16_t) (y - 25), (int16_t) (x + 25), (int16_t) (y + 25), found, 24);
		for (int j = 0; j < n; j++)
			if ((found[j].tf >> 10 & 31) != 8)
				e_thing_remove(&found[j]);
		for (int p = 0; p < 8; p++)
			e_thing_put((uint16_t) (988 | p << 10), (int16_t) (x + at[p][phase][0]), (int16_t) (y + at[p][phase][1]),
				0, 0, NULL);
		return 0;
	}
	case 0x6a:                  /* FlashMouse: the no-can-do sound (the pointer's sign not shown) */
		{
			int x, y, z;
			if (place_of_ref(-356, &x, &y, &z))
				e_sound(76, (int16_t) x, (int16_t) y);
		}
		return 0;
	case 0x7e:                  /* CloseAllGumps */
		e_inv_close();
		return 0;
	case 0x82:                  /* SetLight: the light the NPC carries (ours: from what is in its
	                             * hands, each tick) */
	case 0x84:                  /* SetTimePalette: (ours: the palette turns each tick) */
	case 0x94:                  /* Camera_move_to: (the one use, the orrery viewer's, shows the
	                             * place with DisplayArea after it) */
		return 0;
	case 0x7a:                  /* CallGuards: a crime seen to, an attack (no item) */
		kind_report_crime(0, 0, 0, 0, 0, 1, 0);
		return 0;
	case 0x7c:                  /* AttackAvatar: the guards about set on it */
		kind_guards_on_avatar();
		return 0;
	case 0x46:                  /* SitDown: npc, chair (the avatar: sat in it; the party: to it, sat) */
		k = npc_of_ref(arg_int(args, 1));
		{
			struct EThing t;
			if (k >= 0 && k == avatar_index() && thing_of(arg_int(args, 2), &t))
				kind_avatar_sit(&t);
			else if (k >= 0 && in_party(k) && thing_of(arg_int(args, 2), &t))
				kind_party_sit(k, &t);
		}
		return 0;
	case 0x77: {                /* NapTime: the bed the avatar sleeps in: into it, then the bed's
	                             * sleep (0x622) run for it, as the original's sleep schedule does */
		struct EThing t;
		if (avatar_work == 14 && thing_of(arg_int(args, 1), &t) && kind_avatar_bed(&t))
			request(0x622, arg_int(args, 1), 1);
		avatar_work = -1;
		return 0;
	}
	case 0x8c:                  /* FadePalette: ticks, -, in */
		faded = !arg_int(args, 3);
		return 0;
	case 0x78:                  /* AdvanceTime: game ticks (1500 an hour) at once */
		e_world_advance(arg_int(args, 1) / 25);
		return 0;
	case 0x01:                  /* Post: item, script */
	case 0x02:                  /* PostInFuture: item, script, ticks */
		script_post(arg_int(args, 1), &args[-2], num == 0x02 ? arg_int(args, 3) : 0);
		return 0;
	case 0x2e:                  /* PlayMusic: track, item */
		e_music_play(arg_int(args, 1) & 255);
		*ret = val_int(0);
		return 0;
	case 0x5c:                  /* HaltScheduled */
		*ret = val_int(0);
		return 0;
	}
	if (!told[num & 0xff]) {
		char text[64];
		told[num & 0xff] = 1;
		snprintf(text, sizeof text, "usecode: intrinsic 0x%02x not done\n", num);
		eb_log(text);
	}
	*ret = val_int(0);
	return 0;
}

/* ---- scripts on items (the original's Post: its action queue's scripts), and the functions
 * asked to be run (by them, by the schedules) ---- */

/* A script as the original keeps it: its bytes, the first their count (itself too), numbers
 * above 255 as two bytes (low first), text between quotes; run from its cursor a step a tick
 * (action.c). An item may have more than one (those posted with NO_HALT). */
#define SCRIPTS 24
#define SCRIPT_BYTES 128
#define SF_REMOVE 1             /* '-': the item removed when it ends */
#define SF_FINISH 2             /* ',': cut short, the rest run at once */
#define SF_UNHELD 4             /* '#': the NPC's schedule goes on meanwhile */
static struct Script {
	int16_t ref;                /* the item (0: none) */
	int16_t delay;              /* ticks till its next step */
	uint8_t flags, cursor;
	uint8_t s[SCRIPT_BYTES];
} scripts[SCRIPTS];

/* How many scripts the item (put_ref's) has posted. */
static int scripts_of(int ref)
{
	int n = 0;

	for (int k = 0; k < SCRIPTS && ref != 0; k++)
		n += scripts[k].ref == ref;
	return n;
}
#define REQUESTS 8
static struct { int16_t function, item, event; } requests[REQUESTS];
static int nrequests;

static void request(int function, int item, int event)
{
	if (nrequests < REQUESTS) {
		requests[nrequests].function = (int16_t) function;
		requests[nrequests].item = (int16_t) item;
		requests[nrequests].event = (int16_t) event;
		nrequests++;
	}
}

void e_uc_request_function(int function, int item, int event)
{
	request(function, item, event);
}

int e_uc_request(int *function, int *item, int *event)
{
	if (nrequests == 0)
		return 0;
	*function = requests[0].function;
	*item = requests[0].item;
	*event = requests[0].event;
	memmove(&requests[0], &requests[1], (size_t) (--nrequests) * sizeof requests[0]);
	return 1;
}

int e_uc_vehicle(void)
{
	return vehicle_ref;
}

int e_uc_vehicle_type(void)
{
	struct EThing t;

	return vehicle_ref && thing_of(vehicle_ref, &t) ? t.tf & 0x3ff : 0;
}

int e_uc_active_barge(void)
{
	return barge_ref;
}

/* The vehicle, the sailor, the barge saved by where they are (an item's number is the game's
 * run's alone; an NPC's kept as it is), with the barges (BARG, SHIP). */
static struct EThing ship_saved[3];

static void ship_thing(int ref, struct EThing *t)
{
	memset(t, 0, sizeof *t);
	if (ref < 0) {
		t->tf = 0xffff;         /* (an NPC: its number) */
		t->x = (int16_t) ref;
	} else if (ref != 0)
		e_ref_thing(ref, t);
}

static int ship_ref(const struct EThing *t)
{
	if (t->tf == 0xffff)
		return t->x;
	return t->tf != 0 ? e_thing_ref(t) : 0;
}

int e_ship_section(int k, struct ESection *s)
{
	if (k == 0)
		return e_barge_section(0, s);
	if (k == 2) {
		/* (and the virtue stones' marks) */
		memcpy(s->tag, "MARK", 4);
		s->size = sizeof marks[0];
		s->count = s->most = 8;
		memcpy(marks_saved, marks, sizeof marks);
		s->data = marks_saved;
		return 1;
	}
	if (k != 1)
		return 0;
	memcpy(s->tag, "SHIP", 4);
	s->size = sizeof ship_saved[0];
	s->count = s->most = 3;
	ship_thing(vehicle_ref, &ship_saved[0]);
	ship_thing(sailor_ref, &ship_saved[1]);
	ship_thing(barge_ref, &ship_saved[2]);
	s->data = ship_saved;
	return 1;
}

void e_ship_loaded(void)
{
	e_barges_loaded();
	if (e_save_count("SHIP") == 3) {
		vehicle_ref = ship_ref(&ship_saved[0]);
		sailor_ref = ship_ref(&ship_saved[1]);
		barge_ref = ship_ref(&ship_saved[2]);
	} else
		vehicle_ref = sailor_ref = barge_ref = 0;
	camera_ref = 0;
	if (e_save_count("MARK") == 8)
		memcpy(marks, marks_saved, sizeof marks);
	else
		memset(marks, 0, sizeof marks);    /* (a save from before: none marked) */
}

int e_uc_camera(int16_t *x, int16_t *y)
{
	int cx, cy, cz;

	if (e_view_where(x, y))
		return 1;               /* (the view elsewhere: the crystal ball's, the eye's) */
	if (camera_ref == 0 || !place_of_ref(camera_ref, &cx, &cy, &cz)) {
		camera_ref = 0;
		return 0;
	}
	*x = (int16_t) cx;
	*y = (int16_t) cy;
	return 1;
}

void e_uc_set_sailing(int ref)
{
	vehicle_ref = barge_ref = ref;    /* (a test's: as the sails' usecode leaves them) */
}

int e_uc_light(void)
{
	return light_spell;
}

void e_uc_light_spent(void)
{
	if (light_spell > 0)
		light_spell--;
}

int e_uc_faded(void)
{
	return faded;
}

static void script_byte(struct Script *sc, int c)
{
	if (sc->s[0] < SCRIPT_BYTES - 1)
		sc->s[sc->s[0]++] = (uint8_t) c;
}

/* The script's flag step c set (action.c's setFlag): 1, or 0 when c is not one. */
static int script_flag(struct Script *sc, int c)
{
	switch (c) {
	case '-': sc->flags |= SF_REMOVE; return 1;
	case ',': sc->flags |= SF_FINISH; return 1;
	case '#':
		if (!(sc->flags & SF_UNHELD) && sc->cursor > 1)
			kind_scripted(npc_of_ref(sc->ref), 0);
		sc->flags |= SF_UNHELD;
		return 1;
	case '.': return 1;         /* (a missile's: not yet) */
	}
	return 0;
}

static int script_run(struct Script *sc, int immediate);

/* The script over: its item removed if it said so, its NPC back to its schedule. */
static void script_end(struct Script *sc)
{
	int ref = sc->ref;

	sc->ref = 0;
	if (!(sc->flags & SF_UNHELD))
		kind_scripted(npc_of_ref(ref), 0);
	if (sc->flags & SF_REMOVE) {
		struct EThing t;
		int i = held_of(ref);
		if (i >= 0)
			e_held_remove(i);
		else if (thing_of(ref, &t))
			e_thing_remove(&t);
	}
}

/* Cut short (another posted without NO_HALT): one that said FINISH run to its end at once. */
static void script_cancel(struct Script *sc)
{
	if (sc->flags & SF_FINISH)
		script_run(sc, 1);
	if (sc->ref != 0)
		script_end(sc);
}

/* The original's Post: the list's numbers and texts as a script for the item, run after delay
 * ticks; without NO_HALT (35) in it the item's others are cut short first. */
static void script_begin(int ref, const struct Script *made, int no_halt, int delay);

static void script_post(int ref, const struct Val *list, int delay)
{
	struct Script made;
	int no_halt = 0;

	ref = put_ref(ref);
	if (ref == 0)
		return;
	memset(&made, 0, sizeof made);
	made.s[0] = 1;
	for (int k = 0; k < list->len; k++) {
		const struct Atom *a = atom(list, k);
		if (a->type == A_TEXT) {
			script_byte(&made, '"');
			for (const char *c = a->s; *c; c++)
				script_byte(&made, *c);
			script_byte(&made, '"');
		} else {
			int v = to_int(a);
			if (v > 255) {      /* (above 255: two bytes; below 0, as the original's, one) */
				script_byte(&made, v & 255);
				script_byte(&made, v >> 8 & 255);
			} else {
				if (v == 35)
					no_halt = 1;
				script_byte(&made, v);
			}
		}
	}
	script_begin(ref, &made, no_halt, delay);
}

/* A script made posted for ref (its others cut short unless no_halt; not those that are
 * themselves NO_HALT: the original's remove passes by the entries marked so. Without that the
 * tremor's line, posted 25 ticks ahead in Iolo's first talk, was cut short by the next script
 * for the avatar and, being FINISH too, said at once: before the earth shook). */
static void script_begin(int ref, const struct Script *made, int no_halt, int delay)
{
	struct Script *sc = NULL;

	for (int k = 0; k < SCRIPTS && !no_halt; k++)
		if (scripts[k].ref == ref && !(scripts[k].flags & SF_UNHELD))
			script_cancel(&scripts[k]);
	for (int k = 0; k < SCRIPTS && sc == NULL; k++)
		if (scripts[k].ref == 0)
			sc = &scripts[k];
	if (sc == NULL)
		return;
	*sc = *made;
	sc->ref = (int16_t) ref;
	sc->delay = (int16_t) (delay > 0 ? delay : 0);
	sc->cursor = 1;
	/* its leading flags set now (action.c's prepare) */
	for (int k = 1; k < sc->s[0] && script_flag(sc, sc->s[k]); k++)
		;
	if (!(sc->flags & SF_UNHELD))
		kind_scripted(npc_of_ref(ref), 1);
}

void e_uc_post_bytes(int ref, const uint8_t *b, int n)
{
	struct Script made;

	ref = put_ref(ref);
	if (ref == 0)
		return;
	memset(&made, 0, sizeof made);
	made.s[0] = 1;
	for (int k = 0; k < n; k++)
		script_byte(&made, b[k]);
	script_begin(ref, &made, 0, 0);
}

/* A script's item's frame set (an item in the world, a held one). */
static void script_frame(int ref, int frame, int step, int wrap)
{
	struct EThing t;
	int i = held_of(ref), k = npc_of_ref(ref), tf, frames;

	if (k >= 0)
		tf = npc[k].tf;
	else if (i >= 0)
		tf = e_held_tf(i);
	else if (thing_of(ref, &t))
		tf = t.tf;
	else
		return;
	frames = e_shape_frames((uint16_t) (tf & 0x3ff));
	if (step != 0) {
		frame = (tf >> 10 & 31) + step;
		if (frame < 0 || frame >= frames)
			frame = !wrap ? (frame < 0 ? 0 : frames - 1) : frame < 0 ? frames - 1 : 0;
	}
	if (frame < 0 || frame >= frames || frame > 31)
		return;
	tf = (tf & ~(31 << 10)) | frame << 10;
	if (k >= 0) {
		npc[k].tf = (uint16_t) tf;
		kind_script_shown(k);
	} else if (i >= 0)
		e_held_set_tf(i, (uint16_t) tf);
	else
		e_thing_set(&t, (uint16_t) tf);
}

/* The original's script steps (script.h's numbers): those the usecode posts that the engine
 * does; the rest passed over. */
/* The script's item moved a cell way (0-7, north clockwise): an NPC a step (walking: in its
 * walking frames), a world item put there. */
static void script_move(int ref, int way, int walking)
{
	static const int8_t wx[8] = { 0, 1, 1, 1, 0, -1, -1, -1 }, wy[8] = { -1, -1, 0, 1, 1, 1, 0, -1 };
	struct EThing t, put;
	int k = npc_of_ref(ref);

	if (e_barge_of_ref(ref) >= 0) {
		e_world_barge_step(e_barge_of_ref(ref), way);   /* (a barge: up, down, or 4 cells) */
		return;
	}
	way &= 7;
	if (k >= 0)
		kind_script_step(k, way, walking);
	else if (thing_of(ref, &t) && e_thing_remove(&t))
		e_thing_add(t.tf, (int16_t) (t.x + wx[way]), (int16_t) (t.y + wy[way]), t.z, &put);
}

/* The avatar within d cells of the script's item. */
static int script_near(int ref, int d)
{
	int x, y, z, ax, ay, az;

	return place_of_ref(ref, &x, &y, &z) && place_of_ref(UC_AVATAR, &ax, &ay, &az)
		&& far_of(x, y, ax, ay) <= d;
}

/* The script's steps from its cursor, a tick's worth (immediate: all of them, as when one with
 * FINISH is cut short), as the original's Action::execute. 1 when it has ended. */
static int script_run(struct Script *sc, int immediate)
{
	const uint8_t *s = sc->s;
	int completed = 0, wait = 1, end_script = 1, limit = 300;
	int ref = sc->ref, k = npc_of_ref(ref);

	if (sc->cursor >= s[0])
		completed = 1;
	while (!completed) {
		int command = s[sc->cursor], current = sc->cursor, next = sc->cursor + 1;
		wait = 1;
		end_script = 1;
		if (command <= 12) {
			switch (command) {
			case 5:             /* (another's held back a tick: not kept) */
				next++;
				break;
			case 10:            /* back to the start */
				if (!immediate)
					next = 1;
				break;
			case 11:            /* back by an offset, a count of times */
			case 12: {
				int branch = (int8_t) (sc->cursor + s[next++]);
				end_script = 0;
				if (branch < 1 || branch > s[0])
					sc->s[next] = 0;
				else if (s[next] > 0) {
					if (s[next] != 255)
						sc->s[next]--;
					next = sc->cursor == branch ? 1 : branch;
				} else {
					if (command == 12) {
						sc->s[next] = s[next + 1];
						next++;
					}
					next++;
					if (next >= s[0])
						end_script = 1;
				}
				break;
			}
			}
			wait = 0;
		} else if (command < '0') {
			switch (command) {
			case '"':
				wait = 0;
				break;
			case '\'':        /* wait: ticks */
				sc->delay = (int16_t) (s[next++] - 1);
				end_script = 0;
				break;
			case '(':           /* minutes (25 ticks) */
				sc->delay = (int16_t) (s[next++] * 25 - 1);
				end_script = 0;
				break;
			case ')':           /* hours */
				sc->delay = (int16_t) (s[next++] * 1500 - 1);
				end_script = 0;
				break;
			case '+':           /* till the avatar is near */
				if (!script_near(ref, s[next++]) && !immediate)
					next = current;
				break;
			case '$':           /* till it is not */
				if (script_near(ref, s[next++]) && !immediate)
					next = current;
				break;
			default:
				script_flag(sc, command);
				break;
			}
		} else if (command <= '9') {
			script_move(ref, command - '0', 0);
			wait = 0;
		} else if (command <= 'P') {
			switch (command) {
			case 'F': script_frame(ref, s[next++], 0, 0); break;
			case 'N': script_frame(ref, 0, 1, 1); break;
			case 'P': script_frame(ref, 0, -1, 1); break;
			case 'M': script_frame(ref, 0, 1, 0); break;
			case 'O': script_frame(ref, 0, -1, 0); break;
			case 'H': {         /* the egg hatched (once: then taken away) */
				struct EThing t;
				if (thing_of(ref, &t) && (t.tf & 0x3ff) == 275 && kind_egg_hatch_at(t.x, t.y, t.z))
					e_thing_remove(&t);
				break;
			}
			}
		} else if (command <= 'Z') {
			switch (command) {
			case 'S':           /* a step: the way, then (passed over) a byte */
				script_move(ref, s[next] - '0', 1);
				next += 2;
				break;
			case 'W':           /* animate (a step of its frames, else frame 0), turned (255: not) */
				if (s[next + 1] != 255 && k >= 0)
					kind_script_face(k, s[next + 1] & 7);
				script_frame(ref, 0, s[next] ? 1 : 0, 1);
				next += 2;
				break;
			case 'T':           /* music: the song, a byte */
				e_music_play(s[next]);
				next += 2;
				break;
			case 'Y':           /* face: the way */
				if (k >= 0)
					kind_script_face(k, (s[next] - '0') & 7);
				next++;
				break;
			case 'X': {         /* sound */
				int x, y, z;
				if (place_of_ref(ref, &x, &y, &z))
					e_sound(s[next], (int16_t) x, (int16_t) y);
				next++;
				break;
			}
			case 'Z':           /* the weather (another only when there is none: else waits) */
				if (!e_weather_script(s[next++]) && !immediate)
					next = current;
				break;
			case 'Q': {         /* a teleport egg's: the party sent */
				struct EThing t;
				if (thing_of(ref, &t))
					kind_egg_teleport_at(t.x, t.y, t.z);
				next++;
				break;
			}
			case 'V':           /* speech: its track, or its text */
				e_uc_speech(s[next]);
				next++;
				break;
			case 'U': {         /* a function run for the item (an egg's: event 3) */
				struct EThing t;
				int egg = thing_of(ref, &t) && (t.tf & 0x3ff) == 275;
				request(s[next] | s[next + 1] << 8, ref, egg ? 3 : 2);
				next += 2;
				break;
			}
			case 'R': {         /* a bark: its text between quotes */
				char text[80];
				int n = 0;
				next++;
				while (next < s[0] && s[next] != '"') {
					if (n < (int) sizeof text - 1)
						text[n++] = (char) s[next];
					next++;
				}
				text[n] = 0;
				next++;
				if (k >= 0)
					e_bark(k == avatar_index() ? 0 : in_slot(k), text, 15 * TICK_BLANKS);
				break;
			}
			}
		} else if (command <= 'p') {
			if (command >= 'a' && k >= 0)
				kind_script_pose(k, command - 'a');
		} else if (command == 'x') {
			if (k >= 0)         /* a hit: how much, (its kind) */
				kind_reduce(k, s[next]);
			next += 2;
		} else if (command == 'z') {
			if (k >= 0)         /* the attack SetToAttack set */
				kind_attack(k);
		}
		else if (command == 'y')
			next++;
		sc->cursor = (uint8_t) (next < SCRIPT_BYTES ? next : SCRIPT_BYTES - 1);
		if (sc->cursor >= s[0])
			completed = end_script;
		else if (wait && s[sc->cursor] == 1) {
			wait = 0;
			sc->cursor++;
		}
		if (sc->ref == 0)
			return 1;           /* (ended by what it ran) */
		if (immediate)
			wait = 0;
		if (wait || --limit == 0)
			break;
	}
	if (!completed && end_script && sc->cursor >= s[0])
		completed = 1;
	if (completed)
		script_end(sc);
	return completed;
}

void e_uc_scripts_step(void)
{
	for (int k = 0; k < SCRIPTS; k++) {
		struct Script *sc = &scripts[k];
		if (sc->ref == 0)
			continue;
		if (sc->delay > 0) {
			sc->delay--;
			continue;
		}
		script_run(sc, 0);
	}
}

/* ---- the interpreter ---- */

static int16_t word(const uint8_t **pc)
{
	int16_t w = (int16_t) rd16(*pc);
	*pc += 2;
	return w;
}

static void push(struct Val v)
{
	if (run.sp < UC_STACK)
		run.stack[run.sp++] = v;
}

static struct Val pop_val(void)
{
	return run.sp > 0 ? run.stack[--run.sp] : val_empty();
}

/* Enters function body (called with item; nargs of its arguments on the stack). */
static int enter(const uint8_t *body, int item)
{
	if (body == NULL || run.depth == UC_FRAMES)
		return 0;
	struct Frame *f = &run.frames[run.depth++];
	const uint8_t *p = body;
	p += 2 + rd16(p);           /* past the text */
	uint16_t nargs = rd16(p), nlocals = rd16(p + 2), nexterns = rd16(p + 4);
	p += 6;
	f->body = body;
	f->externs = p;
	f->pc = p + nexterns * 2;
	f->item = (int16_t) item;
	f->base = (uint16_t) (run.sp >= nargs ? run.sp - nargs : 0);
	f->argc = nargs;
	f->nlocals = nlocals;
	for (int k = 0; k < nlocals; k++)
		push(val_empty());
	return 1;
}

/* (a text's place is 16 bits unsigned: the books' function, 0x282, has 47 KB of them, and
 * read as signed the books past the first 32 KB, from quality 58 on, and seven of 0x638's
 * scrolls, the golems' among them, showed what lay before the function) */
static const char *text_at(const struct Frame *f, int offset)
{
	return (const char *) f->body + 2 + (uint16_t) offset;
}

static void end_run(void)
{
	run.on = 0;
	run.waiting = E_UC_DONE;
	nanswers = 0;
	depth_saved = 0;
}

void e_uc_stop(void)
{
	end_run();
}

/* Runs on till the run ends or waits. */
static int go(void)
{
	struct Val a, b;
	int n1, n2;

	while (run.on && run.depth > 0) {
		struct Frame *f = &run.frames[run.depth - 1];
		const uint8_t *pc = f->pc;
		uint8_t op = *pc++;
#define LOCAL(n) run.stack[f->base + (n)]
		switch (op) {
		case OP_PUSH_EVENT:
			push(val_int(run.event));
			break;
		case OP_PUSH_ITEM:
			push(val_int(f->item));
			break;
		case OP_SAY_TEXT:
		case OP_SAY_LOCAL:
			while (op != OP_SAY) {
				n1 = word(&pc);
				if (op == OP_SAY_TEXT)
					say_append(text_at(f, n1));
				else
					say_value(&LOCAL(n1));
				op = *pc++;
			}
			f->pc = pc;
			run.waiting = E_UC_SAY;
			return E_UC_SAY;
		case OP_PUSH_TEXT:
			push(val_text(text_at(f, word(&pc))));
			break;
		case OP_PUSH_INT:
			push(val_int(word(&pc)));
			break;
		case OP_PUSH_BYTE:
			push(val_int(*pc++));
			break;
		case OP_PUSH_LOCAL:
			push(LOCAL(word(&pc)));
			break;
		case OP_PUSH_FLAG:
			push(val_int(flag_get(word(&pc))));
			break;
		case OP_ADD:
		case OP_SUBTRACT:
		case OP_DIVIDE:
		case OP_MULTIPLY:
		case OP_MODULO:
		case OP_APPEND:
			a = pop_val();
			b = pop_val();
			if (op == OP_APPEND)
				push(append(&b, &a));
			else {
				struct Atom r = calculate(op, atom(&b, 0), atom(&a, 0));
				push(val_atom(&r));
			}
			break;
		case OP_GREATER:
		case OP_LESS:
		case OP_GREATER_EQUAL:
		case OP_LESS_EQUAL:
		case OP_NOT_EQUAL:
		case OP_EQUAL:
			a = pop_val();
			b = pop_val();
			push(val_int(compare(op, atom(&b, 0), atom(&a, 0))));
			break;
		case OP_IN:
			a = pop_val();
			b = pop_val();
			push(val_int(contains(&a, atom(&b, 0))));
			break;
		case OP_AND:
			a = pop_val();
			b = pop_val();
			push(val_int(first_int(&a) && first_int(&b)));
			break;
		case OP_OR:
			a = pop_val();
			b = pop_val();
			push(val_int(first_int(&a) || first_int(&b)));
			break;
		case OP_NOT:
			a = pop_val();
			push(val_int(!first_int(&a)));
			break;
		case OP_PUSH_TRUE:
			push(val_int(1));
			break;
		case OP_PUSH_FALSE:
			push(val_int(0));
			break;
		case OP_DEFAULT:
			pc += 2;
			n1 = word(&pc);
			if (run.answered == 0)
				run.answered = 1;
			else
				pc += n1;
			break;
		case OP_CASE: {
			int found = 0;
			n1 = word(&pc);
			n2 = word(&pc);
			for (int k = 0; k < n1; k++) {
				a = pop_val();
				const struct Atom *t = atom(&a, 0);
				if (run.answered == 0 && t->type == A_TEXT && !strcmp(run.answer, t->s))
					found = run.answered = 1;
			}
			if (!found)
				pc += n2;
			break;
		}
		case OP_MAKE_LIST: {
			n1 = word(&pc);
			int total = 0;
			for (int k = 0; k < n1 && run.sp - 1 - k >= 0; k++)
				total += run.stack[run.sp - 1 - k].len;
			struct Val v;
			struct Atom *t = val_list(&v, total);
			int at = 0;
			/* the first popped first, as the original appends them */
			for (int k = 0; k < n1; k++) {
				b = pop_val();
				for (int j = 0; t != NULL && j < b.len; j++)
					t[at++] = *atom(&b, j);
			}
			push(t != NULL ? v : val_empty());
			break;
		}
		case OP_PUSH_ELEMENT:
			a = pop_val();
			n1 = word(&pc);
			push(val_atom(atom(&LOCAL(n1), first_int(&a) - 1)));
			break;
		case OP_JUMP_IF_FALSE:
			a = pop_val();
			n1 = word(&pc);
			if (first_int(&a) == 0)
				pc += n1;
			break;
		case OP_FOREACH_START: {
			pc++;               /* (the OP_FOREACH after it) */
			int counter = word(&pc), length = word(&pc);
			word(&pc);
			int list = word(&pc);
			LOCAL(counter) = val_int(1);
			LOCAL(length) = val_int(LOCAL(list).len);
			pc -= 9;            /* back to its OP_FOREACH */
			break;
		}
		case OP_FOREACH: {
			int counter = word(&pc), length = word(&pc), element = word(&pc), list = word(&pc);
			int c = first_int(&LOCAL(counter));
			n1 = word(&pc);
			if (c > first_int(&LOCAL(length))) {
				pc += n1;
				break;
			}
			LOCAL(element) = val_atom(atom(&LOCAL(list), c - 1));
			LOCAL(counter) = val_int(c + 1);
			break;
		}
		case OP_ANSWERED:
			run.answered = 1;
			break;
		case OP_CONVERSE:
			word(&pc);
			f->pc = pc;
			if (nanswers == 0) {
				end_run();
				return E_UC_DONE;
			}
			run.wait_kind = 0;
			run.waiting = E_UC_ASK;
			return E_UC_ASK;
		case OP_POP_LOCAL:
			a = pop_val();
			LOCAL(word(&pc)) = a;
			break;
		case OP_POP_EVENT:
			a = pop_val();
			run.event = (int16_t) first_int(&a);
			break;
		case OP_POP_ELEMENT:
			a = pop_val();
			b = pop_val();
			n1 = word(&pc);
			LOCAL(n1) = set_element(&LOCAL(n1), &b, first_int(&a));
			break;
		case OP_POP_FLAG:
			a = pop_val();
			flag_set(word(&pc), first_int(&a));
			break;
		case OP_JUMP:
			n1 = word(&pc);
			pc += n1;
			break;
		case OP_CFUNCTION:
		case OP_CROUTINE: {
			n1 = word(&pc);
			n2 = *pc++;
			struct Val r;
			f->pc = pc;
			if (intrinsic(n1, &run.stack[run.sp], n2, &r)) {
				/* waits: its arguments dropped and its result pushed on resuming */
				run.sp -= n2 < run.sp ? n2 : run.sp;
				run.wait_kind |= op == OP_CFUNCTION ? 0x200 : 0;
				return run.waiting;
			}
			run.sp -= n2 < run.sp ? n2 : run.sp;
			if (op == OP_CFUNCTION)
				push(r);
			continue;           /* (f may have moved: the intrinsic may have run usecode) */
		}
		case OP_CALL:
		case OP_CALL_ITEM: {
			n1 = word(&pc);
			int item = f->item;
			uint16_t id = (uint16_t) n1;
			if (op == OP_CALL)
				id = rd16(f->externs + n1 * 2);
			else
				item = first_int(&run.stack[run.sp - 1]);
			f->pc = pc;
			if (e_uc_trace) {
				char text[48];
				snprintf(text, sizeof text, "uc: call 0x%04x item %d\n", id, item);
				eb_log(text);
			}
			if (!enter(body_of(id), item)) {
				char text[64];
				snprintf(text, sizeof text, "usecode: function 0x%04x not run\n", id);
				eb_log(text);
				end_run();
				return E_UC_DONE;
			}
			continue;
		}
		case OP_RETURN:
		case OP_RETURN_ALT:
		case OP_RETURN_VALUE:
		case OP_RETURN_ZERO:
			a = op == OP_RETURN_VALUE ? pop_val() : val_empty();
			run.sp = f->base;   /* its locals and arguments */
			run.depth--;
			if (op == OP_RETURN_VALUE)
				push(a);
			else if (op == OP_RETURN_ZERO)
				push(val_int(0));
			if (run.depth == 0) {
				end_run();
				return E_UC_DONE;
			}
			continue;
		case OP_NULL_ROUTINE:
		case OP_ABORT:
			end_run();
			return E_UC_DONE;
		default: {
			char text[64];
			snprintf(text, sizeof text, "usecode: opcode 0x%02x at %ld\n", op, (long) (pc - 1 - f->body));
			eb_log(text);
			end_run();
			return E_UC_DONE;
		}
		}
#undef LOCAL
		f->pc = pc;
		if (heap_full) {
			eb_log("usecode: out of value room\n");
			end_run();
			return E_UC_DONE;
		}
	}
	end_run();
	return E_UC_DONE;
}

int e_uc_pending(int *function, int *item, int *event)
{
	if (!pending.set)
		return 0;
	pending.set = 0;
	*function = pending.function;
	*item = pending.item;
	*event = pending.event;
	return 1;
}

int e_uc_book(void)
{
	return run.on ? run.book : 0;
}

int e_uc_sign(void)
{
	return run.on && run.waiting == E_UC_SIGN ? run.sign : -1;
}

int e_uc_has(int function)
{
	return function >= 0 && function < UC_FUNCTIONS && e_uc_open() && uc_at[function] != 0;
}

int e_uc_start(int function, int item, int event)
{
	if (!e_uc_open() || code == NULL)
		return E_UC_DONE;
	if (run.on)
		end_run();
	pending.set = 0;
	for (int k = 0; k < nloaded; k++)
		loaded[loaded_list[k]] = 0;
	nloaded = 0;
	code_used = 0;
	heap_used = 0;
	heap_full = 0;
	memset(&run, 0, sizeof run);
	nput = 0;
	run.speaker = -1;
	run.face[0] = run.face[1] = -1;
	run.event = (int16_t) event;
	run.on = 1;
	if (!enter(body_of((uint16_t) function), item)) {
		run.on = 0;
		return E_UC_DONE;
	}
	return go();
}

int e_uc_number(int *low, int *high, int *step, int *initial)
{
	if (!run.on || run.waiting != E_UC_NUMBER)
		return 0;
	*low = run.number[0];
	*high = run.number[1];
	*step = run.number[2] > 0 ? run.number[2] : 1;
	*initial = run.number[3];
	return 1;
}

int e_uc_resume_number(int value)
{
	if (!run.on || run.waiting != E_UC_NUMBER)
		return E_UC_DONE;
	if (run.wait_kind & 0x200)
		push(val_int(value));
	run.waiting = 0;
	return go();
}

int e_uc_resume_target(int picked, int ref, int x, int y, int z)
{
	if (!run.on || run.waiting != E_UC_TARGET)
		return E_UC_DONE;
	if (run.wait_kind & 0x200) {
		struct Val v = val_int(0);
		if (picked) {
			struct Atom *t = val_list(&v, 4);
			const int16_t n[4] = { (int16_t) ref, (int16_t) x, (int16_t) y, (int16_t) z };
			for (int k = 0; k < 4 && v.len == 4; k++) {
				t[k].type = A_INT;
				t[k].n = n[k];
				t[k].s = NULL;
			}
		}
		push(v);
	}
	run.waiting = 0;
	return go();
}

int e_uc_resume(const char *answer)
{
	if (!run.on)
		return E_UC_DONE;
	if (run.waiting == E_UC_SAY)
		run.say[0] = 0;
	else if (run.waiting == E_UC_SIGN) {
		run.say[0] = 0;
		if (run.wait_kind & 0x200)
			push(val_int(0));
	}
	else if (run.waiting == E_UC_ASK) {
		snprintf(run.answer, sizeof run.answer, "%s", answer != NULL ? answer : "");
		if (run.wait_kind == 0)
			run.answered = 0;   /* a converse: its cases look at it */
		else {
			int kind = run.wait_kind & 0xff, ord = 0;
			for (int k = 0; k < nanswers; k++)
				if (!strcmp(answers[k], run.answer))
					ord = k + 1;
			if (run.wait_kind & 0x100)
				intrinsic(0x08, NULL, 0, &(struct Val) { 0, { 0, 0, NULL }, NULL });  /* (PopKeys) */
			if (run.wait_kind & 0x200)
				push(kind == 0x0b ? val_int(ord)
					: val_text(heap_text(run.answer, strlen(run.answer))));
		}
	}
	run.waiting = 0;
	return go();
}

const char *e_uc_text(void)
{
	return run.say;
}

int e_uc_answers(const char **list, int most)
{
	int n = nanswers < most ? nanswers : most;

	for (int k = 0; k < n; k++)
		list[k] = answers[k];
	return n;
}

int e_uc_speaker(int *frame)
{
	if (frame != NULL)
		*frame = run.speaker_frame;
	return run.speaker;
}

int e_uc_face(int place, int *frame)
{
	if (place < 0 || place > 1)
		return -1;
	if (frame != NULL)
		*frame = run.face_frame[place];
	return run.face[place];
}

int e_uc_speaking(void)
{
	return run.face[run.speaking] >= 0 ? run.speaking : -1;
}

void e_uc_set_flag(int n, int on)
{
	flag_set(n, on);
}

int e_uc_flag(int n)
{
	return flag_get(n);
}

void e_uc_memory(void *code_room, void *heap_room)
{
	code = code_room;
	heap = heap_room;
}

void uc_world_init(void)
{
	dont_move = 1;
	quake = 0;
	restart = 0;
	kind_dead_clear();
	memset(timers, 0, sizeof timers);
	memset(marks, 0, sizeof marks);
	nparty = 0;
	int k = avatar_index();
	if (k >= 0)
		party[nparty++] = (int16_t) k;
}

void e_uc_import(void)
{
	uint8_t b[208];
	int32_t n;

	if (!e_imported())
		return;
	/* FLAGINIT: a byte a flag */
	uint8_t raw[UC_FLAGS / 2];      /* (on the stack: the original has fewer than 2048 flags) */
	n = e_read_file("GAMEDAT", "FLAGINIT", raw, sizeof raw);
	for (int32_t i = 0; i < n; i++)
		flag_set((int) i, raw[i] != 0);
	/* PARTY: its members (their item references, found as NPC.DAT was read) */
	for (int j = 0; j < 8; j++)
		party_add(e_import_party(j));
	/* GAMETIMA-L: each the clock when it was set (ticks, days): the hour then */
	for (int k = 0; k < UC_TIMERS; k++) {
		char name[16] = "GAMETIMA.DAT";
		name[7] = (char) ('A' + k);
		if (e_read_file("GAMEDAT", name, b, 6) >= 4)
			timers[k] = (int16_t) ((b[2] | b[3] << 8) * 24 + (b[0] | b[1] << 8) / 1500);
	}
	/* U7_OSTIA.DAT: whether the avatar is held (the opening's) */
	if (e_read_file("GAMEDAT", "U7_OSTIA.DAT", b, 1) == 1)
		dont_move = b[0] != 0;
}

int e_uc_section(int k, struct ESection *s)
{
	switch (k) {
	case 0:
		memcpy(s->tag, "FLAG", 4);
		s->size = 1;
		s->count = s->most = sizeof flags;
		s->data = flags;
		return 1;
	case 1:
		memcpy(s->tag, "PRTY", 4);
		s->size = sizeof party[0];
		s->count = (uint32_t) nparty;
		s->most = PARTY_MOST;
		s->data = party;
		return 1;
	case 3:
		memcpy(s->tag, "TIMR", 4);
		s->size = sizeof timers[0];
		s->count = s->most = UC_TIMERS;
		s->data = timers;
		return 1;
	case 2:
		memcpy(s->tag, "OSTA", 4);  /* (the original's OSTIA: the avatar held, the quake) */
		s->size = 1;
		s->count = s->most = sizeof ostia_saved;
		ostia_saved[0] = dont_move;
		ostia_saved[1] = quake;
		s->data = ostia_saved;
		return 1;
	}
	return 0;
}

int e_uc_dont_move(void)
{
	return dont_move;
}

void e_uc_set_dont_move(int on)
{
	dont_move = (uint8_t) (on != 0);
}

int e_uc_restart(void)
{
	int r = restart;

	restart = 0;
	return r;
}

int e_uc_quake_step(void)
{
	int x, y, z;

	if (quake == 0)
		return 0;
	quake--;
	if (place_of_ref(UC_AVATAR, &x, &y, &z))
		e_sound(60, (int16_t) x, (int16_t) y);
	return 1;
}

void e_uc_loaded(void)
{
	nparty = (int) e_save_count("PRTY");
	dont_move = 0;      /* (saved, but the scripts that would let it go are not: never held) */
	kind_dead_loaded(); /* (the party's dead as saved; none dying) */
	quake = ostia_saved[1];
	for (int j = 1; j < nparty; j++) {
		uint16_t tf = npc[party[j]].tf;
		kind_join(party[j], 1);
		npc[party[j]].tf = tf;  /* (as it was saved: walking, or standing) */
	}
	/* what was going on is not: no item being moved, no scripts, nothing asked for */
	dragged = -1;
	memset(scripts, 0, sizeof scripts);
	for (int k = 0; k < nnpc; k++)
		kind_scripted(k, 0);
	nrequests = 0;
	faded = 0;
	avatar_work = -1;
	pending.set = 0;
}
