/*
 * ios/app/status.c -- what kappara's files in /proc say, as numbers for the dashboard
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "status.h"

/* The lines of a text, one after the other, each as a text of its own: sscanf would read on
 * into the next line.  Explaining text, which kappara begins with "#", is left out. */
struct lines {
	const char *rest;
	char line[256];
	const char *whole;		/* the same line where it stands in the text, */
	size_t length;			/* which may be longer than `line` has room for */
};

static int next_line(struct lines *l)
{
	while (l->rest && *l->rest) {
		const char *start = l->rest, *end = strchr(start, '\n');
		size_t n = end ? (size_t)(end - start) : strlen(start);
		l->rest = end ? end + 1 : NULL;
		if (*start == '#') continue;
		l->whole  = start;
		l->length = n;
		if (n >= sizeof l->line) n = sizeof l->line - 1;
		memcpy(l->line, start, n);
		l->line[n] = 0;
		return 1;
	}
	return 0;
}

int status_ps(struct status *s, const char *text)
{
	struct lines l = { .rest = text };
	s->threads = s->eevdf = 0;
	while (s->threads < STATUS_THREADS && next_line(&l)) {
		struct status_thread t = { 0 };
		char pri[8], class[8], time[16];
		if (sscanf(l.line, "%d %7s %7s %7s %15s %31[^\n]", &t.tid, t.state, pri, class, time,
		           t.name) != 6) continue;
		t.kernel   = !strcmp(class, "SYS");
		t.idle     = !strcmp(pri, "-");
		t.priority = atoi(pri);
		t.seconds  = atof(time);
		s->eevdf  |= !strcmp(class, "EEVDF");
		s->thread[s->threads++] = t;
	}
	return s->threads > 0;
}

static long number(const char *text, const char *name)
{
	const char *p = strstr(text, name);
	return p ? atol(p + strlen(name)) : 0;
}

/* The same for a count that grows as long as kappara is on. */
static double count(const char *text, const char *name)
{
	const char *p = strstr(text, name);
	return p ? strtod(p + strlen(name), NULL) : 0;
}


/* The lines under the number of the interrupts, and under the names of their columns: its number, who it was,
 * how many came on each core, and the time in microseconds. */
static void interrupts(struct status *s, const char *text)
{
	const char *at = strstr(text, "\ninterrupts:");
	struct lines l = { .rest = at ? at + 1 : "" };
	s->intrs = 0;
	if (!next_line(&l) || !next_line(&l)) return;
	while (s->intrs < STATUS_INTRS && next_line(&l) && *l.line == ' ') {
		struct status_intr *i = &s->intr[s->intrs++];
		char irq[8] = "-";
		int n = 0;
		memset(i, 0, sizeof *i);
		sscanf(l.line, "%7s %15s%n", irq, i->name, &n);
		i->irq = *irq == '-' ? -1 : atoi(irq);
		char *p = l.line + n;
		for (int k = 0; k < s->cores; k++) i->came[k] = strtod(p, &p);
		i->seconds = strtod(p, NULL) / 1e6;
	}
}

/* The handler of each interrupt that has one, and in the second list the threads that it woke. */
int status_intr(struct status *s, const char *text)
{
	struct lines l = { .rest = text };
	s->irqs = 0;
	while (next_line(&l)) {
		struct status_woke w;
		char handler[24];
		int irq;
		const int woke = sscanf(l.line, "%d %d %lf %31[^\n]", &irq, &w.tid, &w.ago, w.name) == 4;
		if (!woke && sscanf(l.line, "%d %*s %*s %*s %*s %*s %23s", &irq, handler) != 2) continue;
		for (int i = 0; i < s->intrs; i++) {
			struct status_intr *k = &s->intr[i];
			if (k->irq != irq) continue;
			if (woke) {
				if (k->wokes < STATUS_WOKES) k->woke[k->wokes++] = w;
			} else if (s->irqs < STATUS_INTRS) {
				strcpy(k->handler, handler);
				s->irq[s->irqs++] = i;
			}
		}
	}
	return s->irqs > 0;
}

/* Under the table kappara counts since it started: how often a core went from one thread to
 * another, the system calls, the interrupts, the time in the kernel.  And the load average, as BSD
 * has it. */
int status_cpuload(struct status *s, const char *text)
{
	struct lines l = { .rest = text };
	s->cores = 0;
	while (s->cores < STATUS_CORES && next_line(&l)) {
		int id, waiting;
		char state[8], runs[32] = "";
		double busy;
		if (sscanf(l.line, "%d %7s %d %lf %31[^\n]", &id, state, &waiting, &busy, runs) < 4)
			continue;
		s->busy[s->cores]    = busy;
		s->waiting[s->cores] = waiting;
		strcpy(s->runs[s->cores++], runs);
	}
	s->kernel     = count(text, "\nkernel time:");
	s->switches   = count(text, "\nthread switches:");
	s->calls      = count(text, "\nsystem calls:");
	s->interrupts = count(text, "\ninterrupts:");
	interrupts(s, text);
	const char *load = strstr(text, "\nload average:");
	s->loadavg[0] = s->loadavg[1] = s->loadavg[2] = 0;
	if (load) sscanf(load + 14, "%lf %lf %lf", &s->loadavg[0], &s->loadavg[1], &s->loadavg[2]);
	return s->cores > 0;
}

int status_meminfo(struct status *s, const char *text)
{
	s->ram_kb      = number(text, "\nram_total_KiB:");
	s->ram_free_kb = number(text, "\npmm_free_KiB:");
	s->pages_free   = number(text, "\npmm_free_pages:");
	s->model_kb     = number(text, "\nmodel_KiB:");
	s->objects      = number(text, "\nslab_objs_used:");
	s->objects_free = number(text, "\nslab_objs_free:");
	s->objects_kb   = number(text, "\nslab_bytes_tot:") / 1024;
	return s->ram_kb > 0;
}

int status_tellme(struct status *s, const char *text)
{
	struct status_answers *a = &s->answers;
	a->questions = number(text, "\nquestions:");
	a->model     = number(text, "\nby the model, with texts:");
	a->learned   = number(text, "\nby the model, learned:");
	a->without   = number(text, "\nwithout a model:");
	a->alone     = number(text, "\nmodel alone:");
	return strstr(text, "\nquestions:") != NULL;
}

/* Two tables: where each disk is mounted and how much room it has, and then how many blocks
 * were read from each and written to it. */
int status_mounts(struct status *s, const char *text)
{
	struct lines l = { .rest = text };
	s->home_kb = s->home_free_kb = 0;
	s->disks   = 0;
	while (next_line(&l)) {
		struct status_disk d = { 0 };
		double read, written;
		if (sscanf(l.line, "%15s on %31s type %7s %ld KB, %ld KB free", d.device, d.where, d.type,
		           &d.kb, &d.free_kb) >= 3) {
			if (s->disks < STATUS_DISKS) s->disk[s->disks++] = d;
			if (strcmp(d.where, "/home")) continue;
			s->home_in_ram  = !strncmp(d.device, "ram", 3);
			s->home_kb      = d.kb;
			s->home_free_kb = d.free_kb;
		} else if (sscanf(l.line, "%15s %lf %lf", d.device, &read, &written) == 3) {
			for (int i = 0; i < s->disks; i++) {
				if (strcmp(s->disk[i].device, d.device)) continue;
				s->disk[i].read    = read;
				s->disk[i].written = written;
			}
		}
	}
	return strstr(text, "MOUNTPOINT") != NULL;
}

static int stands_before(const struct status_kind *a, const struct status_kind *b)
{
	if (a->layers != b->layers) return a->layers > b->layers;
	for (int i = 0; i < a->layers; i++) {
		const int c = strcasecmp(a->layer[i].name, b->layer[i].name);
		if (c) return c < 0;
	}
	return 0;
}

