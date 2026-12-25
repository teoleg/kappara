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
	    && ask(s, "meminfo", status_meminfo) && ask(s, "mounts", status_mounts);
}

static void *run(void *unused) { machine_run(); return unused; }

#define CHECK(x) do { if (!(x)) { printf("check-status: no: %s\n", #x); exit(1); } } while (0)

int main(int argc, char **argv)
{
	const struct machine_parts parts = { .cpus = 4, .megabytes = 256, .kernel = argv[1] };
	if (argc != 2) return 1;
	serial_output = output;
	CHECK(!monitor_ask("ps"));		/* there is nobody yet */
	for (int time = 0; time < 2; time++) {
		struct status s = { 0 }, later;
		int shells = 0, monitors = 0;
		pthread_t cpu;
		CHECK(!machine_new(&parts));
		pthread_create(&cpu, NULL, run, NULL);
		for (int i = 0; i < 100 && !(ask_all(&s) && s.cores == 4 && s.threads > 12); i++)
			usleep(100000);
		for (int i = 0; i < s.threads; i++) {
			shells   += !strncmp(s.thread[i].name, "user-init-", 10) && !s.thread[i].kernel;
			monitors += !strcmp(s.thread[i].name, "monitor") && s.thread[i].kernel;
		}
		CHECK(s.cores == 4);
		CHECK(shells == 5 && monitors == 1);
		CHECK(s.ram_kb == 256 * 1024 && s.ram_free_kb > 0 && s.ram_free_kb < s.ram_kb);
		CHECK(s.home_kb >= 256 && s.home_free_kb > 0 && s.home_free_kb < s.home_kb);
		char *none = monitor_ask("nothing");
		CHECK(none && !*none);
		free(none);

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
		CHECK(!monitor_ask("halt"));
		pthread_join(cpu, NULL);
		machine_free();
		CHECK(!monitor_ask("ps"));
	}
	puts("==> check-status PASS");
	return 0;
}
