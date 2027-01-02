/*
 * uts/os/io/vt.c -- VT100/ANSI terminal emulator
 *
 * The byte-stream-clean state machine described in the header.
 * Drives a grid of struct vt_cell, as big as the window.  No allocations, no locks,
 * no callbacks but the two hooks -- pure state mutation, suitable for calling from
 * any context (sh_rq_putp, ldterm, switch repaint, ...).
 *
 * The iPhone app compiles this file too (ios/app/history.c), so it includes
 * nothing of the kernel.  The self-test is in vt_test.c.
 *
 * Phase 1 of the virtual-console roadmap.
 *
 * Implementation notes
 * --------------------
 * Cursor model: rows 0..rows-1, cols 0..cols-1.  After writing
 * a char at col cols-1 we DON'T advance the column to cols
 * (that would put it OOB); instead we set wrap_pending=1.  The next
 * printable byte first does CR+LF then writes itself.  This is
 * xterm's "phantom cursor" behaviour and is required for terminals
 * that line-wrap correctly without producing a spurious blank
 * column when the writer ends a line on the right margin.
 *
 * Scroll region: cursor moves and erase ops respect (scroll_top,
 * scroll_bot).  Newlines that step past scroll_bot scroll the
 * region only; rows outside it are immutable.  This is what makes
 * vi/less able to scroll a status bar fixed.
 *
 * SGR: a single CSI m may carry many parameters
 * ("\x1b[0;1;31;40m" = reset + bold + red + black bg).  We walk the
 * params array; each verb changes the pen, which
 * the next printable char picks up.
 */

#include "kappara/io/vt.h"

/* ---- cell-buffer primitives ------------------------------------------- */

static void vt_dirty_row(struct vt *v, int row)
{
	if (row < 0 || row >= v->rows) return;
	if (row < v->dirty_top) v->dirty_top = row;
	if (row > v->dirty_bot) v->dirty_bot = row;
}

static void vt_dirty_range(struct vt *v, int top, int bot)
{
	if (top < 0)          top = 0;
	if (bot >= v->rows)   bot = v->rows - 1;
	if (top > bot)        return;
	if (top < v->dirty_top) v->dirty_top = top;
	if (bot > v->dirty_bot) v->dirty_bot = bot;
}

/* An erased place has the background of the pen. */
static struct vt_cell vt_blank(const struct vt *v)
{
	struct vt_cell blank = { .ch = ' ', .fg = VT_COLOR_DEFAULT, .bg = v->pen.bg };
	return blank;
}

static void vt_clear_row(struct vt *v, int row, int col_start, int col_end)
{
	const struct vt_cell blank = vt_blank(v);
	if (row < 0 || row >= v->rows) return;
	if (col_start < 0)        col_start = 0;
	if (col_end > v->cols)    col_end = v->cols;
	if (col_end <= col_start) return;
	for (int c = col_start; c < col_end; c++)
		v->cells[row][c] = blank;
	vt_dirty_row(v, row);
}

static void vt_clear_region(struct vt *v, int r_start, int r_end)
{
	for (int r = r_start; r < r_end && r < v->rows; r++)
		vt_clear_row(v, r, 0, v->cols);
}

/* Move rows[from..from+count) one step down or up inside the scroll
 * region; the vacated row gets blanked.  Both directions kept in
 * one helper because LF (scroll up) and RI (scroll down) want the
 * same logic. */
static void vt_scroll_up(struct vt *v, int n)
{
	if (n <= 0) return;
	int top = v->scroll_top, bot = v->scroll_bot;
	if (bot < top) return;
	int height = bot - top + 1;
	if (n > height) n = height;

	for (int r = top; r + n <= bot; r++) {
		for (int c = 0; c < v->cols; c++)
			v->cells[r][c] = v->cells[r + n][c];
	}
	for (int r = bot - n + 1; r <= bot; r++)
		vt_clear_row(v, r, 0, v->cols);
	vt_dirty_range(v, top, bot);
}

