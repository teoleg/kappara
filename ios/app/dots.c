/*
 * ios/app/dots.c -- the signs of the green terminal, made of dots
 *
 * A cell has room for six dots in a row, and for ten rows.  A letter is five dots wide and has the
 * eight rows in the middle: the rest is the room between letters and lines.
 */
#include "dots.h"

#include <string.h>

/* kappara's own letters.  It drew them itself when it ran on a Raspberry Pi. */
#include "../../attic/raspi3b/font8x8.c"

/* Frames: the thin ones of the drawings in kappara's documents, whose ─ is the line of man and tellme too, and
 * the double ones of kc.  They fill their cell, so that they meet.  The lowest bit is the dot on the left, as in
 * the letters. */
static const struct { uint32_t sign; uint8_t row[10]; } frames[] = {
	{ 0x2500, { 0, 0, 0, 0, 0x3f, 0, 0, 0, 0, 0 } },				/* ─ */
	{ 0x2502, { 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 } },	/* │ */
	{ 0x250c, { 0, 0, 0, 0, 0x3c, 0x04, 0x04, 0x04, 0x04, 0x04 } },			/* ┌ */
	{ 0x2510, { 0, 0, 0, 0, 0x07, 0x04, 0x04, 0x04, 0x04, 0x04 } },			/* ┐ */
	{ 0x2514, { 0x04, 0x04, 0x04, 0x04, 0x3c, 0, 0, 0, 0, 0 } },			/* └ */
	{ 0x2518, { 0x04, 0x04, 0x04, 0x04, 0x07, 0, 0, 0, 0, 0 } },			/* ┘ */
	{ 0x251c, { 0x04, 0x04, 0x04, 0x04, 0x3c, 0x04, 0x04, 0x04, 0x04, 0x04 } },	/* ├ */
	{ 0x2524, { 0x04, 0x04, 0x04, 0x04, 0x07, 0x04, 0x04, 0x04, 0x04, 0x04 } },	/* ┤ */
	{ 0x252c, { 0, 0, 0, 0, 0x3f, 0x04, 0x04, 0x04, 0x04, 0x04 } },			/* ┬ */
	{ 0x2534, { 0x04, 0x04, 0x04, 0x04, 0x3f, 0, 0, 0, 0, 0 } },			/* ┴ */
	{ 0x253c, { 0x04, 0x04, 0x04, 0x04, 0x3f, 0x04, 0x04, 0x04, 0x04, 0x04 } },	/* ┼ */
	{ 0x2550, { 0, 0, 0, 0x3f, 0, 0, 0x3f, 0, 0, 0 } },				/* ═ */
	{ 0x2551, { 0x12, 0x12, 0x12, 0x12, 0x12, 0x12, 0x12, 0x12, 0x12, 0x12 } },	/* ║ */
	{ 0x2554, { 0, 0, 0, 0x3e, 0x02, 0x02, 0x32, 0x12, 0x12, 0x12 } },		/* ╔ */
	{ 0x2557, { 0, 0, 0, 0x1f, 0x10, 0x10, 0x13, 0x12, 0x12, 0x12 } },		/* ╗ */
	{ 0x255a, { 0x12, 0x12, 0x12, 0x32, 0x02, 0x02, 0x3e, 0, 0, 0 } },		/* ╚ */
	{ 0x255d, { 0x12, 0x12, 0x12, 0x13, 0x10, 0x10, 0x1f, 0, 0, 0 } },		/* ╝ */
	{ 0x2566, { 0, 0, 0, 0x3f, 0, 0, 0x33, 0x12, 0x12, 0x12 } },			/* ╦ */
	{ 0x2569, { 0x12, 0x12, 0x12, 0x33, 0, 0, 0x3f, 0, 0, 0 } },			/* ╩ */
};

int dots_of(uint32_t sign, bool bold, struct dots *out)
{
	const float below = 0.14f, high = 0.74f;	/* of a row: the rest is dark, like between the lines of a tube */
	float left = 0, more = 0;			/* of a dot */
	uint8_t row[10] = { 0 };
	int n = 0;
	if (sign < 128) {
		memcpy(row + 1, font8x8[sign], sizeof font8x8[sign]);
		left = 0.35f;
		more = bold ? 0.3f : 0.07f;
	} else {
		for (size_t i = 0; i < sizeof frames / sizeof frames[0]; i++)
			if (frames[i].sign == sign) memcpy(row, frames[i].row, sizeof row);
	}
	for (int y = 0; y < 10; y++)
		for (int x = 0, end; x < 6; x = end + 1) {
			for (end = x; row[y] >> end & 1; end++)
				;
			if (end > x)
				out[n++] = (struct dots){ (x + left) / 6, (y + below) / 10,
				                          (end - x + more) / 6, high / 10 };
		}
	return n;
}
