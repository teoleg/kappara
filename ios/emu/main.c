/*
 * ios/emu/main.c -- the emulator as a program for a PC
 *
 *   emu [-smp N] [-m MB] [-disk FILE] [-model FILE] [-net] [-open] [-v] KERNEL
 *                         Ctrl-A x ends it, Ctrl-A r switches it off and on again,
 *                         Ctrl-A s shows what the app's dashboard would ask for
 *   emu -check FILE...    lists instructions in ELF files that it does not know
 */

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>

#include "../../include/kappara/abi/elf.h"
#include "emu.h"
#include "net.h"

static struct termios before;
static int over;

static void restore(void) { tcsetattr(0, TCSANOW, &before); }

static void output(uint8_t c)
{
	while (write(1, &c, 1) < 0) { }
}

static void show(void)
{
	static const char *const files[] = { "ps", "meminfo", "mounts", "cpuload", "tellme", "nothing" };
	const struct model_speed m = model_speed();
	int threads;
	const char *loops = model_loops(&threads);
	for (int i = 0; i < 6; i++) {
		char *text = monitor_ask(files[i]);
		printf("\r\n[%s] %s", files[i], text ? text : "no answer");
		free(text);
	}
	const struct model_history w = model_history();
	printf("\r\n[model] %.0f and %.0f tokens/s; %s, on %d threads\r\n", m.read, m.write, loops, threads);
	printf("[model work] %.0f read, %.0f written, %.1f s, in %d pieces\r\n", w.read, w.wrote,
	       w.seconds, w.pieces);
	for (int i = 0; i < MODEL_PIECES && i < w.pieces; i++)
		printf("[model piece] read %d tokens in %.0f ms, wrote %d in %.0f ms\r\n", w.last[i].read,
		       1000 * w.last[i].read_s, w.last[i].wrote, 1000 * w.last[i].write_s);
	fflush(stdout);
}

/* kappara fits what it shows to the window.  Without one, as in a test with pipes, it does not
 * know the size, like in QEMU. */
static void look_at_window(void)
{
	struct winsize w;
	if (!ioctl(1, TIOCGWINSZ, &w)) window_size(w.ws_col, w.ws_row);
}

static void window_changed(int sig) { (void)sig; }

/* The terminal, until the machine stops.  SIGWINCH is blocked but while this waits, so it
 * always comes here and ends the waiting. */
static void *keyboard(void *unused)
{
	(void)unused;
	uint8_t c;
	bool prefix = false;
	sigset_t none;
	sigemptyset(&none);
	for (;;) {
		fd_set in;
		FD_ZERO(&in);
		FD_SET(0, &in);
		if (pselect(1, &in, NULL, NULL, NULL, &none) < 0) {
			look_at_window();
			continue;
		}
		if (read(0, &c, 1) != 1) break;
		if (prefix && (c == 'x' || c == 'X')) { over = 1; machine_stop(); break; }
		if (prefix && c == 'r') { machine.again = 1; free(monitor_ask("halt")); }
		if (prefix && c == 's') show();
		if (prefix && (c == 'r' || c == 's')) { prefix = false; continue; }
		prefix = !prefix && c == 1;
		if (!prefix) serial_input(&c, 1);
	}
	return NULL;
}

static const uint8_t *checked;
static uint64_t checked_va;
static void tell(size_t i, uint32_t w)
{
	/* Data between functions looks like instructions that do not exist: udf. */
	printf("%lx: %08x\n", (unsigned long)(checked_va + 4 * i), w);
}

static int check(int n, char **files)
{
	unsigned unknown = 0;
	for (; n; n--, files++) {
		size_t size;
		checked = emu_map_file(*files, &size);
		if (!checked) { perror(*files); return 1; }
		const Elf64_Ehdr *e = (const void *)checked;
		const Elf64_Shdr *s = (const void *)(checked + e->e_shoff);
		for (int i = 0; i < e->e_shnum; i++, s++) {
			if (s->sh_type != SHT_PROGBITS || !(s->sh_flags & SHF_EXECINSTR)) continue;
			checked_va = s->sh_addr;
			unknown += decode_unknown((const void *)(checked + s->sh_offset),
			                          s->sh_size / 4, tell);
		}
	}
	printf("%u unknown\n", unknown);
	return unknown != 0;
}

int main(int argc, char **argv)
{
	unsigned cpus = 1, mb = 256;
	int net = 0, door = 0;		/* -open: telnet and FTP, ports 2323 and 2121 of this PC */
	const char *kernel = NULL, *file = NULL, *model = NULL;
	if (argc > 2 && !strcmp(argv[1], "-check")) return check(argc - 2, argv + 2);
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-smp") && i + 1 < argc) cpus = (unsigned)atoi(argv[++i]);
		else if (!strcmp(argv[i], "-m") && i + 1 < argc) mb = (unsigned)atoi(argv[++i]);
		else if (!strcmp(argv[i], "-disk") && i + 1 < argc) file = argv[++i];
		else if (!strcmp(argv[i], "-model") && i + 1 < argc) model = argv[++i];
		else if (!strcmp(argv[i], "-net")) net = 1;
		else if (!strcmp(argv[i], "-open")) net = door = 1;
		else if (!strcmp(argv[i], "-v")) machine.verbose = 1;
		else kernel = argv[i];
	}
	if (!kernel) {
		fprintf(stderr, "usage: emu [-smp 1..4] [-m MB] [-disk FILE] [-model FILE] [-net] [-open] [-v] KERNEL\n"
		                "       emu -check ELF-FILE...\n");
		return 1;
	}
	const struct machine_parts parts = { cpus, mb, kernel, file, model, net };
	serial_output = output;
	if (door && net_let_in(0x7f000001)) {
		fprintf(stderr, "emu: port 2323 is in use\n");
		return 1;
	}
	if (isatty(0)) {
		struct termios raw;
		tcgetattr(0, &before);
		atexit(restore);
		raw = before;
		cfmakeraw(&raw);
		tcsetattr(0, TCSANOW, &raw);
	}
	sigset_t winch;
	sigemptyset(&winch);
	sigaddset(&winch, SIGWINCH);
	pthread_sigmask(SIG_BLOCK, &winch, NULL);
	signal(SIGWINCH, window_changed);
	look_at_window();
	pthread_t keys;
	bool keys_run = false, again;
	do {
		const char *wrong = machine_new(&parts);
		if (wrong) {
			fprintf(stderr, "emu: %s\r\n", wrong);
			return 1;
		}
		if (!keys_run) keys_run = !pthread_create(&keys, NULL, keyboard, NULL);
		machine_run();
		again = machine.again && !over;
		machine_free();
	} while (again);
	return 0;
}