static void vt_scroll_down(struct vt *v, int n)
{
	if (n <= 0) return;
	int top = v->scroll_top, bot = v->scroll_bot;
	if (bot < top) return;
	int height = bot - top + 1;
	if (n > height) n = height;

	for (int r = bot; r - n >= top; r--) {
		for (int c = 0; c < v->cols; c++)
			v->cells[r][c] = v->cells[r - n][c];
	}
	for (int r = top; r < top + n; r++)
		vt_clear_row(v, r, 0, v->cols);
	vt_dirty_range(v, top, bot);
}

/* ---- cursor + plain-char placement ------------------------------------- */

static void vt_clamp_cursor(struct vt *v)
{
	if (v->row < 0)         v->row = 0;
	if (v->row >= v->rows)  v->row = v->rows - 1;
	if (v->col < 0)         v->col = 0;
	if (v->col >= v->cols)  v->col = v->cols - 1;
}

/* The n upper lines are about to go off the screen: whoever keeps old lines takes them. */
static void vt_lines_go(struct vt *v, int n)
{
	for (int r = 0; v->gone && !v->scroll_top && r < n; r++)
		v->gone(v, v->cells[r]);
}

/* Advance one row, scrolling the region if we walked off the bottom.
 * Column is left alone (caller handles CR separately). */
static void vt_cursor_down(struct vt *v)
{
	if (v->row == v->scroll_bot) {
		vt_lines_go(v, 1);
		vt_scroll_up(v, 1);
	} else if (v->row < v->rows - 1)
		v->row++;
}

/* Reverse-index: opposite of cursor_down. */
static void vt_cursor_up_scroll(struct vt *v)
{
	if (v->row == v->scroll_top)
		vt_scroll_down(v, 1);
	else if (v->row > 0)
		v->row--;
}

static void vt_put_printable(struct vt *v, uint32_t ch)
{
	if (v->wrap_pending) {
		v->cells[v->row][v->col].flags |= VT_FLAG_GOES_ON;
		v->col = 0;
		vt_cursor_down(v);
		v->wrap_pending = 0;
	}
	struct vt_cell cell = v->pen;
	cell.ch = ch;
	v->cells[v->row][v->col] = cell;
	vt_dirty_row(v, v->row);
	if (v->col == v->cols - 1) {
		if (v->autowrap)
			v->wrap_pending = 1;
		/* If autowrap is off, the cursor stays on the right
		 * margin and subsequent prints overwrite the same
		 * cell -- xterm/vt100 behaviour. */
	} else {
		v->col++;
	}
}

/* ---- UTF-8 (RFC 3629, section 4) --------------------------------------- */

/* The first byte says how long a sign is, and what the second one may be: so nothing gets through
 * that is written longer than needed, no half of a UTF-16 pair and nothing above 10FFFF.  Bytes that
 * are no UTF-8 become a VT_BROKEN, one for each piece that began like a sign. */
static void vt_utf8_begin(struct vt *v, uint8_t b)
{
	if (b < 0xc2 || b > 0xf4) {
		v->state = VT_S_GROUND;
		vt_put_printable(v, VT_BROKEN);
		return;
	}
	v->state     = VT_S_UTF8;
	v->utf8_left = b < 0xe0 ? 1 : b < 0xf0 ? 2 : 3;
	v->utf8      = b & (0x3fu >> v->utf8_left);
	v->utf8_from = b == 0xe0 ? 0xa0 : b == 0xf0 ? 0x90 : 0x80;
	v->utf8_to   = b == 0xed ? 0x9f : b == 0xf4 ? 0x8f : 0xbf;
}

/* One of the bytes after it, or something else: then the sign breaks off, and b is new. */
static void vt_utf8_go_on(struct vt *v, uint8_t b)
{
	if (b < v->utf8_from || b > v->utf8_to) {
		v->state = VT_S_GROUND;
		vt_put_printable(v, VT_BROKEN);
		vt_feed(v, b);
		return;
	}
	v->utf8      = v->utf8 << 6 | (b & 0x3f);
	v->utf8_from = 0x80;
	v->utf8_to   = 0xbf;
	if (--v->utf8_left) return;
	v->state = VT_S_GROUND;
	if (v->utf8 < 0xa0) return;	/* a control character: ignored */
	vt_put_printable(v, v->utf8 < 1u << 18 ? v->utf8 : VT_BROKEN);
}