static void keep_kind(struct status_layers *l, const struct status_kind *k)
{
	int at = l->kinds;
	if (!k->layers) return;
	while (at && stands_before(k, &l->kind[at - 1])) at--;
	if (l->kinds < LAYERS_KINDS) l->kinds++;
	else l->more++;				/* the last one falls out, or this one */
	for (int i = l->kinds - 1; i > at; i--) l->kind[i] = l->kind[i - 1];
	if (at < l->kinds) l->kind[at] = *k;
}

/* "VFS       sys_read_impl     sys_write_impl", or "vioblk0     65536 KB".  0: no layer stands in this line. */
static int read_layer(struct status_layer *is, const char *line)
{
	memset(is, 0, sizeof *is);
	if (sscanf(line, "%15s", is->name) != 1) return 0;
	if (sscanf(line, "%*s %ld KB", &is->kb) != 1)
		sscanf(line, "%*s %31s %31s", is->reads, is->writes);
	if (!strcmp(is->reads, "-"))  is->reads[0]  = 0;
	if (!strcmp(is->writes, "-")) is->writes[0] = 0;
	return 1;
}

/* A part for each kind of file: how many there are and in which directories, then a line for each
 * layer with its two functions, and for the disk a line with its size. */
int status_layers(struct status_layers *l, const char *text)
{
	struct lines lines = { .rest = text };
	struct status_kind k = { 0 };
	memset(l, 0, sizeof *l);
	while (next_line(&lines)) {
		struct status_layer is;
		const char *p = lines.line;
		long files;
		int in = 0;
		sscanf(p, "%ld %*s in%n", &files, &in);
		if (in) {				/* "9 files in /home /etc" */
			keep_kind(l, &k);
			memset(&k, 0, sizeof k);
			k.files = files;
			for (p += in; *(p += strspn(p, " ")); p += strcspn(p, " ")) {
				if (k.places < LAYERS_PLACES) sscanf(p, "%23s", k.place[k.places]);
				k.places++;
			}
		} else if (k.layers < LAYERS_DEEP && read_layer(&is, p)) {
			k.layer[k.layers++] = is;
		}
	}
	keep_kind(l, &k);
	return l->kinds > 0;
}

/* ---- /proc/bio, for the picture Flow (ADR-0062) ----------------------- */

static int is_step(const char *line)
{
	static const char *const sign[] = { "=> ", "-> ", "<- ", "<= " };
	line += strspn(line, " ");
	for (int i = 0; i < 4; i++)
		if (!strncmp(line, sign[i], 3)) return 1;
	return 0;
}

/* "  -> bread             buffers  block 263": as many blanks as there are functions that have not returned, a sign, the
 * function, its layer when it is called, and what it is asked for or gives back. */
static void take_step(struct status_step *s, const char *line)
{
	int n = 0;
	memset(s, 0, sizeof *s);
	s->deep = (int)strspn(line, " ") + 1;
	line += s->deep - 1;
	s->back = *line == '<';
	if (s->back) sscanf(line, "%*s %31s %n", s->fn, &n);
	else         sscanf(line, "%*s %31s %15s %n", s->fn, s->layer, &n);
	snprintf(s->what, sizeof s->what, "%s", line + n);
}

/* "cat 39  /home/notes.txt": a program, the number of its thread, and the file.  Both names can have a blank in them. */
static int take_call(struct status_call *c, const char *line)
{
	memset(c, 0, sizeof *c);
	for (const char *end = line; (end = strstr(end, "  ")); end++) {
		const char *at = end;
		while (at > line && at[-1] != ' ') at--;
		if (at == line || (c->tid = atoi(at)) <= 0) continue;
		snprintf(c->who, sizeof c->who, "%.*s", (int)(at - 1 - line), line);
		snprintf(c->path, sizeof c->path, "%s", end + 2);
		return 1;
	}
	return 0;
}

/* The kind of files that has this function and this file: that with the longest directory which the file's name begins
 * with.  -1: none, as for a name that is too long and has lost its beginning. */
static int kind_of(const struct status_layers *l, const char *fn, const char *path)
{
	size_t most = 0;
	int best = -1;
	for (int i = 0; i < l->kinds; i++) {
		const struct status_kind *k = &l->kind[i];
		if (k->layers < 2 || (strcmp(k->layer[1].reads, fn) && strcmp(k->layer[1].writes, fn))) continue;
		for (int p = 0; p < k->places && p < LAYERS_PLACES; p++) {
			const size_t n = strlen(k->place[p]);
			if (n <= most || strncmp(path, k->place[p], n) || (n > 1 && path[n] != '/')) continue;
			most = n;
			best = i;
		}
	}
	return best;
}

/* 11 bytes, 1 byte, -1 */
static void amount(char *to, size_t room, long n)
{
	snprintf(to, room, n < 0 ? "%ld" : n == 1 ? "%ld byte" : "%ld bytes", n);
}

/* What the steps of a call say about all of it. */
static int sum_up(const struct status_calls *r, struct status_call *c)
{
	const struct status_step *s = &r->step[c->first];
	const char *name = s->fn + (strncmp(s->fn, "sys_", 4) ? 0 : 4);
	int deep = 0;
	if (c->steps < 4 || sscanf(s[0].what, "%d, %ld", &c->fd, &c->len) != 2
	    || sscanf(s[1].what, "byte %ld", &c->from) != 1 || sscanf(s[c->steps - 1].what, "%ld", &c->got) != 1)
		return 0;
	for (int i = 0; i < c->steps; i++)
		if (s[i].deep > deep) deep = s[i].deep;
	for (int i = 0; i < r->layers.kinds; i++) c->writes |= !strcmp(r->layers.kind[i].layer[0].writes, s->fn);
	c->kind = kind_of(&r->layers, s[1].fn, c->path);
	snprintf(c->name, sizeof c->name, "%.*s", (int)strcspn(name, "_"), name);
	snprintf(c->title, sizeof c->title, "%s %ss %s", c->who, c->name,
	         strcmp(c->path, "-") ? c->path : "a file that was removed");
	snprintf(c->asks, sizeof c->asks, "%s(%d, buf, %ld)", c->name, c->fd, c->len);
	amount(c->gives, sizeof c->gives, c->got);
	if (deep > 3) strcat(c->gives, ", disk");
	else if (c->got > 0 && !c->more) strcat(c->gives, ", memory");
	else if (!c->got && c->len && !c->more && !c->writes) strcat(c->gives, ", end");
	return 1;
}

/* A line that says how long the record is, and then the calls: a line with the program and the file, and a line for each
 * step.  Each function has to return before the one that called it. */
int status_bio(struct status_calls *r, const struct status_layers *l, const char *text)
{
	struct lines lines = { .rest = text };
	struct status_call *c = NULL, next;
	int called[CALLS_DEEP], deep = 0, steps = 0;	/* the functions that have not returned */
	memset(r, 0, sizeof *r);
	r->layers = *l;
	while (next_line(&lines)) {
		if (is_step(lines.line)) {
			struct status_step *s = &r->step[steps];
			if (!c || steps == CALLS_STEPS) return 0;
			take_step(s, lines.line);
			if (s->back) {
				if (!deep || s->deep != deep || strcmp(s->fn, r->step[called[--deep]].fn)) return 0;
			} else {
				if (deep == CALLS_DEEP || s->deep != deep + 1) return 0;
				called[deep++] = steps;
			}
			steps++;
			c->steps++;
		} else if (deep) {
			if (sscanf(lines.line, " ... %d more", &c->more) != 1) return 0;
		} else if (take_call(&next, lines.line)) {
			if (r->calls == CALLS_MOST) return 0;
			c = &r->call[r->calls++];
			*c = next;
			c->first = steps;
		} else if (!strcmp(lines.line, "full")) {
			r->full = 1;
		} else {
			sscanf(lines.line, "record of %lf ms, %d buffers of %d bytes", &r->lasts, &r->buffers, &r->block);
		}
	}
	for (int i = 0; i < r->calls; i++)
		if (!sum_up(r, &r->call[i])) return 0;
	return !deep && r->buffers > 0 && r->block > 0;
}

/* The step in which the function returns that was called in step i.  Here steps begin with 0. */
static int back_from(const struct status_step *s, int i)
{
	const int deep = s[i].deep;
	while (!s[++i].back || s[i].deep != deep) ;
	return i;
}

