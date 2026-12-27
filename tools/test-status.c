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
	    && ask(s, "slabinfo", status_slabinfo) && ask(s, "tellme", status_tellme);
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

int main(int argc, char **argv)
{
	const struct machine_parts parts = { .cpus = 4, .megabytes = 256, .kernel = argv[1],
	                                     .net = 1 };
	if (argc != 2) return 1;
	serial_output = output;
	CHECK(!monitor_ask("ps"));		/* there is nobody yet */
	for (int time = 0; time < 2; time++) {
		struct status s = { 0 }, later;
		int shells = 0, monitors = 0;
		pthread_t cpu;
		CHECK(!machine_new(&parts));
		pthread_create(&cpu, NULL, run, NULL);
		for (int i = 0; i < 100 && !(ask_all(&s) && s.cores == 4 && s.threads > 12
		                                && s.ports == 2 && s.dns[0]); i++)
			usleep(100000);
		for (int i = 0; i < s.threads; i++) {
			shells   += !strncmp(s.thread[i].name, "user-init-", 10) && !s.thread[i].kernel;
			monitors += !strcmp(s.thread[i].name, "monitor") && s.thread[i].kernel;
		}
		CHECK(s.cores == 4);
		CHECK(shells == 8 && monitors == 1);
		CHECK(s.ram_kb == 256 * 1024 && s.ram_free_kb > 0 && s.ram_free_kb < s.ram_kb);
		CHECK(s.home_kb >= 256 && s.home_free_kb > 0 && s.home_free_kb < s.home_kb);
		CHECK(s.pages_free * 4 == s.ram_free_kb && s.objects > 100 && s.objects_kb > 10);
		const struct status_net *eth = net(&s, "eth0"), *lo = net(&s, "lo0");
		CHECK(s.nets == 2);
		CHECK(!strcmp(eth->ip, "10.0.2.15") && !strcmp(eth->mask, "255.255.255.0"));
		CHECK(!strcmp(lo->ip, "127.0.0.1") && !strcmp(lo->mask, "255.0.0.0"));
		CHECK(!strcmp(s.gateway, "10.0.2.2") && !strcmp(s.dns, "10.0.2.3"));
		CHECK(eth->packets_in >= 2 && eth->in > 400 && eth->packets_out >= 2 && eth->out > 400);
		CHECK(s.ports == 2 && s.port[0] + s.port[1] == 21 + 23 && !s.peers);
		long objects = 0;
		for (int i = 0; i < s.slabs; i++) {
			CHECK(s.slab[i].used <= s.slab[i].all);
			if (!strncmp(s.slab[i].name, "size-", 5)) objects += s.slab[i].used;
		}
		CHECK(s.slabs == 11 && objects > s.objects * 9 / 10 && objects < s.objects * 11 / 10);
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
		CHECK(!monitor_ask("halt"));
		pthread_join(cpu, NULL);
		machine_free();
		CHECK(!monitor_ask("ps"));
	}
	puts("==> check-status PASS");
	return 0;
}