int vt_utf8(uint32_t ch, char *s)
{
	if (ch < 0x80) {
		s[0] = (char)ch;
		return 1;
	}
	const int more = ch < 0x800 ? 1 : ch < 0x10000 ? 2 : 3;
	s[0] = (char)(0xff00u >> (more + 1) | ch >> 6 * more);
	for (int i = 1; i <= more; i++)
		s[i] = (char)(0x80 | (ch >> 6 * (more - i) & 0x3f));
	return more + 1;
}

/* ---- control bytes ----------------------------------------------------- */

static void vt_ctl(struct vt *v, uint8_t b)
{
	switch (b) {
	case 0x07:	/* BEL */
		v->bell_pending = 1;
		break;
	case 0x08:	/* BS */
		v->wrap_pending = 0;
		if (v->col > 0) v->col--;
		break;
	case 0x09: {	/* HT -- next multiple of 8 */
		int next = (v->col & ~7) + 8;
		if (next >= v->cols) next = v->cols - 1;
		v->col = next;
		v->wrap_pending = 0;
		break;
	}
	case 0x0a:	/* LF */
	case 0x0b:	/* VT */
	case 0x0c:	/* FF */
		vt_cursor_down(v);
		v->wrap_pending = 0;
		break;
	case 0x0d:	/* CR */
		v->col = 0;
		v->wrap_pending = 0;
		break;
	default:
		/* All other C0 control bytes (NUL, SOH, ...) are
		 * discarded.  Real terminals also drop them in
		 * GROUND state. */
		break;
	}
}

/* ---- ESC (single-byte finals) ----------------------------------------- */

static void vt_reset_pen(struct vt *v)
{
	v->pen = (struct vt_cell){ .ch = ' ', .fg = VT_COLOR_DEFAULT, .bg = VT_COLOR_DEFAULT };
}

static void vt_reset_defaults(struct vt *v)
{
	vt_reset_pen(v);
	v->saved_pen  = v->pen;
	v->saved_row  = v->saved_col = 0;
	v->scroll_top = 0;
	v->scroll_bot = v->rows - 1;
	v->autowrap   = 1;
	v->cursor_visible = 1;
	v->full           = 0;
	v->wrap_pending   = 0;
}

static void vt_save(struct vt *v)
{
	v->saved_row = v->row;
	v->saved_col = v->col;
	v->saved_pen = v->pen;
}

static void vt_restore(struct vt *v)
{
	v->row = v->saved_row;
	v->col = v->saved_col;
	v->pen = v->saved_pen;
	vt_clamp_cursor(v);
	v->wrap_pending = 0;
}

static void vt_handle_esc(struct vt *v, uint8_t b)
{
	v->state = VT_S_GROUND;
	switch (b) {
	case 'c':	/* RIS -- reset to initial state */
		vt_reset_defaults(v);
		vt_clear_region(v, 0, v->rows);
		v->row = 0;
		v->col = 0;
		break;
	case 'D':	/* IND -- index (cursor down + scroll) */
		vt_cursor_down(v);
		v->wrap_pending = 0;
		break;
	case 'M':	/* RI -- reverse index */
		vt_cursor_up_scroll(v);
		v->wrap_pending = 0;
		break;
	case 'E':	/* NEL -- next line (CR + LF) */
		v->col = 0;
		vt_cursor_down(v);
		v->wrap_pending = 0;
		break;
	case '7':	/* DECSC -- save cursor + attrs */
		vt_save(v);
		break;
	case '8':	/* DECRC -- restore cursor + attrs */
		vt_restore(v);
		break;
	case ']':	/* OSC: a title */
	case 'P':	/* DCS */
	case 'X':	/* SOS */
	case '^':	/* PM */
	case '_':	/* APC */
		v->state = VT_S_STRING;
		break;
	default:
		/* ESC ( B and the like, which letters to use: something comes
		 * between ESC and the end. */
		if (b >= 0x20 && b <= 0x2f) v->state = VT_S_LETTERS;
		/* Ignore unknown ESC <byte> sequences -- real terminals
		 * silently drop them.  We don't want a hostile input
		 * stream to leave us in a bad state. */
		break;
	}
}