/* The next step, from i on, in which a function is called that is so deep; or -1. */
static int next_call(const struct status_step *s, int steps, int i, int deep)
{
	while (i < steps && (s[i].back || s[i].deep != deep)) i++;
	return i < steps ? i : -1;
}

enum { AT_VFS = 1, AT_FS, AT_BUFFERS, AT_DRIVER };	/* how deep these are */

/* A way from the file system to the buffers and back. */
struct trip {
	int  down, driver, up;		/* its steps; driver -1: that was not called */
	int  reads, whole;		/* it gives a buffer with the block; it is for no block but for all that was written */
	int  buffer;
	long block, took;		/* the number of the block; microseconds in the driver */
	char kind[20];			/* what the block is for, like " (bitmap)"; "": it is one of the file's own */
	long from, bytes;		/* so many bytes of the file go through it, from this one on; 0: that is not known */
};

static struct trip trip_at(const struct status_calls *r, const struct status_call *c, int down)
{
	const struct status_step *s = &r->step[c->first];
	struct trip t = { .down = down, .driver = -1, .up = back_from(s, down) };
	char kind[16] = "", other[2];
	t.whole = sscanf(s[down].what, "block %ld %15s", &t.block, kind) < 1;
	if (kind[0]) snprintf(t.kind, sizeof t.kind, " (%s)", kind);
	t.reads = sscanf(s[t.up].what, "buffer %d", &t.buffer) == 1;
	if (!t.reads) sscanf(s[t.up].what, "%*d, buffer %d", &t.buffer);
	if (t.up > down + 1) {
		t.driver = down + 1;
		t.took   = atol(s[back_from(s, t.driver)].what);
	}
	if (t.whole || t.kind[0]) return t;

	/* The file's own blocks come in order, and the first one has the byte where the program is.  That holds only when
	 * there are as many of them as the bytes need: a write behind the end of a file begins with blocks of zeros. */
	const long first = c->from / r->block, end = c->from + c->got;
	long many = 0, mine = 0, block, before = -1;
	for (int i = -1; (i = next_call(s, c->steps, i + 1, AT_BUFFERS)) >= 0; ) {
		if (sscanf(s[i].what, "block %ld %1s", &block, other) != 1) continue;
		if (block != before) many++;
		if (i == down) mine = many - 1;
		before = block;
	}
	if (c->got <= 0 || (many != (end - 1) / r->block - first + 1 && !(c->more && !c->writes))) return t;
	const long start = (first + mine) * r->block;
	t.from  = start > c->from ? start : c->from;
	t.bytes = (start + r->block < end ? start + r->block : end) - t.from;
	return t;
}

/* One sentence more under the picture. */
static void say(struct status_sight *v, const char *format, ...) __attribute__((format(printf, 2, 3)));
static void say(struct status_sight *v, const char *format, ...)
{
	size_t at = strlen(v->words);
	va_list list;
	if (at && at + 1 < sizeof v->words) v->words[at++] = ' ';
	va_start(list, format);
	vsnprintf(v->words + at, sizeof v->words - at, format, list);
	va_end(list);
}

static const char *s_of(long n) { return n == 1 ? "" : "s"; }

/* Why the file system goes to the buffers in the step `next`. */
static void say_why(struct status_sight *v, const struct status_calls *r, const struct status_call *c, int next)
{
	const struct trip t = trip_at(r, c, next);
	const char *fs = v->box[AT_FS].name;
	const int first = next == AT_FS;		/* nothing was done before it */
	if (t.whole)
		say(v, "Now %s waits until the disk has all of that.", fs);
	else if (t.kind[0])
		say(v, "%s %s block %ld%s.", fs, t.reads ? "needs" : "writes", t.block, t.kind);
	else if (!c->writes)
		say(v, first ? "That byte is in block %ld of the disk." : "The next byte is in block %ld.", t.block);
	else if (t.reads)
		say(v, "%s changes only a part of block %ld, so it needs the block first.", fs, t.block);
	else if (t.bytes)
		say(v, "%s copies %ld byte%s from buf to buffer %d, for block %ld.", fs, t.bytes, s_of(t.bytes),
		    t.buffer, t.block);
	else
		say(v, "%s writes block %ld of the file.", fs, t.block);
}

/* What happens in the step `is`.  `t`: the way to the buffers that it belongs to, if it belongs to one. */
static void say_step(struct status_sight *v, const struct status_calls *r, const struct status_call *c, int is,
                     const struct trip *t)
{
	const struct status_step *s = &r->step[c->first];
	const char *fs = v->box[AT_FS].name, *driver = v->box[AT_DRIVER].name;
	const int next = next_call(s, c->steps, is, AT_BUFFERS);	/* to the buffers: this step, or a later one */
	switch (s[is].back ? -s[is].deep : s[is].deep) {
	case AT_VFS:
		if (strcmp(c->path, "-")) say(v, "File %d of %s is %s.", c->fd, c->who, c->path);
		else say(v, "File %d of %s was removed, but it is still open.", c->fd, c->who);
		say(v, "It is a file of %s.", fs);
		break;
	case AT_FS:
		if (!c->len) {
			say(v, "For 0 bytes there is nothing to do.");
		} else if (next < 0 && !c->more && !c->got && !c->writes) {
			say(v, "The file ends here. There is nothing more to read.");
		} else {
			say(v, "%s is at byte %ld of the file.", c->who, c->from);
			if (next >= 0) say_why(v, r, c, next);
			else if (c->more) say(v, "The record has no room for its blocks.");
			else if (c->got > 0) say(v, "Those bytes are in memory. No disk is needed.");
			else say(v, "%s cannot do it.", fs);
		}
		break;
	case AT_BUFFERS:
		if (t->whole && t->driver < 0)
			say(v, "The driver has no function for that, so there is nothing to wait for.");
		else if (t->whole)
			say(v, "All that was written must be on %s now.", s[is].what);
		else if (!t->reads)
			say(v, "Block %ld is in buffer %d. It goes to the disk at once.", t->block, t->buffer);
		else if (t->driver < 0)
			say(v, "Block %ld is in memory already, in buffer %d. The disk is not needed.", t->block, t->buffer);
		else
			say(v, "Block %ld is in none of the %d buffers. It gets buffer %d.", t->block, r->buffers, t->buffer);
		break;
	case AT_DRIVER:
		if (t->whole)
			say(v, "%s waits until %s has put all of it down.", driver, s[is].what);
		else if (t->reads)
			say(v, "%s reads block %ld from %s into buffer %d.", driver, t->block, s[is].what, t->buffer);
		else
			say(v, "%s writes block %ld from buffer %d to %s.", driver, t->block, t->buffer, s[is].what);
		say(v, "That took %ld µs.", t->took);
		break;
	case -AT_DRIVER:
		if (t->whole) say(v, "Now all of it is on the disk.");
		else if (t->reads) say(v, "Now block %ld is in memory.", t->block);
		else say(v, "Now %s has block %ld.", s[t->driver].what, t->block);
		break;
	case -AT_BUFFERS:
		if (!c->writes && t->bytes)
			say(v, "%s copies %ld byte%s from buffer %d to buf, in the memory of %s.", fs, t->bytes,
			    s_of(t->bytes), t->buffer, c->who);
		else if (!c->writes)
			say(v, "%s copies from buffer %d to buf, in the memory of %s.", fs, t->buffer, c->who);
		if (next >= 0) say_why(v, r, c, next);
		else if (c->more) say(v, "The record has no room for %d more block%s.", c->more, s_of(c->more));
		else if (c->writes && c->got < 0) say(v, "%s cannot go on.", fs);
		else if (c->writes) say(v, "That was the last block. %s has written %ld byte%s.", fs, c->got, s_of(c->got));
		break;
	case -AT_FS:
		say(v, "%s passes the number on.", v->box[AT_VFS].name);
		break;
	case -AT_VFS:
		say(v, "%s() gives %ld to %s.", c->name, c->got, c->who);
		break;
	}
}

