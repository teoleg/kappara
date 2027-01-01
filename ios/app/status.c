/*
 * ios/app/status.c -- what kappara's files in /proc say, as numbers for the dashboard
 */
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

/* A part for each kind of file: how many there are and in which directories, then a line for each
 * layer with its two functions, and for the disk a line with its size. */
int status_layers(struct status_layers *l, const char *text)
{
	struct lines lines = { .rest = text };
	struct status_kind k = { 0 };
	memset(l, 0, sizeof *l);
	while (next_line(&lines)) {
		struct status_layer is = { 0 };
		const char *p = lines.line;
		long files;
		int in = 0;
		sscanf(p, "%ld %*s in%n", &files, &in);
		if (in) {				/* "9 files in /home /etc" */
			keep_kind(l, &k);
			memset(&k, 0, sizeof k);
			k.files = files;
			for (p += in; *(p += strspn(p, " ")); p += strcspn(p, " ")) {
				if (k.places < 2) sscanf(p, "%23s", k.place[k.places]);
				k.places++;
			}
		} else if (k.layers < LAYERS_DEEP && sscanf(p, "%15s", is.name) == 1) {
			if (sscanf(p, "%*s %ld KB", &is.kb) != 1)
				sscanf(p, "%*s %31s %31s", is.reads, is.writes);
			if (!strcmp(is.reads, "-"))  is.reads[0]  = 0;
			if (!strcmp(is.writes, "-")) is.writes[0] = 0;
			k.layer[k.layers++] = is;
		}
	}
	keep_kind(l, &k);
	return l->kinds > 0;
}

/* The number of this kind of block, or BUF_KINDS. */
static int kind_named(const struct status_buf *b, const char *name)
{
	for (int k = 0; k < b->kinds; k++)
		if (!strcmp(b->kind[k].name, name)) return k;
	return BUF_KINDS;
}

/* The end of a line with a block: behind its kind, from `at` on, stands the file that has it. */
static void take_file(struct status_block *k, const struct status_buf *b, const struct lines *l, size_t at)
{
	const size_t most = sizeof k->file - 1;
	if (at > l->length) at = l->length;
	if (l->length - at > most) at = l->length - most;
	while ((l->whole[at] & 0xc0) == 0x80) at++;	/* not in the middle of a letter */
	memcpy(k->file, l->whole + at, l->length - at);
	k->of = kind_named(b, k->kind);
}

/* Three parts: what was counted since the start, how many buffers have a block of each kind, and the buffers. */
int status_buf(struct status_buf *b, const char *text)
{
	struct lines l = { .rest = text };
	int part = 0;
	memset(b, 0, sizeof *b);
	b->lread  = count(text, "LREAD ");
	b->bread  = count(text, "BREAD ");
	b->bwrite = count(text, "BWRITE ");
	while (next_line(&l)) {
		struct status_block k = { 0 };
		int n = 0;
		if (!strncmp(l.line, "KIND ", 5)) part = 1;
		else if (!strncmp(l.line, "BUF ", 4)) part = 2;
		else if (part == 1 && b->kinds < BUF_KINDS
		      && sscanf(l.line, "%15s %d", b->kind[b->kinds].name, &b->kind[b->kinds].buffers) == 2)
			b->kinds++;
		else if (part == 2 && b->buffers < BUF_BLOCKS
		      && sscanf(l.line, "%*d %15s %lf %lf %15s %n", k.disk, &k.block, &k.uses, k.kind, &n) == 4) {
			take_file(&k, b, &l, (size_t)n);
			b->block[b->buffers++] = k;
		}
	}
	return b->kinds > 0 && b->buffers > 0;
}

int status_used(const struct status_buf *before, const struct status_buf *now, int buffer)
{
	const struct status_block *a = &before->block[buffer], *b = &now->block[buffer];
	return a->uses != b->uses || a->block != b->block || strcmp(a->disk, b->disk);
}

int status_part(const struct status_map *m, long block) { return (int)(block * m->parts / m->blocks); }

/* Three lists: the disks, what each of their blocks is for, and whose those of files and directories are.  The
 * second one has every block once, in order.  The third one says more about some of them, so that is put over what
 * the second one said: a directory is a file there. */
int status_extents(struct status_extents *e, const struct status_buf *b, const char *text)
{
	unsigned char *kind[STATUS_DISKS] = { NULL };	/* of each block */
	long next[STATUS_DISKS] = { 0 };
	struct lines l = { .rest = text };
	int list = 0, right = 1;
	memset(e, 0, sizeof *e);
	while (next_line(&l)) {
		char disk[16], of[16];
		long at, many;
		int i = 0;
		if (!strncmp(l.line, "DISK ", 5)) {
			list++;
		} else if (list == 1 && e->disks < STATUS_DISKS) {
			struct status_map *m = &e->map[e->disks];
			if (sscanf(l.line, "%15s %ld %23[^\n]", m->disk, &m->blocks, m->driver) != 3 || m->blocks < 1)
				continue;
			if (!(kind[e->disks] = calloc((size_t)m->blocks, 1))) break;
			m->parts = m->blocks < MAP_PARTS ? (int)m->blocks : MAP_PARTS;
			e->disks++;
		} else if (list > 1 && sscanf(l.line, "%15s %ld %ld %15s", disk, &at, &many, of) == 4) {
			while (i < e->disks && strcmp(e->map[i].disk, disk)) i++;
			if (i == e->disks) continue;		/* there was no room for this disk */
			right &= at >= 0 && many > 0 && many <= e->map[i].blocks - at && (list > 2 || at == next[i]);
			if (!right) break;
			memset(kind[i] + at, kind_named(b, of), (size_t)many);
			if (list == 2) next[i] = at + many;
		}
	}
	for (int i = 0; i < e->disks; i++) {
		struct status_map *m = &e->map[i];
		right &= next[i] == m->blocks;
		for (long k = 0; k < m->blocks; k++) m->of[status_part(m, k)][kind[i][k]]++;
		free(kind[i]);
	}
	return right && e->disks > 0;
}