/* ---- CSI dispatch ----------------------------------------------------- */

/* params[i], defaulting to `def` if the param wasn't supplied or is 0. */
static int vt_p(const struct vt *v, int i, int def)
{
	if (i >= v->n_params)            return def;
	if (v->params[i] == 0)           return def;
	return v->params[i];
}

/* SGR (Select Graphic Rendition): walk params, apply each. */
static void vt_sgr(struct vt *v)
{
	struct vt_cell *pen = &v->pen;
	if (v->n_params == 0)
		vt_reset_pen(v);	/* "ESC [ m" alone means "ESC [ 0 m" = reset. */
	for (int i = 0; i < v->n_params; i++) {
		const unsigned p = (unsigned)v->params[i];
		if (p == 0)               vt_reset_pen(v);
		else if (p == 1)          pen->flags |= VT_FLAG_BOLD;
		else if (p == 4)          pen->flags |= VT_FLAG_UNDERLINE;
		else if (p == 7)          pen->flags |= VT_FLAG_REVERSE;
		else if (p == 22)         pen->flags &= ~(unsigned)VT_FLAG_BOLD;
		else if (p == 24)         pen->flags &= ~(unsigned)VT_FLAG_UNDERLINE;
		else if (p == 27)         pen->flags &= ~(unsigned)VT_FLAG_REVERSE;
		else if (p >= 30 && p <= 37)   pen->fg = (p - 30) & 7;
		else if (p == 39)         pen->fg = VT_COLOR_DEFAULT;
		else if (p >= 40 && p <= 47)   pen->bg = (p - 40) & 7;
		else if (p == 49)         pen->bg = VT_COLOR_DEFAULT;
		else if (p >= 90 && p <= 97)   pen->fg = ((p - 90) & 7) | VT_COLOR_BRIGHT;
		else if (p >= 100 && p <= 107) pen->bg = ((p - 100) & 7) | VT_COLOR_BRIGHT;
		/* Unknown SGR codes silently ignored (real terminals do
		 * the same; the next param keeps the walk going). */
	}
}

/* Erase in display (J).
 *   0 (default): from cursor to end of screen.
 *   1          : from start of screen to cursor (inclusive).
 *   2          : whole screen.
 *   3          : whole screen + scrollback (we have none -- same as 2).
 */
static void vt_ed(struct vt *v)
{
	int mode = vt_p(v, 0, 0);
	if (mode == 0 || v->n_params == 0) {
		vt_clear_row(v, v->row, v->col, v->cols);
		vt_clear_region(v, v->row + 1, v->rows);
	} else if (mode == 1) {
		vt_clear_region(v, 0, v->row);
		vt_clear_row(v, v->row, 0, v->col + 1);
	} else if (mode == 2 || mode == 3) {
		vt_clear_region(v, 0, v->rows);
	}
	v->wrap_pending = 0;
}

/* Erase in line (K). */
static void vt_el(struct vt *v)
{
	int mode = vt_p(v, 0, 0);
	if (mode == 0 || v->n_params == 0)
		vt_clear_row(v, v->row, v->col, v->cols);
	else if (mode == 1)
		vt_clear_row(v, v->row, 0, v->col + 1);
	else if (mode == 2)
		vt_clear_row(v, v->row, 0, v->cols);
	v->wrap_pending = 0;
}

static void vt_decset_decrst(struct vt *v, int set)
{
	for (int i = 0; i < v->n_params; i++) {
		switch (v->params[i]) {
		case 7:		v->autowrap = set;       break;
		case 25:	v->cursor_visible = set; break;
		case 1049:	v->full = set;           break;
		default: /* unknown DEC private mode -- ignore */ break;
		}
	}
}