/* The short texts inside the boxes, and the step in which each of them happens. */
static void fill_boxes(struct status_sight *v, const struct status_call *c, const struct trip *t)
{
	char (*fs)[64] = v->box[AT_FS].does, *buffers = v->box[AT_BUFFERS].does[0];
	const size_t room = sizeof fs[0];
	snprintf(v->box[AT_VFS].does[0], room, "%d is a file\nof %s", c->fd, v->box[AT_FS].name);
	v->box[AT_VFS].when[0] = 1;
	v->box[AT_FS].when[0]  = AT_FS;
	if (!t) {				/* it does not come to the buffers */
		if (c->more || !c->len) return;
		if (c->got > 0) snprintf(fs[0], room, "has it in\nmemory");
		else if (!c->got && !c->writes) snprintf(fs[0], room, "the file\nends here");
		return;
	}
	v->box[AT_FS].when[0]      = t->down;		/* the step before this one, which has the number t->down + 1 */
	v->box[AT_FS].when[1]      = t->up + 1;
	v->box[AT_BUFFERS].when[0] = t->down + 1;
	if (t->whole) {
		snprintf(fs[0], room, "waits for\nthe disk");
		return;
	}
	if (t->kind[0]) snprintf(fs[0], room, "%s\nblock %ld", t->reads ? "needs" : "writes", t->block);
	else if (c->writes && t->reads) snprintf(fs[0], room, "needs the old\nblock %ld", t->block);
	else if (c->writes && t->bytes)
		snprintf(fs[0], room, "%ld byte%s\nto block %ld", t->bytes, t->bytes == 1 ? " goes" : "s go", t->block);
	else if (c->writes) snprintf(fs[0], room, "writes\nblock %ld", t->block);
	else if (t->bytes) snprintf(fs[0], room, "byte %ld is in\nblock %ld", t->from, t->block);
	else snprintf(fs[0], room, "needs\nblock %ld", t->block);
	if (!c->writes && t->bytes) snprintf(fs[1], room, "copies %ld\nbyte%s to buf", t->bytes, s_of(t->bytes));
	if (!t->reads) snprintf(buffers, room, "in buffer %d", t->buffer);
	else snprintf(buffers, room, "%s", t->driver < 0 ? "in memory\nalready" : "not in\nmemory");
}

/* The names of the boxes.  Where this way does not come, they stand in /proc/layers; or, when it is not known which kind
 * of file this is, in another step of the call. */
static void name_boxes(struct status_sight *v, const struct status_calls *r, const struct status_call *c,
                       const int *down, int deep)
{
	const struct status_step *s = &r->step[c->first];
	const struct status_kind *k = c->kind < 0 ? NULL : &r->layers.kind[c->kind];
	const struct status_layer *disk = k && k->layer[k->layers - 1].kb ? &k->layer[k->layers - 1] : NULL;
	const int layers = k ? k->layers - (disk != NULL) : 0;
	snprintf(v->box[0].name, sizeof v->box[0].name, "%s", c->who);
	snprintf(v->box[0].fn, sizeof v->box[0].fn, "thread %d", c->tid);
	for (v->boxes = 1; v->boxes <= CALLS_DEEP; v->boxes++) {
		const int d = v->boxes, other = next_call(s, c->steps, 0, d);
		const char *name = NULL, *fn = NULL;
		if (d > deep && d <= layers) {
			name = k->layer[d - 1].name;
			fn   = c->writes ? k->layer[d - 1].writes : k->layer[d - 1].reads;
		} else if (other >= 0) {
			name = s[d <= deep ? down[d] : other].layer;
			fn   = s[d <= deep ? down[d] : other].fn;
		} else {
			break;
		}
		v->box[d].dark = d > deep;
		snprintf(v->box[d].name, sizeof v->box[d].name, "%s", name);
		snprintf(v->box[d].fn, sizeof v->box[d].fn, "%s", fn);
		if (d == AT_DRIVER) snprintf(v->disk, sizeof v->disk, "%.15s", d <= deep ? s[down[d]].what
		                                     : disk ? disk->name : other >= 0 ? s[other].what : "");
	}
	for (int i = 0; i < r->layers.kinds; i++) {
		k = &r->layers.kind[i];
		if (!strcmp(k->layer[k->layers - 1].name, v->disk)) v->kb = k->layer[k->layers - 1].kb;
	}
}

void status_sight(struct status_sight *v, const struct status_calls *r, int call, int step)
{
	const struct status_call *c = &r->call[call];
	const struct status_step *s = &r->step[c->first];
	const int is = step - 1;
	int down[CALLS_DEEP + 1] = { 0 }, deep = 0;
	struct trip t;
	memset(v, 0, sizeof *v);
	/* Of the ways down that are so deep, the last one that began; before that the first one. */
	for (int from = 0, to = c->steps; deep < CALLS_DEEP; deep++) {
		int at = next_call(s, to, from, deep + 1);
		if (at < 0) break;
		for (int i = at; (i = next_call(s, to, i + 1, deep + 1)) >= 0 && i <= is; ) at = i;
		down[deep + 1] = at;
		v->arrow[deep][0].step = at + 1;
		v->arrow[deep][1].step = back_from(s, at) + 1;
		from = at + 1;
		to   = back_from(s, at);
	}
	v->at = s[is].deep - s[is].back;
	name_boxes(v, r, c, down, deep);

	snprintf(v->arrow[0][0].says, sizeof v->arrow[0][0].says, "%s", c->asks);
	if (strcmp(c->path, "-")) snprintf(v->arrow[1][0].says, sizeof v->arrow[1][0].says, "%s", c->path);
	else snprintf(v->arrow[1][0].says, sizeof v->arrow[1][0].says, "file %d", c->fd);
	for (int i = 0; i < 2; i++) amount(v->arrow[i][1].says, sizeof v->arrow[i][1].says, c->got);
	if (deep < AT_BUFFERS) {
		fill_boxes(v, c, NULL);
		say_step(v, r, c, is, NULL);
		return;
	}
	t = trip_at(r, c, down[AT_BUFFERS]);
	fill_boxes(v, c, &t);
	say_step(v, r, c, is, &t);
	char *to = v->arrow[AT_BUFFERS - 1][0].says, *back = v->arrow[AT_BUFFERS - 1][1].says;
	const size_t room = sizeof v->arrow[0][0].says;
	if (t.whole) snprintf(to, room, "%s", s[t.down].what);
	else snprintf(to, room, "block %ld%s", t.block, t.kind);
	snprintf(back, room, "%.*s", (int)strcspn(s[t.up].what, ","), s[t.up].what);
	if (t.driver < 0) return;
	to   = v->arrow[AT_DRIVER - 1][0].says;
	back = v->arrow[AT_DRIVER - 1][1].says;
	if (t.whole) snprintf(to, room, "%s", s[t.driver].what);
	else snprintf(to, room, "block %ld %s buffer %d", t.block, t.reads ? "into" : "from", t.buffer);
	snprintf(back, room, "%ld µs", t.took);
}

/* ---- one file and its blocks, for the picture Snapshot (ADR-0063) ----- */

static int kind_named(const struct status_snap *s, const char *name)
{
	for (int k = 0; k < s->kinds; k++)
		if (!strcmp(s->kind[k], name)) return k;
	return -1;
}

static int disk_named(const struct status_snap *s, const char *name)
{
	for (int i = 0; i < s->disks; i++)
		if (!strcmp(s->disk[i].name, name)) return i;
	return -1;
}

int status_file_named(const struct status_snap *s, const char *path)
{
	for (int i = 0; i < s->files; i++)
		if (!strcmp(s->file[i].path, path)) return i;
	return -1;
}

/* The name of a file is the end of its line, from `at` on, and can have blanks in it.  One that is too long loses its
 * end, but not in the middle of a letter. */
static void take_path(char *to, size_t room, const struct lines *l, int at)
{
	size_t n = l->length - (size_t)at;
	if (n >= room)
		for (n = room - 1; n && (l->whole[at + (int)n] & 0xc0) == 0x80; n--) ;
	memcpy(to, l->whole + at, n);
	to[n] = 0;
}