/* One step: when, what, who, the buffer, the block, and how long it took.  A name can have a blank in it, so it ends
 * where the rest of the line is what comes behind a name. */
static int take_step(struct status_step *s, const struct status_buf *b, const struct lines *l)
{
	static const char *const does[] = { [STEP_FOUND] = "found", [STEP_READ] = "read", [STEP_WRITE] = "write" };
	struct status_block *k = &s->block;
	char word[8], took[16];
	int at = 0, n = 0, what = 0;
	if (sscanf(l->line, "%lf %7s %n", &s->when, word, &at) != 2) return 0;
	while (what < 3 && strcmp(word, does[what])) what++;
	const char *name = l->line + at, *end = name;
	while ((end = strchr(end, ' ')) && sscanf(end, "%d %d %15s %lf %15s %15s %n", &s->tid, &s->buffer, k->disk,
	                                          &k->block, took, k->kind, &n) != 6)
		end++;
	if (what == 3 || !end) return 0;
	s->does = what;
	s->took = atof(took);				/* "-": no driver was called */
	snprintf(s->who, sizeof s->who, "%.*s", (int)(end - name), name);
	k->uses = 1;
	take_file(k, b, l, (size_t)(end - l->line + n));
	return 1;
}

/* When it began, what was in the buffers then, and the steps since. */
int status_bio(struct status_bio *r, const struct status_buf *b, const char *text)
{
	struct lines l = { .rest = text };
	int list = 0, right = 1;
	memset(r, 0, sizeof *r);
	while (next_line(&l)) {
		struct status_block k = { 0 };
		struct status_step s = { 0 };
		char word[8] = "";
		int n = 0;
		sscanf(l.line, "%7s", word);
		if (!strcmp(word, "record,")) sscanf(l.line, "%*s begun %lf", &r->lasts);
		else if (!strcmp(word, "BUF")) list = 1;
		else if (!strcmp(word, "US")) list = 2;
		else if (list == 1 && r->buffers < BUF_BLOCKS
		      && sscanf(l.line, "%*d %15s %lf %15s %n", k.disk, &k.block, k.kind, &n) == 3) {
			k.uses = strcmp(k.disk, "-") != 0;	/* this buffer was still empty */
			take_file(&k, b, &l, (size_t)n);
			r->held[r->buffers++] = k;
		} else if (list == 2 && word[0] && r->steps < STATUS_STEPS) {
			right &= take_step(&s, b, &l) && s.buffer >= 0 && s.buffer < r->buffers;
			r->step[r->steps++] = s;
		}
	}
	return right && r->buffers > 0;
}

void status_after(struct status_buf *b, const struct status_bio *r, int steps)
{
	b->buffers = r->buffers;
	memcpy(b->block, r->held, sizeof b->block);
	for (int i = 0; i < steps; i++) b->block[r->step[i].buffer] = r->step[i].block;
	for (int k = 0; k < b->kinds; k++) b->kind[k].buffers = 0;
	for (int i = 0; i < b->buffers; i++)
		if (b->block[i].of < b->kinds) b->kind[b->block[i].of].buffers++;
}

const struct status_layer *status_above(const struct status_layers *l, const char *disk, int far)
{
	for (int i = 0; i < l->kinds; i++) {
		const struct status_kind *k = &l->kind[i];
		const struct status_layer *last = &k->layer[k->layers - 1];
		if (last->kb && far < k->layers && !strcmp(last->name, disk)) return last - far;
	}
	return NULL;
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
 *   eth0_drv   refs= 1  stack: strhead -> eth0  [linked under ip_ctl]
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
		if (n > 13 && !memcmp(p, "linked under ", 13)) {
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
		    || memcmp(o->piece, x->piece, sizeof x->piece)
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

/* Four lists: the modules and drivers that kappara knows by name, one a line; the drivers and
 * the disk drivers by number, a number and a name for each; and the open streams.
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
	enum { NONE, MODULES, DRIVERS, DISKS, OPEN } part = NONE;
	char shared[STATUS_STREAMS][16];
	const char *open = NULL;
	int  groups = 0;
	struct lines l = { .rest = text };
	s->modules = s->drivers = s->disk_drivers = 0;
	s->open_streams = s->streams = s->streams_cut = s->more_streams = 0;
	while (next_line(&l)) {
		if (!strncmp(l.line, "registered modules", 18)) part = MODULES;
		else if (!strncmp(l.line, "drivers by number", 17)) part = DRIVERS;
		else if (!strncmp(l.line, "disk drivers by number", 22)) part = DISKS;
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