/* A number of a place on the screen: three digits at most. */
static char *vt_number(char *s, int n)
{
	if (n >= 100) *s++ = (char)('0' + n / 100);
	if (n >= 10)  *s++ = (char)('0' + n / 10 % 10);
	*s++ = (char)('0' + n % 10);
	return s;
}

/* DSR and DA: "ready", where the cursor is, and "a VT102". */
static void vt_question(struct vt *v, uint8_t final)
{
	const int what = vt_p(v, 0, 0);
	char s[16] = "\033[", *end = s + 2;
	if (!v->answer) return;
	if (final == 'c' && what == 0) v->answer(v, "\033[?6c");
	if (final == 'n' && what == 5) v->answer(v, "\033[0n");
	if (final != 'n' || what != 6) return;
	end = vt_number(end, v->row + 1);
	*end++ = ';';
	end = vt_number(end, v->col + 1);
	*end++ = 'R';
	*end = 0;
	v->answer(v, s);
}

static void vt_dispatch_csi(struct vt *v, uint8_t final)
{
	int n;
	v->state = VT_S_GROUND;
	if (v->csi_private) {	/* another set of functions; of those we know two */
		if (v->csi_private == '?' && (final == 'h' || final == 'l'))
			vt_decset_decrst(v, final == 'h');
		return;
	}
	switch (final) {
	case 'A':	/* CUU */
		n = vt_p(v, 0, 1);
		v->row -= n;
		v->wrap_pending = 0;
		break;
	case 'B':	/* CUD */
	case 'e':	/* VPR */
		n = vt_p(v, 0, 1);
		v->row += n;
		v->wrap_pending = 0;
		break;
	case 'C':	/* CUF */
	case 'a':	/* HPR */
		n = vt_p(v, 0, 1);
		v->col += n;
		v->wrap_pending = 0;
		break;
	case 'D':	/* CUB */
		n = vt_p(v, 0, 1);
		v->col -= n;
		v->wrap_pending = 0;
		break;
	case 'E':	/* CNL */
		n = vt_p(v, 0, 1);
		v->row += n;
		v->col = 0;
		v->wrap_pending = 0;
		break;
	case 'F':	/* CPL */
		n = vt_p(v, 0, 1);
		v->row -= n;
		v->col = 0;
		v->wrap_pending = 0;
		break;
	case 'G':	/* CHA -- 1-based column */
	case '`':	/* HPA */
		v->col = vt_p(v, 0, 1) - 1;
		v->wrap_pending = 0;
		break;
	case 'd':	/* VPA -- 1-based row */
		v->row = vt_p(v, 0, 1) - 1;
		v->wrap_pending = 0;
		break;
	case 'H':	/* CUP */
	case 'f':	/* HVP -- alias of CUP */
		v->row = vt_p(v, 0, 1) - 1;
		v->col = vt_p(v, 1, 1) - 1;
		v->wrap_pending = 0;
		break;
	case 'J':	vt_ed(v); break;
	case 'K':	vt_el(v); break;
	case 'L':	/* IL -- insert N lines at cursor */
		n = vt_p(v, 0, 1);
		if (v->row >= v->scroll_top && v->row <= v->scroll_bot) {
			int save_top = v->scroll_top;
			v->scroll_top = v->row;
			vt_scroll_down(v, n);
			v->scroll_top = save_top;
		}
		break;
	case 'M':	/* DL -- delete N lines */
		n = vt_p(v, 0, 1);
		if (v->row >= v->scroll_top && v->row <= v->scroll_bot) {
			int save_top = v->scroll_top;
			v->scroll_top = v->row;
			vt_scroll_up(v, n);
			v->scroll_top = save_top;
		}
		break;
	case '@': {	/* ICH -- insert N blank chars at cursor */
		n = vt_p(v, 0, 1);
		if (n > v->cols - v->col) n = v->cols - v->col;
		for (int c = v->cols - 1; c >= v->col + n; c--)
			v->cells[v->row][c] = v->cells[v->row][c - n];
		vt_clear_row(v, v->row, v->col, v->col + n);
		break;
	}
	case 'P': {	/* DCH -- delete N chars at cursor */
		n = vt_p(v, 0, 1);
		if (n > v->cols - v->col) n = v->cols - v->col;
		for (int c = v->col; c < v->cols - n; c++)
			v->cells[v->row][c] = v->cells[v->row][c + n];
		vt_clear_row(v, v->row, v->cols - n, v->cols);
		break;
	}
	case 'X':	/* ECH -- erase N chars at cursor */
		vt_clear_row(v, v->row, v->col, v->col + vt_p(v, 0, 1));
		break;
	case 'S':	vt_scroll_up(v, vt_p(v, 0, 1)); break;
	case 'T':	vt_scroll_down(v, vt_p(v, 0, 1)); break;
	case 'm':	vt_sgr(v); break;
	case 'r': {	/* DECSTBM -- set scroll region */
		int top = vt_p(v, 0, 1) - 1;
		int bot = vt_p(v, 1, v->rows) - 1;
		if (top < 0) top = 0;
		if (bot >= v->rows) bot = v->rows - 1;
		if (top < bot) {
			v->scroll_top = top;
			v->scroll_bot = bot;
			/* DECSTBM also moves the cursor home. */
			v->row = 0;
			v->col = 0;
			v->wrap_pending = 0;
		}
		break;
	}
	case 's':	/* SCP -- ANSI save cursor */
		vt_save(v);
		break;
	case 'u':	/* RCP -- ANSI restore cursor */
		vt_restore(v);
		break;
	case 'n':	/* DSR */
	case 'c':	/* DA */
		vt_question(v, final);
		break;
	/* ANSI SM and RM, 'h' and 'l' without '?': IRM and a few others
	 * we don't model yet.  Drop. */
	default:
		/* Unknown CSI final -- silently drop, same as
		 * real terminals. */
		break;
	}
	vt_clamp_cursor(v);
}