/* The next line of one of the lists in /proc/extents.  Each list begins with the names of its columns. */
static int next_in(struct lines *l, int *list, int which)
{
	while (next_line(l)) {
		if (!strncmp(l->line, "DISK ", 5)) ++*list;
		else if (*list == which && l->line[0]) return 1;
	}
	return 0;
}

/* The names of the layers above a disk, from /proc/layers.  A disk that has only directories is not in there.  It gets the
 * names of another one, and its driver is known from /proc/extents. */
static void name_layers(struct status_snap *s, int d, const struct status_layers *l, const char *driver)
{
	int found = 0;
	for (int i = 0; i < l->kinds && !found; i++) {
		const struct status_kind *k = &l->kind[i];
		const struct status_layer *disk = &k->layer[k->layers - 1];
		if (!disk->kb || k->layers < 5) continue;
		found = !strcmp(disk->name, s->disk[d].name);
		strcpy(s->disk[d].above[0], k->layer[0].name);
		for (int n = 1; n < 4; n++) strcpy(s->disk[d].above[n], disk[n - 4].name);
	}
	strcpy(s->disk[d].above[3], driver);
}

/* The second part of /proc/buf has the kinds of blocks, and the third one a line for each buffer. */
static void take_buffers(struct status_snap *s, const char *text)
{
	struct lines l = { .rest = text };
	int part = 0;
	while (next_line(&l)) {
		char kind[16], name[16];
		long block;
		if (!strncmp(l.line, "KIND ", 5)) {
			part = 1;
		} else if (!strncmp(l.line, "BUF ", 4)) {
			part = 2;
		} else if (part == 1 && s->kinds < SNAP_KINDS) {
			s->kinds += sscanf(l.line, "%15s", s->kind[s->kinds]) == 1;
		} else if (part == 2 && s->buffers < SNAP_BUFFERS
		           && sscanf(l.line, "%*d %15s %ld %*d %15s", name, &block, kind) == 3) {
			const int b = s->buffers++, d = disk_named(s, name);
			strcpy(s->buffer[b].name, name);
			s->buffer[b].disk  = d;
			s->buffer[b].kind  = kind_named(s, kind);
			s->buffer[b].block = block;
			if (d < 0) continue;
			if (block < 0 || block >= s->disk[d].blocks) s->buffer[b].disk = -1;
			else s->disk[d].block[block].buffer = (short)b;
		}
	}
}

/* The directory that has the name of this file.  Each directory stands before what is in it.  -1: it is on no disk, or on
 * another one. */
static int directory_of(const struct status_snap *s, const struct status_file *f)
{
	const char *end = strrchr(f->path, '/');
	for (int i = 0; end && i < s->files; i++) {
		const struct status_file *d = &s->file[i];
		if (d->disk == f->disk && strlen(d->path) == (size_t)(end - f->path)
		    && !strncmp(d->path, f->path, (size_t)(end - f->path))) return i;
	}
	return -1;
}

/* The fourth list: the inode of each file. */
static int take_files(struct status_snap *s, const char *text)
{
	struct lines l = { .rest = text };
	int list = 0;
	while (next_in(&l, &list, 4)) {
		struct status_file f = { .kind = -1, .first = -1, .last = -1 };
		char disk[16];
		int at = 0;
		if (sscanf(l.line, "%15s %ld %ld %ld %n", disk, &f.inode, &f.home, &f.bytes, &at) != 4 || !at) return 0;
		if ((f.disk = disk_named(s, disk)) < 0) continue;	/* there was no room for this disk */
		if (f.home < 0 || f.home >= s->disk[f.disk].blocks || f.bytes < 0) return 0;
		take_path(f.path, sizeof f.path, &l, at);
		f.dir = directory_of(s, &f);
		if (s->files == SNAP_FILES) s->more++;
		else s->file[s->files++] = f;
	}
	return s->files > 0;
}

/* The second list has what each block is for, in order.  The third one says whose the blocks of files and directories are,
 * so that is put over it: in the second one a directory is a file. */
static int take_blocks(struct status_snap *s, const char *text, int which)
{
	struct lines l = { .rest = text };
	long next[STATUS_DISKS] = { 0 };
	int list = 0;
	while (next_in(&l, &list, which)) {
		char disk[16], kind[16], path[sizeof s->file[0].path];
		long first, many;
		int at = 0, file = -1;
		if (sscanf(l.line, "%15s %ld %ld %15s %n", disk, &first, &many, kind, &at) != 4) return 0;
		const int d = disk_named(s, disk), k = kind_named(s, kind);
		if (d < 0) continue;
		if (first < 0 || many < 1 || many > s->disk[d].blocks - first || (which == 2 && first != next[d])) return 0;
		next[d] = first + many;
		if (which == 3) {
			take_path(path, sizeof path, &l, at);
			file = status_file_named(s, path);
		}
		for (long i = first; i < first + many; i++) {
			struct status_block *b = &s->disk[d].block[i];
			b->kind = (short)k;
			b->file = (short)file;
			if (file >= 0) s->file[file].held += b->buffer >= 0;
		}
		if (file < 0) continue;
		struct status_file *f = &s->file[file];
		if (!f->blocks) f->first = first;
		f->pieces += !f->blocks || first != f->last + 1;
		f->blocks += many;
		f->last    = first + many - 1;
		f->kind    = k;
	}
	for (int i = 0; which == 2 && i < s->disks; i++)
		if (next[i] != s->disk[i].blocks) return 0;
	return 1;
}

struct status_snap *status_snap(const char *buf, const char *extents, const char *layers)
{
	struct status_layers l;
	struct lines is = { .rest = extents };
	struct status_snap *s;
	struct status_block *next;
	char name[16], driver[16];
	long blocks, all = 0;
	int list = 0;
	while (next_in(&is, &list, 1))
		if (sscanf(is.line, "%*s %ld", &blocks) == 1 && blocks > 0) all += blocks;
	if (!all || !status_layers(&l, layers) || !(s = calloc(1, sizeof *s + (size_t)all * sizeof *next))) return NULL;
	next = (struct status_block *)(s + 1);
	for (long i = 0; i < all; i++) next[i] = (struct status_block){ .kind = -1, .file = -1, .buffer = -1 };
	is   = (struct lines){ .rest = extents };
	list = 0;
	while (s->disks < STATUS_DISKS && next_in(&is, &list, 1)) {
		if (sscanf(is.line, "%15s %ld %*d %15s", name, &blocks, driver) != 3 || blocks < 1) continue;
		strcpy(s->disk[s->disks].name, name);
		s->disk[s->disks].blocks = blocks;
		s->disk[s->disks].kb     = 4 * blocks;		/* one has 4096 bytes */
		s->disk[s->disks].block  = next;
		name_layers(s, s->disks++, &l, driver);
		next += blocks;
	}
	take_buffers(s, buf);
	if (s->kinds && s->buffers && take_files(s, extents) && take_blocks(s, extents, 2) && take_blocks(s, extents, 3))
		return s;
	free(s);
	return NULL;
}

int status_first_file(const struct status_snap *s)
{
	for (int i = 0; i < s->files; i++)
		if (s->file[i].dir >= 0 && s->file[i].held) return i;
	return 0;
}

/* The disk and the number of the block that this square is, or 0: there is none, or its disk is not mounted. */
static int square(const struct status_snap *s, int *disk, long *at)
{
	if (*disk >= 0) return *at >= 0 && *at < s->disk[*disk].blocks;
	if (*at < 0 || *at >= s->buffers) return 0;
	*disk = s->buffer[*at].disk;
	*at   = s->buffer[*at].block;
	return *disk >= 0;
}

int status_mark(const struct status_snap *s, int file, int disk, long at)
{
	const struct status_file *f = &s->file[file];
	if (!square(s, &disk, &at) || disk != f->disk) return 0;
	const int of = s->disk[disk].block[at].file;
	return at == f->home ? 2 : of == file ? 3 : of >= 0 && of == f->dir ? 1 : 0;
}

