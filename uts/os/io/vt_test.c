/*
 * uts/os/io/vt_test.c -- the terminal tests itself at every start
 *
 * Not in vt.c, which the iPhone app compiles too (ADR-0042).
 */

#include "kappara/io/vt.h"
#include "kappara/core/printk.h"

/* Static buffer -- 1.6 KiB stack frame is over our 4 KiB kthread
 * stack budget if we ever ran this from a thread.  At kmain time
 * the stack is plenty, but keeping it static documents the intent. */
static struct vt vt_selftest_buf;

static int vt_st_expect_ch(const struct vt *v, int r, int c, uint32_t want,
			   const char *what)
{
	const struct vt_cell *cell = vt_cell_at(v, r, c);
	if (!cell || cell->ch != want) {
		kprintf("vt: SELFTEST FAIL %s: r=%d c=%d got=0x%x want=0x%x\n",
			what, r, c,
			cell ? cell->ch : 0, want);
		return 0;
	}
	return 1;
}

static int vt_st_expect_attr(const struct vt *v, int r, int c,
			     uint8_t fg, uint8_t bg, uint8_t flags,
			     const char *what)
{
	const struct vt_cell *cell = vt_cell_at(v, r, c);
	if (!cell || cell->fg != fg || cell->bg != bg
	          || cell->flags != flags) {
		kprintf("vt: SELFTEST FAIL %s: r=%d c=%d got fg=%u bg=%u fl=0x%x\n",
			what, r, c, cell ? cell->fg : 0,
			cell ? cell->bg : 0, cell ? cell->flags : 0);
		return 0;
	}
	return 1;
}

/* The cursor is there, and its row says exactly this, in UTF-8. */
static int vt_st_expect_row(const struct vt *v, int row, int col,
			    const char *want, const char *what)
{
	char s[4];
	int c = 0, same = v->row == row && v->col == col;
	for (const char *p = want; same && *p; c++) {
		const int n = vt_utf8(v->cells[row][c].ch, s);
		for (int i = 0; i < n && same; i++) same = *p++ == s[i];
	}
	for (; same && c < v->cols; c++) same = v->cells[row][c].ch == ' ';
	if (!same)
		kprintf("vt: SELFTEST FAIL %s: want '%s' and the cursor at r=%d c=%d, it is at r=%d c=%d\n",
			what, want, row, col, v->row, v->col);
	return same;
}

static unsigned vt_st_gone;		/* what the two hooks saw */
static char vt_st_answer[16];

static void vt_st_line_goes(struct vt *v, const struct vt_cell *line)
{
	(void)v;
	vt_st_gone = vt_st_gone << 8 | line[0].ch;
}

static void vt_st_answers(struct vt *v, const char *text)
{
	(void)v;
	for (unsigned i = 0; i < sizeof vt_st_answer; i++)
		if (!(vt_st_answer[i] = text[i])) break;
}