/* ---- public API ------------------------------------------------------- */

void vt_init(struct vt *v)
{
	v->rows = 24;
	v->cols = 80;
	vt_reset_defaults(v);
	/* The whole room: vt_resize relies on blanks outside the window. */
	for (int r = 0; r < VT_ROWS_MAX; r++)
		for (int c = 0; c < VT_COLS_MAX; c++)
			v->cells[r][c] = v->pen;
	v->row = v->col = 0;
	v->gone   = NULL;
	v->answer = NULL;
	v->state = VT_S_GROUND;
	v->n_params = 0;
	v->csi_private = 0;
	v->bell_pending = 0;
	v->dirty_top = v->rows;	/* > dirty_bot means "nothing dirty" */
	v->dirty_bot = -1;
	for (int i = 0; i < VT_PARAMS_MAX; i++) v->params[i] = 0;
}

void vt_resize(struct vt *v, int cols, int rows)
{
	if (cols > VT_COLS_MAX) cols = VT_COLS_MAX;
	if (rows > VT_ROWS_MAX) rows = VT_ROWS_MAX;
	if (cols < 1 || rows < 1 || (cols == v->cols && rows == v->rows)) return;

	/* The rows down to the cursor are what counts: the upper ones go if there is no room. */
	v->scroll_top = 0;
	v->scroll_bot = v->rows - 1;
	int off = v->row - (rows - 1);
	const struct vt_cell pen = v->pen;	/* new places are empty, whatever comes next */
	vt_reset_pen(v);
	if (off > 0) {
		vt_lines_go(v, off);
		vt_scroll_up(v, off);
		v->row -= off;
	}
	/* Blank, so that nothing old comes back when the window grows again. */
	for (int r = 0; r < v->rows; r++)
		vt_clear_row(v, r, r < rows ? cols : 0, v->cols);
	v->pen = pen;

	v->cols = cols;
	v->rows = rows;
	v->scroll_bot = rows - 1;
	v->wrap_pending = 0;
	vt_clamp_cursor(v);
	vt_mark_all_dirty(v);
}