int status_owner(const struct status_snap *s, int disk, long at)
{
	return square(s, &disk, &at) ? s->disk[disk].block[at].file : -1;
}

int status_rows(const struct status_snap *s, int file, int disk, long row[2 * SNAP_ROWS + 1])
{
	const long all = disk < 0 ? s->buffers : s->disk[disk].blocks;
	long next = 0;
	int n = 0, drawn = 0;
	for (long first = 0; first < all && drawn < SNAP_ROWS; first += SNAP_WIDE) {
		int wanted = all <= SNAP_ROWS * SNAP_WIDE;
		for (int i = 0; i < SNAP_WIDE; i++) wanted |= status_mark(s, file, disk, first + i) != 0;
		if (!wanted) continue;
		if (first != next) row[n++] = -1;
		row[n++] = first;
		next = first + SNAP_WIDE;
		drawn++;
	}
	if (next < all) row[n++] = -1;
	return n;
}

void status_tell(char *to, unsigned long room, const struct status_snap *s, int disk, long at)
{
	const long buffer = at;
	const int in_memory = disk < 0;
	to[0] = 0;
	if (!square(s, &disk, &at)) {
		if (!in_memory || buffer < 0 || buffer >= s->buffers) return;
		if (!strcmp(s->buffer[buffer].name, "-")) snprintf(to, room, "Buffer %ld is still empty.", buffer);
		else snprintf(to, room, "Buffer %ld has block %ld of %s. That disk is not mounted.", buffer, at,
		              s->buffer[buffer].name);
		return;
	}
	const struct status_block *b = &s->disk[disk].block[at];
	const int n = snprintf(to, room, "Block %ld of %s: %s.", at, s->disk[disk].name, b->kind < 0 ? "-" : s->kind[b->kind]);
	if (n < 0 || (size_t)n >= room) return;
	if (b->buffer < 0) snprintf(to + n, room - (size_t)n, " Not in memory.");
	else snprintf(to + n, room - (size_t)n, " In buffer %d.", b->buffer);
}

/* block 258; blocks 13 and 14; blocks 15 to 17; 12 blocks; no block */
static void name_blocks(char *to, size_t room, const struct status_file *f)
{
	if (!f->blocks) snprintf(to, room, "no block");
	else if (f->blocks == 1) snprintf(to, room, "block %ld", f->first);
	else if (f->pieces == 1) snprintf(to, room, "blocks %ld %s %ld", f->first, f->blocks == 2 ? "and" : "to", f->last);
	else snprintf(to, room, "%ld blocks", f->blocks);
}

void status_parts(struct status_part part[3], const struct status_snap *s, int file)
{
	const struct status_file *f = &s->file[file], *dir = f->dir < 0 ? NULL : &s->file[f->dir];
	const struct status_block *home = &s->disk[f->disk].block[f->home];
	const char *last = strrchr(f->path, '/'), *them = f->bytes == 1 ? "it" : "them";
	char size[40], blocks[48];
	size_t n;
	memset(part, 0, 3 * sizeof *part);
	amount(size, sizeof size, f->bytes);
	name_blocks(blocks, sizeof blocks, f);

	/* 1, the directory */
	snprintf(part[0].head, sizeof part[0].head, "directory");
	part[0].kind = dir ? dir->kind : -1;
	part[0].held = dir && dir->held;
	if (dir) {
		snprintf(part[0].has, sizeof part[0].has, "%.39s", last ? last + 1 : f->path);
		snprintf(part[0].leads, sizeof part[0].leads, "%ld", f->inode);
		name_blocks(part[0].place, sizeof part[0].place, dir);
		snprintf(part[0].says, sizeof part[0].says, "Directory %s has the name. It says: inode %ld.", dir->path, f->inode);
	} else {
		snprintf(part[0].has, sizeof part[0].has, "none");
		snprintf(part[0].place, sizeof part[0].place, "no block");
		snprintf(part[0].says, sizeof part[0].says, "%s shows this directory of %s here.", s->disk[f->disk].above[0],
		         s->disk[f->disk].name);
	}

	/* 2, the inode */
	snprintf(part[1].head, sizeof part[1].head, "inode %ld", f->inode);
	snprintf(part[1].has, sizeof part[1].has, "%s", size);
	if (f->blocks) snprintf(part[1].leads, sizeof part[1].leads, "%ld", f->first);
	snprintf(part[1].place, sizeof part[1].place, "block %ld", f->home);
	part[1].kind = home->kind;
	part[1].held = home->buffer >= 0;
	n = (size_t)snprintf(part[1].says, sizeof part[1].says, "Inode %ld says: %s, ", f->inode, size);
	if (!f->blocks)
		snprintf(part[1].says + n, sizeof part[1].says - n, "so it has no block.");
	else if (f->blocks == 1)
		snprintf(part[1].says + n, sizeof part[1].says - n, "and %s in block %ld.", f->bytes == 1 ? "it is" : "they are",
		         f->first);
	else if (f->pieces == 1)
		snprintf(part[1].says + n, sizeof part[1].says - n, "from block %ld on.", f->first);
	else
		snprintf(part[1].says + n, sizeof part[1].says - n, "in %d pieces. The first one begins at block %ld.", f->pieces,
		         f->first);

	/* 3, the data */
	snprintf(part[2].head, sizeof part[2].head, "data");
	snprintf(part[2].has, sizeof part[2].has, "%s", size);
	snprintf(part[2].place, sizeof part[2].place, "%s", blocks);
	part[2].kind = f->blocks ? f->kind : -1;
	part[2].held = f->held > 0;
	if (!f->blocks) return;
	n = (size_t)snprintf(part[2].says, sizeof part[2].says, "%s %s %s. ", blocks, f->blocks == 1 ? "has" : "have", them);
	if (part[2].says[0] == 'b') part[2].says[0] = 'B';
	if (f->blocks > 1 && f->held == f->blocks)
		snprintf(part[2].says + n, sizeof part[2].says - n, "All of them are in memory.");
	else if (f->blocks > 1 && !f->held)
		snprintf(part[2].says + n, sizeof part[2].says - n, "None of them is in memory.");
	else if (f->blocks > 1)
		snprintf(part[2].says + n, sizeof part[2].says - n, "%ld of them %s in memory.", f->held, f->held == 1 ? "is" : "are");
	else if (f->held)
		snprintf(part[2].says + n, sizeof part[2].says - n, "A copy is in buffer %d.",
		         s->disk[f->disk].block[f->first].buffer);
	else
		snprintf(part[2].says + n, sizeof part[2].says - n, "It is not in memory.");
}

static void address(const char *text, const char *name, char out[16])
{
	const char *p = strstr(text, name);
	out[0] = 0;
	if (p) sscanf(p + strlen(name), "%15s", out);
}

/* The interface with this name, a new one while there is room, else NULL. */
static struct status_net *net_named(struct status *s, const char *name)
{
	for (int i = 0; i < s->nets; i++)
		if (!strcmp(s->net[i].name, name)) return &s->net[i];
	if (s->nets == STATUS_NETS) return NULL;
	struct status_net *n = &s->net[s->nets++];
	memset(n, 0, sizeof *n);
	strcpy(n->name, name);
	return n;
}

/* Each interface by itself.  What kappara sends to 127.0.0.1 is counted on lo0 and never on the
 * network card, so one sum of all would hide which of them works. */
int status_netif(struct status *s, const char *text)
{
	char name[16], ip[16], mask[16];
	double in, out, bytes_in, bytes_out;
	int mtu;
	struct lines l = { .rest = text };
	s->nets = 0;
	while (next_line(&l)) {
		struct status_net *n;
		if (sscanf(l.line, "%15s %*[A-Z] %d %15s %15s", name, &mtu, ip, mask) == 4) {
			if (!(n = net_named(s, name))) continue;
			n->mtu = mtu;
			if (!strcmp(ip, "0.0.0.0")) continue;
			strcpy(n->ip, ip);
			strcpy(n->mask, mask);
		} else if (sscanf(l.line, "%15s %lf %lf %lf %lf", name, &in, &bytes_in, &out, &bytes_out) == 5) {
			if (!(n = net_named(s, name))) continue;
			n->packets_in  = in;
			n->packets_out = out;
			n->in  = bytes_in;
			n->out = bytes_out;
		}
	}
	address(text, "\ngateway:", s->gateway);
	address(text, "\ndns:", s->dns);
	return strstr(text, "NETMASK") != NULL;
}

