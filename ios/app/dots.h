/*
 * ios/app/dots.h -- the signs of the green terminal, made of dots
 *
 * Plain C without iOS, so that tools/test-vt.c can test it on a PC.
 */
#ifndef KAPPARA_DOTS_H
#define KAPPARA_DOTS_H

#include <stdbool.h>
#include <stdint.h>

#define DOTS_MAX	30		/* pieces of one sign: three in each of ten rows */

/* Dots that touch in a row are one piece.  Its place in the cell: all four from 0 to 1. */
struct dots { float x, y, w, h; };

/* The pieces of a sign.  How many: 0 for a space, and for a sign that has no dots. */
int dots_of(uint32_t sign, bool bold, struct dots *out);

#endif