/* A byte after ESC [.  This function and the next are not inlined: vt_feed would save registers for
 * them with every letter. */
static __attribute__((noinline)) void vt_csi(struct vt *v, uint8_t b)
{
	if (b >= '0' && b <= '9') {
		if (v->n_params == 0) v->n_params = 1;
		int idx = v->n_params - 1;
		/* Five digits: more than any screen has.  A number that no
		 * longer fits into an int would become negative (ADR-0043). */
		if (v->params[idx] < 10000)
			v->params[idx] = v->params[idx] * 10 + (b - '0');
	} else if (b == ';') {
		if (v->n_params == 0) v->n_params = 1;	/* the first was left out */
		if (v->n_params < VT_PARAMS_MAX) {
			v->n_params++;
			v->params[v->n_params - 1] = 0;
		}
	} else if (b >= 0x40) {
		/* Final byte -- dispatch. */
		vt_dispatch_csi(v, b);
	} else {
		/* '?', '>', '$' ...: the same end means something else then. */
		v->csi_private = b;
	}
}

/* Everything but letters and the middle of a code. */
static __attribute__((noinline)) void vt_rest(struct vt *v, uint8_t b)
{
	if (v->state == VT_S_UTF8) {
		vt_utf8_go_on(v, b);
	} else if (v->state >= VT_S_STRING) {	/* a title */
		if (b == 0x07 || b == 0x18 || b == 0x1a
		    || (b == '\\' && v->state == VT_S_STRING_ESC))
			v->state = VT_S_GROUND;
		else
			v->state = b == 0x1b ? VT_S_STRING_ESC : VT_S_STRING;
	} else if (b == 0x1b) {
		v->state = VT_S_ESC;
	} else if (b < 0x20) {
		/* Also in the middle of a code, which then goes on. */
		if (b == 0x18 || b == 0x1a)	/* CAN, SUB: it does not */
			v->state = VT_S_GROUND;
		else
			vt_ctl(v, b);
	} else if (b >= 0x80) {
		vt_utf8_begin(v, b);	/* no part of a code, so that is over */
	} else if (b == 0x7f) {
		/* DEL -- terminals normally ignore. */
	} else if (v->state == VT_S_LETTERS) {
		if (b >= 0x30) v->state = VT_S_GROUND;
	} else {				/* after ESC */
		vt_handle_esc(v, b);
	}
}

void vt_feed(struct vt *v, uint8_t b)
{
	const int letter = b >= 0x20 && b < 0x7f;
	if (letter && v->state == VT_S_GROUND)
		vt_put_printable(v, b);
	else if (letter && v->state == VT_S_CSI)
		vt_csi(v, b);
	else if (b == '[' && v->state == VT_S_ESC) {
		v->state = VT_S_CSI;
		v->n_params = 0;
		v->params[0] = 0;
		v->csi_private = 0;
	} else
		vt_rest(v, b);
}

void vt_feed_bytes(struct vt *v, const uint8_t *buf, size_t len)
{
	for (size_t i = 0; i < len; i++)
		vt_feed(v, buf[i]);
}

int vt_take_bell(struct vt *v)
{
	int b = v->bell_pending;
	v->bell_pending = 0;
	return b;
}

int vt_take_dirty(struct vt *v, int *top, int *bot)
{
	if (v->dirty_top > v->dirty_bot) return 0;
	*top = v->dirty_top;
	*bot = v->dirty_bot;
	v->dirty_top = v->rows;
	v->dirty_bot = -1;
	return 1;
}

void vt_mark_all_dirty(struct vt *v)
{
	v->dirty_top = 0;
	v->dirty_bot = v->rows - 1;
}

const struct vt_cell *vt_cell_at(const struct vt *v, int row, int col)
{
	if (row < 0 || row >= v->rows) return 0;
	if (col < 0 || col >= v->cols) return 0;
	return &v->cells[row][col];
}