/* A row for each connection, and under them what TCP and IP counted since kappara started. */
int status_tcp(struct status *s, const char *text)
{
	struct lines l = { .rest = text };
	s->ports = s->peers = s->more_peers = 0;
	s->segments_in = s->segments_out = s->segments_again = 0;
	while (next_line(&l)) {
		struct status_peer p = { 0 };
		if (!strncmp(l.line, "segments:", 9)) {
			s->segments_in    = count(l.line, " in=");
			s->segments_out   = count(l.line, " out=");
			s->segments_again = count(l.line, " again=");
		}
		if (sscanf(l.line, "%15[A-Z_0-9] %d %23s", p.state, &p.port, p.peer) != 3) continue;
		if (!strcmp(p.state, "LISTEN")) {
			if (s->ports < STATUS_PORTS) s->port[s->ports++] = p.port;
		} else if (strcmp(p.state, "CLOSED") && strcmp(p.state, "BOUND")) {
			p.round_ms = (int)number(l.line, "srtt=");
			p.window   = number(l.line, "cwnd=");
			p.waits    = number(l.line, "sbuf=");
			if (s->peers < STATUS_PEERS) s->peer[s->peers++] = p;
			else s->more_peers++;
		}
	}
	/* Once more, now that all ports are known: how many are connected to each. */
	memset(s->connected, 0, sizeof s->connected);
	l.rest = text;
	while (next_line(&l)) {
		char state[16];
		int port;
		if (sscanf(l.line, "%15[A-Z_0-9] %d", state, &port) != 2 || strcmp(state, "ESTABLISHED")) continue;
		for (int i = 0; i < s->ports; i++) s->connected[i] += s->port[i] == port;
	}
	s->bad_sum = count(text, " ip_badcsum=") + count(text, " tcp_badcsum=");
	s->damaged = count(text, " ip_runt=") + count(text, " ip_badver=")
	           + count(text, " ip_badihl=") + count(text, " ip_badlen=");
	return strstr(text, "LPORT") != NULL;
}

int status_slabinfo(struct status *s, const char *text)
{
	struct lines l = { .rest = text };
	s->slabs = 0;
	while (s->slabs < STATUS_SLABS && next_line(&l)) {
		struct status_slab b;
		if (sscanf(l.line, "%15s %ld %ld %*d %ld %*d %ld", b.name, &b.each, &b.used, &b.all,
		           &b.kb) == 5)
			s->slab[s->slabs++] = b;
	}
	return s->slabs > 0;
}

struct status_slab status_objects(const struct status *s, const char *name)
{
	struct status_slab sum = { .used = 0 };
	for (int i = 0; i < s->slabs; i++)
		if (!strncmp(s->slab[i].name, name, strlen(name))) {
			sum.used += s->slab[i].used;
			sum.all  += s->slab[i].all;
			sum.kb   += s->slab[i].kb;
		}
	return sum;
}

/* A line of numbers and names, "   1 loop          2 null          3 console": each goes into
 * the list while there is room.  Returns how many the list has then. */
static int add_drivers(struct status_driver *list, int n, int room, const char *l)
{
	struct status_driver d;
	int used;
	while (sscanf(l, "%d %15s%n", &d.number, d.name, &used) == 2) {
		if (n < room) list[n++] = d;
		l += used;
	}
	return n;
}

/* Where `what` begins in the n bytes at p, or NULL. */
static const char *find(const char *p, size_t n, const char *what)
{
	const size_t w = strlen(what);
	for (; n >= w; p++, n--)
		if (!memcmp(p, what, w)) return p;
	return NULL;
}

/* One open stream, as kappara writes it:
 *
 *   tty        refs= 3 dev=14,7  stack: strhead -> ldterm -> tty
 *   eth0_drv   refs= 1  stack: strhead -> eth0  [kernel]  [linked under ip_ctl]
 *
 * A stream can have any number of modules, so the line is read where it stands, at its whole
 * length.  The pieces that have no room in `x` are counted, and the last place stays for the
 * last piece, which is the driver. */
static int read_stream(struct status_stream *x, const char *l, size_t length)
{
	const char *end = l + length, *p = find(l, length, "stack: ");
	size_t n = 0;
	memset(x, 0, sizeof *x);
	x->count = 1;
	while (l < end && *l == ' ') l++;
	while (l + n < end && l[n] != ' ' && n < sizeof x->name - 1) n++;
	memcpy(x->name, l, n);
	if (!n || !p) return 0;
	p += 7;
	const char *remark = find(p, (size_t)(end - p), "  [");
	const char *last = remark ? remark : end;
	while (p < last) {
		const char *arrow = find(p, (size_t)(last - p), " -> ");
		const char *stop = arrow ? arrow : last;
		n = (size_t)(stop - p);
		while (n && (p[n - 1] == ' ' || p[n - 1] == '\r')) n--;
		if (n >= sizeof x->piece[0]) n = sizeof x->piece[0] - 1;
		if (x->pieces == STATUS_PIECES) x->left_out++;
		else x->pieces++;
		char *to = x->piece[x->pieces - 1];
		memset(to, 0, sizeof x->piece[0]);
		memcpy(to, p, n);
		p = arrow ? arrow + 4 : last;
	}
	if (!x->pieces) return 0;
	for (p = remark; p && (p = memchr(p, '[', (size_t)(end - p))) != NULL; ) {	/* what stands in brackets */
		p++;
		const char *close = memchr(p, ']', (size_t)(end - p));
		const size_t has = strlen(x->note);
		n = close ? (size_t)(close - p) : (size_t)(end - p);
		if (n == 6 && !memcmp(p, "kernel", 6)) {
			x->kernel = 1;
		} else if (n > 13 && !memcmp(p, "linked under ", 13)) {
			n = n - 13 < sizeof x->under ? n - 13 : sizeof x->under - 1;
			memcpy(x->under, p + 13, n);
			x->under[n] = 0;
		} else if (has + n + 3 < sizeof x->note) {
			if (has) strcat(x->note, ", ");
			strncat(x->note, p, n);
		}
		if (!close) break;
	}
	return 1;
}

/* Streams with the same pieces and the same remarks are one kind and are counted together. */
static void add_stream(struct status *s, const struct status_stream *x)
{
	s->open_streams++;
	for (int i = 0; i < s->streams; i++) {
		struct status_stream *o = &s->stream[i];
		if (o->pieces != x->pieces || o->left_out != x->left_out
		    || memcmp(o->piece, x->piece, sizeof x->piece) || o->kernel != x->kernel
		    || strcmp(o->note, x->note) || strcmp(o->under, x->under)) continue;
		o->count++;
		if (strcmp(o->name, x->name)) {		/* what do their names share? */
			size_t k = 0;
			while (o->name[k] && o->name[k] == x->name[k]) k++;
			while (k && (o->name[k - 1] == '-' || o->name[k - 1] == '_')) k--;
			o->name[k] = 0;
			if (k < 3) strcpy(o->name, o->piece[o->pieces > 1 ? 1 : 0]);
		}
		return;
	}
	if (s->streams < STATUS_STREAMS) s->stream[s->streams++] = *x;
	else s->more_streams++;
}

/* The driver of the open stream with this name: its last piece.  `open` is the list of the open
 * streams, which is read once more for it, so that no table of names can be too small. */
static int driver_of(const char *open, const char *name, char *driver)
{
	struct lines l = { .rest = open };
	struct status_stream x;
	while (next_line(&l)) {
		if (!l.rest || !read_stream(&x, l.whole, l.length) || strcmp(x.name, name)) continue;
		strcpy(driver, x.piece[x.pieces - 1]);
		return 1;
	}
	return 0;
}

