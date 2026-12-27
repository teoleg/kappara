/*
 * ios/app/status.c -- what kappara's files in /proc say, as numbers for the dashboard
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "status.h"

static const char *next_line(const char *p)
{
	p = strchr(p, '\n');
	return p && p[1] ? p + 1 : NULL;
}

int status_ps(struct status *s, const char *text)
{
	s->threads = 0;
	for (const char *l = text; l && s->threads < STATUS_THREADS; l = next_line(l)) {
		struct status_thread t = { 0 };
		char pri[8], class[8], time[16];
		if (sscanf(l, "%d %7s %7s %7s %15s %31[^\n]", &t.tid, t.state, pri, class, time,
		           t.name) != 6) continue;
		t.kernel  = !strcmp(class, "SYS");
		t.idle    = !strcmp(pri, "-");
		t.seconds = atof(time);
		s->thread[s->threads++] = t;
	}
	return s->threads > 0;
}

int status_cpuload(struct status *s, const char *text)
{
	s->cores = 0;
	for (const char *l = text; l && s->cores < STATUS_CORES; l = next_line(l)) {
		int id, waiting;
		char state[8];
		double busy;
		if (sscanf(l, "%d %7s %d %lf", &id, state, &waiting, &busy) == 4)
			s->busy[s->cores++] = busy;
	}
	return s->cores > 0;
}

static long number(const char *text, const char *name)
{
	const char *p = strstr(text, name);
	return p ? atol(p + strlen(name)) : 0;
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
	a->model     = number(text, "\nby the model:");
	a->manual    = number(text, "\nfrom the manual:");
	a->taught    = number(text, "\ntaught:");
	a->live      = number(text, "\nfrom /proc:");
	a->unknown   = number(text, "\nnot known:");
	a->asked     = number(text, "\nmodel asked:");
	a->whole     = number(text, "\nhit, whole answer:");
	a->cut       = number(text, "\nhit, then cut:");
	a->declined  = number(text, "\nmiss, notes lack it:");
	a->no_idea   = number(text, "\nmiss, does not know:");
	a->stopped   = number(text, "\nmiss, sentence stopped:");
	a->not_asked = number(text, "\nmodel not asked:");
	a->alone     = number(text, "\nmodel alone:");
	return strstr(text, "\nquestions:") != NULL;
}

int status_mounts(struct status *s, const char *text)
{
	s->home_kb = s->home_free_kb = 0;
	for (const char *l = text; l; l = next_line(l)) {
		char where[32];
		long all, unused;
		if (sscanf(l, "%*s on %31s type %*s %ld KB, %ld KB free", where, &all, &unused) == 3
		 && !strcmp(where, "/home")) {
			s->home_kb      = all;
			s->home_free_kb = unused;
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
	s->nets = 0;
	for (const char *l = text; l; l = next_line(l)) {
		struct status_net *n;
		if (sscanf(l, "%15s %*[A-Z] %*d %15s %15s", name, ip, mask) == 3) {
			if (!(n = net_named(s, name)) || !strcmp(ip, "0.0.0.0")) continue;
			strcpy(n->ip, ip);
			strcpy(n->mask, mask);
		} else if (sscanf(l, "%15s %lf %lf %lf %lf", name, &in, &bytes_in, &out, &bytes_out) == 5) {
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

int status_tcp(struct status *s, const char *text)
{
	s->ports = s->peers = 0;
	for (const char *l = text; l; l = next_line(l)) {
		struct status_peer p;
		if (sscanf(l, "%15[A-Z_0-9] %d %23s", p.state, &p.port, p.peer) != 3) continue;
		if (!strcmp(p.state, "LISTEN")) {
			if (s->ports < STATUS_PORTS) s->port[s->ports++] = p.port;
		} else if (strcmp(p.state, "CLOSED") && strcmp(p.state, "BOUND")) {
			if (s->peers < STATUS_PEERS) s->peer[s->peers++] = p;
		}
	}
	return strstr(text, "LPORT") != NULL;
}

int status_slabinfo(struct status *s, const char *text)
{
	s->slabs = 0;
	for (const char *l = text; l && s->slabs < STATUS_SLABS; l = next_line(l)) {
		struct status_slab b;
		if (sscanf(l, "%15s %*d %ld %*d %ld %*d %ld", b.name, &b.used, &b.all, &b.kb) == 4)
			s->slab[s->slabs++] = b;
	}
	return s->slabs > 0;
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
