/*
 * ios/app/status.c -- what kappara's files in /proc say, as numbers for the dashboard
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "status.h"

/* The lines of a text, one after the other, each as a text of its own: sscanf would read on
 * into the next line.  Explaining text, which kappara begins with "#", is left out. */
struct lines {
	const char *rest;
	char line[256];
};

static int next_line(struct lines *l)
{
	while (l->rest && *l->rest) {
		const char *start = l->rest, *end = strchr(start, '\n');
		size_t n = end ? (size_t)(end - start) : strlen(start);
		l->rest = end ? end + 1 : NULL;
		if (*start == '#') continue;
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
	s->threads = 0;
	while (s->threads < STATUS_THREADS && next_line(&l)) {
		struct status_thread t = { 0 };
		char pri[8], class[8], time[16];
		if (sscanf(l.line, "%d %7s %7s %7s %15s %31[^\n]", &t.tid, t.state, pri, class, time,
		           t.name) != 6) continue;
		t.kernel   = !strcmp(class, "SYS");
		t.idle     = !strcmp(pri, "-");
		t.priority = atoi(pri);
		t.seconds  = atof(time);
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


/* Under the table kappara counts since it started: how often a core went from one thread to
 * another, the system calls, the interrupts.  And the load average, as BSD has it. */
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
	s->switches   = count(text, "\nthread switches:");
	s->calls      = count(text, "\nsystem calls:");
	s->interrupts = count(text, "\ninterrupts:");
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
	a->taught    = number(text, "\ntaught:");
	a->live      = number(text, "\nfrom /proc:");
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
	s->ports = s->peers = 0;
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
		}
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

/* One open stream, as kappara writes it:
 *
 *   tty        refs= 3 dev=14,7  stack: strhead -> ldterm -> tty
 *   eth0_drv   refs= 1  stack: strhead -> eth0  [linked under ip_ctl]
 *
 * Streams with the same name, modules and remark are counted together. */
static void add_stream(struct status *s, const char *l)
{
	struct status_stream x = { .count = 1 };
	const char *end = l + strlen(l), *stack = strstr(l, "stack: ");
	if (sscanf(l, "%15s", x.name) != 1 || !stack) return;
	stack += 7;
	const char *remark = strstr(stack, "  [");
	size_t n = (size_t)((remark ? remark : end) - stack);
	if (n >= sizeof x.chain) n = sizeof x.chain - 1;
	memcpy(x.chain, stack, n);
	while (n && (x.chain[n - 1] == ' ' || x.chain[n - 1] == '\r')) x.chain[--n] = 0;
	n = 0;
	for (const char *p = remark; p && p < end; p++) {	/* what stands in brackets */
		if (*p != '[') continue;
		if (n && n + 2 < sizeof x.note) {
			x.note[n++] = ',';
			x.note[n++] = ' ';
		}
		for (p++; p < end && *p != ']' && n + 1 < sizeof x.note; p++) x.note[n++] = *p;
	}
	s->open_streams++;
	for (int i = 0; i < s->streams; i++) {
		struct status_stream *o = &s->stream[i];
		if (strcmp(o->name, x.name) || strcmp(o->chain, x.chain) || strcmp(o->note, x.note))
			continue;
		o->count++;
		return;
	}
	if (s->streams < STATUS_STREAMS) s->stream[s->streams++] = x;
}

/* Four lists: the modules and drivers that kappara knows by name, one a line; the drivers and
 * the disk drivers by number, a number and a name for each; and the open streams. */
int status_streams(struct status *s, const char *text)
{
	enum { NONE, MODULES, DRIVERS, DISKS, OPEN } part = NONE;
	struct lines l = { .rest = text };
	s->modules = s->drivers = s->disk_drivers = s->open_streams = s->streams = 0;
	while (next_line(&l)) {
		if (!strncmp(l.line, "registered modules", 18)) part = MODULES;
		else if (!strncmp(l.line, "drivers by number", 17)) part = DRIVERS;
		else if (!strncmp(l.line, "disk drivers by number", 22)) part = DISKS;
		else if (!strncmp(l.line, "open streams", 12)) part = OPEN;
		else if (part == MODULES) {
			if (s->modules < STATUS_MODULES && sscanf(l.line, "%15s", s->module[s->modules]) == 1)
				s->modules++;
		} else if (part == DRIVERS) {
			s->drivers = add_drivers(s->driver, s->drivers, STATUS_DRIVERS, l.line);
		} else if (part == DISKS) {
			s->disk_drivers = add_drivers(s->disk_driver, s->disk_drivers, STATUS_DISK_DRIVERS,
			                              l.line);
		} else if (part == OPEN) add_stream(s, l.line);
	}
	return part == OPEN;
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
	double kernel = 0;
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
		if (t->kernel && !t->idle) kernel += c->thread[i] / now->cores;
	}
	/* Programs did the rest: one that ended meanwhile is in no list any more. */
	c->kernel     = kernel < c->busy ? kernel : c->busy;
	c->programs   = c->busy - c->kernel;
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