/* Five lists: the modules and drivers that kappara knows by name, one a line; the drivers and
 * the disk drivers by number, a number and a name for each; what a read of a program goes
 * through before the modules; and the open streams.
 *
 * A stream that is linked under another names it.  The driver of that other one is a
 * multiplexor: the streams that end in it are above it, and the linked ones below.  Nothing
 * here knows a name: what is a head, a module, a driver or a multiplexor is what kappara
 * printed.
 *
 * The open streams come last, as many as there are.  A line that stops without its line end
 * was cut there: it and what would follow are missing, and `streams_cut` says so. */
int status_streams(struct status *s, const char *text)
{
	enum { NONE, MODULES, DRIVERS, DISKS, ENTRIES, OPEN } part = NONE;
	char shared[STATUS_STREAMS][16];
	const char *open = NULL;
	int  groups = 0;
	struct lines l = { .rest = text };
	s->modules = s->drivers = s->disk_drivers = s->entries = 0;
	s->open_streams = s->streams = s->streams_cut = s->more_streams = 0;
	while (next_line(&l)) {
		if (!strncmp(l.line, "registered modules", 18)) part = MODULES;
		else if (!strncmp(l.line, "drivers by number", 17)) part = DRIVERS;
		else if (!strncmp(l.line, "disk drivers by number", 22)) part = DISKS;
		else if (!strncmp(l.line, "a read and a write", 18)) part = ENTRIES;
		else if (!strncmp(l.line, "open streams", 12)) {
			part = OPEN;
			open = l.rest;
		} else if (part == MODULES) {
			if (s->modules < STATUS_MODULES && sscanf(l.line, "%15s", s->module[s->modules]) == 1)
				s->modules++;
		} else if (part == DRIVERS) {
			s->drivers = add_drivers(s->driver, s->drivers, STATUS_DRIVERS, l.line);
		} else if (part == DISKS) {
			s->disk_drivers = add_drivers(s->disk_driver, s->disk_drivers, STATUS_DISK_DRIVERS,
			                              l.line);
		} else if (part == ENTRIES) {
			if (s->entries < STATUS_ENTRIES && read_layer(&s->entry[s->entries], l.line))
				s->entries++;
		} else if (part == OPEN) {
			struct status_stream x;
			if (!l.rest) {
				s->streams_cut = 1;
				break;
			}
			if (read_stream(&x, l.whole, l.length)) add_stream(s, &x);
		}
	}
	for (int i = 0; i < s->streams; i++) {		/* the kinds that are linked under a stream */
		struct status_stream *k = &s->stream[i];
		char mux[16];
		int g = 0;
		if (!k->under[0] || !driver_of(open, k->under, mux)) continue;
		while (g < groups && strcmp(shared[g], mux)) g++;
		if (g == groups) strcpy(shared[groups++], mux);
		k->group = g + 1;
		k->below = 1;
	}
	for (int i = 0; i < s->streams; i++) {		/* and those that end in such a driver */
		struct status_stream *k = &s->stream[i];
		for (int g = 0; g < groups && !k->below; g++)
			if (!strcmp(k->piece[k->pieces - 1], shared[g])) k->group = g + 1;
	}
	return part == OPEN;
}

const char *status_multiplexor(const struct status *s, int group, int *linked)
{
	const char *name = NULL;
	*linked = 0;
	for (int i = 0; i < s->streams; i++) {
		const struct status_stream *k = &s->stream[i];
		if (k->group != group) continue;
		if (k->below) *linked += k->count;
		else name = k->piece[k->pieces - 1];
	}
	return name;
}

int status_arp(struct status *s, const char *text)
{
	struct lines l = { .rest = text };
	s->neighbours = 0;
	while (s->neighbours < STATUS_NEIGHBOURS && next_line(&l)) {
		struct status_neighbour n;
		if (sscanf(l.line, "%15s %17s %7s %d", n.ip, n.mac, n.net, &n.age) == 4)
			s->neighbour[s->neighbours++] = n;
	}
	return strstr(text, "\nIP ") != NULL;
}

double status_share(double before, double now, double took)
{
	const double share = took > 0 ? (now - before) / took : 0;
	return share < 0 ? 0 : share > 1 ? 1 : share;
}

double status_rate(double before, double now, double took)
{
	return took > 0 && now > before ? (now - before) / took : 0;
}

void status_changed(struct status_change *c, const struct status *before, const struct status *now,
                    double took)
{
	double own = 0, handlers = 0;		/* of the kernel's threads, and of the interrupts */
	memset(c, 0, sizeof *c);
	for (int i = 0; i < now->cores; i++) {
		c->share[i] = status_share(i < before->cores ? before->busy[i] : 0, now->busy[i], took);
		c->busy    += c->share[i] / now->cores;
	}
	/* A thread that was not there at the look before did all of its work since. */
	for (int i = 0; i < now->threads; i++) {
		const struct status_thread *t = &now->thread[i];
		double was = 0;
		for (int k = 0; k < before->threads; k++)
			if (before->thread[k].tid == t->tid) was = before->thread[k].seconds;
		c->thread[i] = status_share(was, t->seconds, took);
		if (t->kernel && !t->idle) own += c->thread[i] / now->cores;
	}
	for (int i = 0; i < now->intrs; i++) {
		const struct status_intr *b = &before->intr[i], *n = &now->intr[i];
		if (i >= before->intrs || strcmp(b->name, n->name)) break;	/* never: kappara has them all always */
		for (int k = 0; k < now->cores; k++) c->came[i][k] = status_rate(b->came[k], n->came[k], took);
		c->intr[i] = status_share(b->seconds, n->seconds, took);
		handlers  += c->intr[i] / now->cores;
	}
	/* kappara counts the interrupts in microseconds, and the rest in hundredths of a second: that can be
	 * less than theirs, and then theirs is right. */
	c->in_intr = handlers < 1 ? handlers : 1;
	if (c->busy < c->in_intr) c->busy = c->in_intr;
	/* What was not the kernel's was a program's: one that ended meanwhile is in no list any more. */
	const double all = status_share(before->kernel, now->kernel, took * now->cores);
	double kernel = all < c->busy ? all : c->busy;
	if (kernel < c->in_intr) kernel = c->in_intr;
	c->kernel     = own < kernel - c->in_intr ? own : kernel - c->in_intr;
	c->in_calls   = kernel - c->in_intr - c->kernel;
	c->programs   = c->busy - kernel;
	c->switches   = status_rate(before->switches, now->switches, took);
	c->calls      = status_rate(before->calls, now->calls, took);
	c->interrupts = status_rate(before->interrupts, now->interrupts, took);
	for (int i = 0; i < now->nets; i++) {
		const struct status_net *n = &now->net[i];
		for (int k = 0; k < before->nets; k++) {
			const struct status_net *b = &before->net[k];
			if (strcmp(b->name, n->name)) continue;
			c->in[i]          = status_rate(b->in, n->in, took);
			c->out[i]         = status_rate(b->out, n->out, took);
			c->packets_in[i]  = status_rate(b->packets_in, n->packets_in, took);
			c->packets_out[i] = status_rate(b->packets_out, n->packets_out, took);
		}
	}
	for (int i = 0; i < now->disks; i++) {
		const struct status_disk *d = &now->disk[i];
		for (int k = 0; k < before->disks; k++) {
			const struct status_disk *b = &before->disk[k];
			if (strcmp(b->device, d->device)) continue;
			c->read[i]    = status_rate(b->read, d->read, took);
			c->written[i] = status_rate(b->written, d->written, took);
		}
	}
}

const char *status_service(int port, const char **program)
{
	switch (port) {
	case 21:   *program = "ftpd";    return "FTP, copies files";
	case 23:   *program = "telnetd"; return "Telnet, a shell";
	case 8080: *program = "modeld";  return "The language model";
	}
	*program = "";
	return port >= 30000 && port < 30008 ? "FTP, a copy" : "A program";
}
