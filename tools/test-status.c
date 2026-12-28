/*
 * tools/test-status.c -- does the app's dashboard understand kappara?  (`make check-status`)
 *
 * Starts kappara in the emulator, asks it as the app does, reads the answers with
 * ios/app/status.c, switches it off and on again, and asks once more.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../ios/app/status.h"
#include "../ios/emu/emu.h"

static void output(uint8_t c) { (void)c; }

static int ask(struct status *s, const char *file, int (*parse)(struct status *, const char *))
{
	char *text = monitor_ask(file);
	int ok = text && parse(s, text);
	free(text);
	return ok;
}

static int ask_all(struct status *s)
{
	return ask(s, "ps", status_ps) && ask(s, "cpuload", status_cpuload)
	    && ask(s, "meminfo", status_meminfo) && ask(s, "mounts", status_mounts)
	    && ask(s, "netif", status_netif) && ask(s, "tcp", status_tcp)
	    && ask(s, "slabinfo", status_slabinfo) && ask(s, "tellme", status_tellme)
	    && ask(s, "streams", status_streams) && ask(s, "arp", status_arp);
}

static void *run(void *unused) { machine_run(); return unused; }

#define CHECK(x) do { if (!(x)) { printf("check-status: no: %s\n", #x); exit(1); } } while (0)

/* The interface with this name. */
static const struct status_net *net(const struct status *s, const char *name)
{
	for (int i = 0; i < s->nets; i++)
		if (!strcmp(s->net[i].name, name)) return &s->net[i];
	printf("check-status: no interface %s\n", name);
	exit(1);
}

/* The file system that is mounted there. */
static const struct status_disk *disk(const struct status *s, const char *where)
{
	for (int i = 0; i < s->disks; i++)
		if (!strcmp(s->disk[i].where, where)) return &s->disk[i];
	printf("check-status: nothing is mounted on %s\n", where);
	exit(1);
}

/* The open streams with this name. */
static const struct status_stream *stream(const struct status *s, const char *name)
{
	for (int i = 0; i < s->streams; i++)
		if (!strcmp(s->stream[i].name, name)) return &s->stream[i];
	printf("check-status: no open stream %s\n", name);
	exit(1);
}