void vt_selftest(void)
{
	struct vt *v = &vt_selftest_buf;
	int ok = 1;

	/* (1) Plain text on row 0, "Hi". */
	vt_init(v);
	vt_feed(v, 'H');
	vt_feed(v, 'i');
	ok &= vt_st_expect_ch(v, 0, 0, 'H', "plain.H");
	ok &= vt_st_expect_ch(v, 0, 1, 'i', "plain.i");
	if (v->row != 0 || v->col != 2) {
		kprintf("vt: SELFTEST FAIL plain.cursor: r=%d c=%d\n",
			v->row, v->col);
		ok = 0;
	}

	/* (2) CR + LF moves to next row col 0. */
	vt_feed(v, '\r');
	vt_feed(v, '\n');
	if (v->row != 1 || v->col != 0) {
		kprintf("vt: SELFTEST FAIL crlf: r=%d c=%d\n",
			v->row, v->col);
		ok = 0;
	}

	/* (3) SGR red foreground + bold + 'R'. */
	const uint8_t sgr[] = "\x1b[1;31mR";
	vt_feed_bytes(v, sgr, sizeof(sgr) - 1);
	ok &= vt_st_expect_ch  (v, 1, 0, 'R', "sgr.ch");
	ok &= vt_st_expect_attr(v, 1, 0, VT_COLOR_RED, VT_COLOR_DEFAULT,
	                       VT_FLAG_BOLD, "sgr.attr");

	/* (4) CSI H positions cursor at (1,1) which is row 0 col 0. */
	const uint8_t cup[] = "\x1b[1;1HX";
	vt_feed_bytes(v, cup, sizeof(cup) - 1);
	ok &= vt_st_expect_ch(v, 0, 0, 'X', "cup.ch");

	/* (5) CSI 2J clears whole screen; previous 'X' goes away. */
	const uint8_t ed[] = "\x1b[2J\x1b[1;1H";
	vt_feed_bytes(v, ed, sizeof(ed) - 1);
	ok &= vt_st_expect_ch(v, 0, 0, ' ', "ed.cleared");

	/* (6) Autowrap: feed 81 'a's onto row 0; the 81st lands at
	 *     row 1 col 0 thanks to xterm phantom-cursor wrap. */
	vt_init(v);
	for (int i = 0; i < 80; i++) vt_feed(v, 'a');
	vt_feed(v, 'b');
	ok &= vt_st_expect_ch(v, 0, 79, 'a', "wrap.last");
	ok &= vt_st_expect_ch(v, 1, 0,  'b', "wrap.next");

	/* (7) Scroll: write LF at last row, top row should vanish. */
	vt_init(v);
	vt_feed(v, 'T');
	for (int i = 0; i < v->rows; i++)
		vt_feed(v, '\n');
	ok &= vt_st_expect_ch(v, 0, 0, ' ', "scroll.gone");

	/* (8) A smaller window keeps the end, and wraps where it ends. */
	vt_init(v);
	const uint8_t lines[] = "one\r\ntwo\r\nthree";
	vt_feed_bytes(v, lines, sizeof(lines) - 1);
	vt_resize(v, 6, 2);
	ok &= vt_st_expect_ch(v, 0, 1, 'w', "resize.kept");
	vt_feed(v, 'X');
	vt_feed(v, 'Y');
	ok &= vt_st_expect_ch(v, 0, 5, 'X', "resize.last");
	ok &= vt_st_expect_ch(v, 1, 0, 'Y', "resize.next");
	vt_resize(v, 80, 24);
	ok &= vt_st_expect_ch(v, 2, 0, ' ', "resize.blank");

	/* (9) Numbers that do not fit into an int: all of the line, not more. */
	vt_init(v);
	const uint8_t huge[] = "\r\nab\x1b[2;1H\x1b[4294966296@"
	                       "cd\x1b[2;1H\x1b[2294967296Pe";
	vt_feed_bytes(v, huge, sizeof(huge) - 1);
	ok &= vt_st_expect_ch(v, 1, 0, 'e', "huge.ch");
	ok &= vt_st_expect_ch(v, 1, 1, ' ', "huge.rest");

	/* (10) Signs of two, three and four bytes; what is no UTF-8 (RFC 3629); and codes: a control
	 *      character inside one, a first number that is missing, titles, other letters. */
	static const struct { const char *what, *in, *want; int row, col; } t[] = {
		{ "signs", "\xe2\x94\x80\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80",
		  "\xe2\x94\x80\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80", 0, 4 },
		{ "half a sign",   "\xe2\x94z\xf0\x9f\r", "\xef\xbf\xbdz\xef\xbf\xbd", 0, 0 },
		{ "too long",      "\xc0\xaf.\xe0\x80", "\xef\xbf\xbd\xef\xbf\xbd.\xef\xbf\xbd\xef\xbf\xbd", 0, 5 },
		{ "erase",         "abcdef\033[3G\033[2X", "ab  ef", 0, 2 },
		{ "to a place",    "\033[3d\033[2a\033[2ex\033[9`y", "  x     y", 4, 9 },
		{ "column only",   "\033[;5Hx", "    x", 0, 5 },
		{ "inside a code", "ab\033[2\010Cx\033[3\033[2Dy", "abyx", 0, 3 },
		{ "titles",        "a\033]0;b\007c\033]2;d\033\\e\033P1$r\033\\f", "acef", 0, 4 },
		{ "other letters", "\033(Ba\033)0b\033%Gc\033$(Cd", "abcd", 0, 4 },
		{ "not for us",    "\033[>4;1mx\033[?2Jy\033[!pz", "xyz", 0, 3 },
	};
	for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
		size_t len = 0;
		while (t[i].in[len]) len++;
		vt_init(v);
		vt_feed_bytes(v, (const uint8_t *)t[i].in, len);
		ok &= vt_st_expect_row(v, t[i].row, t[i].col, t[i].want, t[i].what);
	}
	vt_init(v);
	const uint8_t last[] = "\033[1;80Hx\033[Ky";	/* erased: the line is not full any more */
	vt_feed_bytes(v, last, sizeof(last) - 1);
	ok &= vt_st_expect_ch(v, 0, 79, 'y', "erase the last");

	/* (11) The hooks: the lines that go off the top, and the answers. */
	vt_init(v);
	v->gone   = vt_st_line_goes;
	v->answer = vt_st_answers;
	const uint8_t many[] = "a\r\nb\r\nc\033[24;1H\n\n\033[2;24r\033[24;1H\n\033[2;3H\033[6n";
	vt_st_gone = 0;
	vt_feed_bytes(v, many, sizeof(many) - 1);
	if (vt_st_gone != ('a' << 8 | 'b') || vt_st_answer[2] != '2' || vt_st_answer[4] != '3') {
		kprintf("vt: SELFTEST FAIL hooks: gone=0x%x answer='%s'\n", vt_st_gone, vt_st_answer + 1);
		ok = 0;
	}

	if (ok)
		kprintf("vt: selftest PASS\n");
}