int main(int argc, char **argv)
{
	const struct machine_parts parts = { .cpus = 4, .megabytes = 256, .kernel = argv[1],
	                                     .net = 1 };
	if (argc != 2) return 1;
	serial_output = output;
	CHECK(!monitor_ask("ps"));		/* there is nobody yet */
	for (int time = 0; time < 2; time++) {
		struct status s = { 0 }, later;
		int shells = 0, monitors = 0, open = 0;
		pthread_t cpu;
		CHECK(!machine_new(&parts));
		pthread_create(&cpu, NULL, run, NULL);
		for (int i = 0; i < 100 && !(ask_all(&s) && s.cores == 4 && s.threads > 12
		                                && s.ports == 2 && s.dns[0]); i++)
			usleep(100000);
		/* A shell that sleeps has the priority of a program, 30, and a thread of the kernel
		 * has 60; one that stands for a core with nothing to do has none. */
		for (int i = 0; i < s.threads; i++) {
			const struct status_thread *t = &s.thread[i];
			shells   += !strncmp(t->name, "user-init-", 10) && !t->kernel && t->priority == 30;
			monitors += !strcmp(t->name, "monitor") && t->kernel && t->priority == 60;
			CHECK(!t->idle || !t->priority);
		}
		CHECK(s.cores == 4);
		CHECK(shells == 8 && monitors == 1);
		/* The thread that answers here is what the first core runs at that moment. */
		CHECK(!strcmp(s.runs[0], "monitor") && s.runs[1][0] && s.runs[2][0] && s.runs[3][0]);
		CHECK(s.switches > 10 && s.calls > 10 && s.interrupts > 10);
		CHECK(s.loadavg[0] >= 0 && s.loadavg[0] < 64 && s.loadavg[2] <= s.loadavg[0] + 0.01);
		CHECK(s.ram_kb == 256 * 1024 && s.ram_free_kb > 0 && s.ram_free_kb < s.ram_kb);
		CHECK(s.home_kb >= 256 && s.home_free_kb > 0 && s.home_free_kb < s.home_kb);
		/* The programs were written to the disk of /usr/bin when kappara started. */
		const struct status_disk *bin = disk(&s, "/usr/bin"), *home = disk(&s, "/home");
		CHECK(s.disks == 2 && !strcmp(bin->type, "kfs") && !strncmp(bin->device, "ramdisk", 7));
		CHECK(bin->kb > bin->free_kb && bin->free_kb > 0 && bin->written > 10);
		CHECK(home->kb == s.home_kb && home->free_kb == s.home_free_kb && home->written >= 1);
		CHECK(strcmp(home->device, bin->device) && home->read >= 0);
		CHECK(s.pages_free * 4 == s.ram_free_kb && s.objects > 100 && s.objects_kb > 10);
		const struct status_net *eth = net(&s, "eth0"), *lo = net(&s, "lo0");
		CHECK(s.nets == 2);
		CHECK(!strcmp(eth->ip, "10.0.2.15") && !strcmp(eth->mask, "255.255.255.0"));
		CHECK(!strcmp(lo->ip, "127.0.0.1") && !strcmp(lo->mask, "255.0.0.0"));
		CHECK(!strcmp(s.gateway, "10.0.2.2") && !strcmp(s.dns, "10.0.2.3"));
		CHECK(eth->packets_in >= 2 && eth->in > 400 && eth->packets_out >= 2 && eth->out > 400);
		CHECK(eth->mtu == 1500 && lo->mtu >= 1500);
		CHECK(s.ports == 2 && s.port[0] + s.port[1] == 21 + 23 && !s.peers);
		long objects = 0;
		for (int i = 0; i < s.slabs; i++) {
			CHECK(s.slab[i].used <= s.slab[i].all && s.slab[i].each >= 16);
			CHECK(strcmp(s.slab[i].name, "size-64") || s.slab[i].each == 64);
			if (!strncmp(s.slab[i].name, "size-", 5)) objects += s.slab[i].used;
		}
		CHECK(s.slabs == 11 && objects > s.objects * 9 / 10 && objects < s.objects * 11 / 10);
		/* What kappara has of STREAMS, and the streams that are open: a terminal for each of
		 * the eight shells, and the network card under IP. */
		for (int i = 0; i < s.streams; i++) open += s.stream[i].count;
		printf("check-status: %d modules, %d drivers, %d disk drivers, %d open streams of %d kinds\n",
		       s.modules, s.drivers, s.disk_drivers, s.open_streams, s.streams);
		CHECK(s.modules >= 10 && s.drivers >= 20 && s.disk_drivers >= 1);
		int ldterm = 0, clone = 0, tty_driver = 0, ramdisk = 0;
		for (int i = 0; i < s.modules; i++) ldterm += !strcmp(s.module[i], "ldterm");
		for (int i = 0; i < s.drivers; i++) {
			clone      += s.driver[i].number == 30 && !strcmp(s.driver[i].name, "clone");
			tty_driver += s.driver[i].number == 14 && !strcmp(s.driver[i].name, "tty");
		}
		for (int i = 0; i < s.disk_drivers; i++) ramdisk += !strcmp(s.disk_driver[i].name, "ramdisk");
		CHECK(ldterm == 1 && clone == 1 && tty_driver == 1 && ramdisk == 1);
		CHECK(s.open_streams >= 12 && open == s.open_streams);
		const struct status_stream *tty = stream(&s, "tty"), *card = stream(&s, "eth0_drv");
		CHECK(tty->count == 8 && !strcmp(tty->chain, "strhead -> ldterm -> tty") && !tty->note[0]);
		CHECK(card->count == 1 && !strcmp(card->chain, "strhead -> eth0"));
		CHECK(!strcmp(card->note, "linked under ip_ctl"));
		/* kappara asked who the router is when it got its address, and ARP keeps the answer. */
		CHECK(s.neighbours >= 1 && !strcmp(s.neighbour[0].ip, "10.0.2.2"));
		CHECK(strlen(s.neighbour[0].mac) == 17 && !strcmp(s.neighbour[0].net, "eth0"));
		CHECK(s.neighbour[0].age >= 0 && s.neighbour[0].age < 60);
		char *none = monitor_ask("nothing");
		CHECK(none && !*none);
		free(none);

		/* A share is never more than all of the time, nor less than nothing. */
		CHECK(status_share(1.00, 2.02, 1.0) == 1 && status_share(2.00, 1.00, 1.0) == 0);
		CHECK(status_share(1.00, 1.25, 1.0) == 0.25 && status_share(0, 0.5, 0) == 0);

		/* Something to do: a program that enters the kernel 100,000 times. */
		CHECK(ask_all(&s));
		serial_input((const uint8_t *)"\rspawn\r", 7);
		sleep(1);
		CHECK(ask_all(&later));
		double busy = 0;
		for (int i = 0; i < 4; i++) {
			CHECK(later.busy[i] >= s.busy[i]);
			busy += later.busy[i] - s.busy[i];
		}
		printf("check-status: %d threads, %ld KB free, %.2f s of work in 1 s\n",
		       later.threads, later.ram_free_kb, busy);
		CHECK(busy > 0.02 && busy < 4 * 1.2);
		/* What happened in that second: the program made its 100,000 system calls, the
		 * clock interrupted, and the work was done by programs and by the kernel's threads. */
		struct status_change c;
		status_changed(&c, &s, &later, 1.0);
		printf("check-status: in that second %.0f system calls, %.0f thread switches, %.0f interrupts;"
		       " %.1f%% busy, of that programs %.1f%% and the kernel's threads %.1f%%\n",
		       c.calls, c.switches, c.interrupts, 100 * c.busy, 100 * c.programs, 100 * c.kernel);
		CHECK(c.calls >= 100000 && c.switches > 0 && c.interrupts >= 50);
		CHECK(c.busy > 0.005 && c.busy <= 1 && c.programs >= 0 && c.kernel >= 0);
		CHECK(c.programs + c.kernel > c.busy - 1e-9 && c.programs + c.kernel < c.busy + 1e-9);
		for (int i = 0; i < later.threads; i++) CHECK(c.thread[i] >= 0 && c.thread[i] <= 1);
		CHECK(status_rate(10, 30, 2) == 10 && status_rate(30, 10, 2) == 0 && status_rate(1, 2, 0) == 0);
		/* tellme says what became of a question, and /proc/tellme counts it.  There is no
		 * language model here, so both are counted as answered without one. */
		CHECK(!later.answers.questions && !later.answers.alone);
		if (!time) {
			static const char ask2[] = "tellme how do i delete a folder\rtellme why is the sky blue\r";
			serial_input((const uint8_t *)ask2, sizeof ask2 - 1);
			for (int i = 0; i < 300 && !(ask_all(&later) && later.answers.questions == 2); i++)
				usleep(100000);
			const struct status_answers a = later.answers;
			printf("check-status: %ld questions, %ld without a model\n",
			       a.questions, a.without);
			CHECK(a.questions == 2 && a.without == 2);
			CHECK(!a.model && !a.learned && !a.taught && !a.live && !a.alone);
		}
		/* What kappara sends to itself is counted on lo0, each packet once out and once in.
		 * A sum of the network cards alone stood still while load ran. */
		CHECK(ask_all(&s));
		const double before = net(&s, "lo0")->packets_out;
		serial_input((const uint8_t *)"tcpconnect 127.0.0.1 23\r", 24);
		/* Until both ends are there and the first is established.  Asked a moment too early,
		 * kappara shows one end alone, or one that still waits for the other's answer. */
		for (int i = 0; i < 30 && !(ask_all(&later) && later.peers == 2
		                            && !strcmp(later.peer[0].state, "ESTABLISHED")); i++)
			usleep(100000);
		CHECK(later.peers == 2 && !strcmp(later.peer[0].state, "ESTABLISHED"));
		CHECK(later.peer[0].port == 23 || later.peer[1].port == 23);
		const struct status_net *own = net(&later, "lo0");
		printf("check-status: lo0 carried %.0f packets for a connection of kappara to itself\n",
		       own->packets_out - before);
		CHECK(own->packets_out >= before + 3 && own->out > 0);
		CHECK(own->packets_in == own->packets_out && own->in == own->out);
		/* TCP counts its packets, and each one to itself both as sent and as received.  The
		 * connection says how long an answer takes and how much may be on the way. */
		printf("check-status: TCP counted %.0f segments in and %.0f out for it\n",
		       later.segments_in - s.segments_in, later.segments_out - s.segments_out);
		CHECK(later.segments_out >= s.segments_out + 3 && later.segments_in >= s.segments_in + 3);
		CHECK(later.segments_again >= s.segments_again && !later.bad_sum && !later.damaged);
		CHECK(later.peer[0].window >= 536 && later.peer[0].round_ms >= 0 && later.peer[0].waits >= 0);
		status_changed(&c, &s, &later, 1.0);
		CHECK(c.packets_out[own - later.net] >= 3 && c.out[own - later.net] > 0);
		CHECK(c.packets_in[own - later.net] == c.packets_out[own - later.net]);
		CHECK(!monitor_ask("halt"));
		pthread_join(cpu, NULL);
		machine_free();
		CHECK(!monitor_ask("ps"));
	}
	puts("==> check-status PASS");
	return 0;
}
