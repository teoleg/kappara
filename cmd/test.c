/*
 * cmd/test -- unified selftest runner.
 *
 * One ELF, many tests.  Replaces forktest / waittest / sigtest /
 * masktest / segvtest / pipe / pipework / malloctest / udptest /
 * pktfilttest / tcptest.  Going forward, new selftests are added
 * here as a static function plus a row in `tests[]`; do not create
 * new cmd/<name>.c binaries just to exercise a feature.
 *
 * Usage:
 *   test            list available tests
 *   test all        run every test, print summary
 *   test <name>     run just the named test
 *
 * Each test function returns 0 on PASS, 1 on FAIL.  Prints its own
 * progress; main() prints a one-line summary.
 */

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stropts.h>
#include <sys/mkdev.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include "../user/syscall.h"
#include "kappara/io/model_req.h"
#include "kappara/net/icmp.h"
#include "kappara/net/pktfilter.h"
#include "kappara/net/tcp.h"
#include "kappara/net/udp.h"

/* Does something come within `ms` milliseconds?  A test asks this before it reads what has to come, so
 * that a fault ends the test and does not hang it. */
static int comes(int fd, int ms)
{
	struct pollfd in = { .fd = fd, .events = POLLIN };
	return poll(&in, 1, ms) > 0;
}

static long read_in(int fd, void *buf, size_t n, int ms)
{
	return comes(fd, ms) ? read(fd, buf, n) : -1;
}

/* ---- fork ------------------------------------------------------- */

static int shared_word = 0xAA;

static int test_fork(void)
{
	int before = shared_word;
	pid_t kid = fork();
	if (kid < 0) {
		printf("fork: FAIL fork returned %d\n", (int)kid);
		return 1;
	}
	if (kid == 0) {
		shared_word = 0xBB;
		_exit(shared_word == 0xBB ? 42 : 11);
	}
	int rc = wait((int)kid);
	if (rc != 42) {
		printf("fork: FAIL child exit=%d (want 42)\n", rc);
		return 1;
	}
	if (shared_word != before) {
		printf("fork: FAIL parent shared=%x (want %x)\n",
		       shared_word, before);
		return 1;
	}
	printf("fork: PASS (child=%d)\n", (int)kid);
	return 0;
}

/* ---- wait ------------------------------------------------------- */

static void worker_exit42(long arg)
{
	sys_exit((int)arg);
}

static int test_wait(void)
{
	long tid = sys_spawn(worker_exit42, 42);
	if (tid < 0) { puts("wait: FAIL spawn"); return 1; }
	long r = sys_wait((int)tid);
	if (r != 42) { printf("wait: FAIL got %ld want 42\n", r); return 1; }
	tid = sys_spawn(worker_exit42, 0);
	if (tid < 0) { puts("wait: FAIL spawn 2"); return 1; }
	r = sys_wait((int)tid);
	if (r != 0)  { printf("wait: FAIL got %ld want 0\n", r); return 1; }
	puts("wait: PASS");
	return 0;
}

/* ---- sig (basic signal handler delivery) ------------------------ */

static volatile int sig_marker, winches;

static void sig_handler(int sig)
{
	(void)sig;
	sig_marker = 0xC0DE;
}

static void winch_handler(int sig)
{
	(void)sig;
	winches++;
}

static int test_sig(void)
{
	struct sigaction sa, old;
	sa.sa_handler = sig_handler; sa.sa_mask = 0; sa.sa_flags = 0;
	if (sys_sigaction(SIGTERM, &sa, &old) < 0) {
		puts("sig: FAIL sigaction"); return 1;
	}
	sig_marker = 0;
	sys_kill((int)sys_getpid(), SIGTERM);
	int ok = (sig_marker == 0xC0DE);
	struct sigaction restore;
	restore.sa_handler = SIG_DFL_PTR;
	restore.sa_mask = 0; restore.sa_flags = 0;
	sys_sigaction(SIGTERM, &restore, 0);
	if (!ok) { puts("sig: FAIL marker not set"); return 1; }

	/* Another size of the window is a signal to the program in front.  The same size is not. */
	struct winsize is, other;
	if (tcgetwinsize(0, &is) == 0) {
		long front = _syscall1(SYS_tcgetpgrp, 0), group = _syscall0(SYS_getpgrp);
		int  seen[3];
		struct sigaction ttou;
		other = is;
		other.ws_row++;
		sa.sa_handler = SIG_IGN_PTR;	/* or taking the terminal could stop this program */
		sys_sigaction(SIGTTOU, &sa, &ttou);
		sa.sa_handler = winch_handler;
		sys_sigaction(SIGWINCH, &sa, &old);
		_syscall2(SYS_setpgid, 0, sys_getpid());
		_syscall2(SYS_tcsetpgrp, 0, sys_getpid());
		winches = 0;
		tcsetwinsize(0, &other); seen[0] = winches;
		tcsetwinsize(0, &other); seen[1] = winches;
		tcsetwinsize(0, &is);    seen[2] = winches;
		_syscall2(SYS_tcsetpgrp, 0, front);
		_syscall2(SYS_setpgid, 0, group);
		sys_sigaction(SIGWINCH, &old, 0);
		sys_sigaction(SIGTTOU, &ttou, 0);
		if (seen[0] != 1 || seen[1] != 1 || seen[2] != 2) {
			printf("sig: FAIL SIGWINCH %d %d %d\n", seen[0], seen[1], seen[2]);
			return 1;
		}
	}
	puts("sig: PASS");
	return 0;
}

/* ---- sigpriv (a forged signal frame must not change privilege) --- */

/* Offset of saved_spsr in the kernel's struct sigframe: trampoline (8),
 * signo + saved_mask (8), x0..x30 (248), sp_el0 (8), elr (8). */
#define SIGFRAME_SPSR_OFF	280

static void sigpriv_handler(int sig)
{
	(void)sig;
	/* The kernel points our return address at the frame's first field. */
	volatile uint64_t *spsr = (volatile uint64_t *)
		((char *)__builtin_return_address(0) + SIGFRAME_SPSR_OFF);
	*spsr = 0x3c5;		/* EL1h, all interrupts masked */
}

/* If the kernel believed the frame, we would return from the kill below
 * at EL1: the kernel panics on its next fetch from a user page, or we
 * own the machine.  Getting to the end is the pass. */
static int test_sigpriv(void)
{
	struct sigaction sa, old;
	sa.sa_handler = sigpriv_handler; sa.sa_mask = 0; sa.sa_flags = 0;
	if (sys_sigaction(SIGTERM, &sa, &old) < 0) {
		puts("sigpriv: FAIL sigaction"); return 1;
	}
	sys_kill((int)sys_getpid(), SIGTERM);
	sys_sigaction(SIGTERM, &old, 0);
	puts("sigpriv: PASS");
	return 0;
}

/* ---- mask (sigprocmask + sigsuspend) ---------------------------- */

static volatile int mask_marker;

static void mask_handler(int sig)
{
	(void)sig;
	mask_marker = 1;
}

static int test_mask(void)
{
	struct sigaction sa, old_sa;
	sa.sa_handler = mask_handler;
	sa.sa_mask = 0; sa.sa_flags = 0;
	if (sys_sigaction(SIGTERM, &sa, &old_sa) < 0) {
		puts("mask: FAIL sigaction"); return 1;
	}
	unsigned int block = 1u << (SIGTERM - 1), old_mask = 0;
	sys_sigprocmask(SIG_BLOCK, &block, &old_mask);
	mask_marker = 0;
	sys_kill((int)sys_getpid(), SIGTERM);
	sys_sigsuspend(old_mask);
	int ok = mask_marker;
	sys_sigaction(SIGTERM, &old_sa, 0);
	sys_sigprocmask(SIG_SETMASK, &old_mask, 0);
	if (!ok) { puts("mask: FAIL marker"); return 1; }
	puts("mask: PASS");
	return 0;
}

/* ---- segv (SIGSEGV via NULL deref in a worker thread) ---------- */

static void segv_worker_handler(int sig)
{
	(void)sig;
	sys_log("segv: handler caught");
	sys_exit(0xCD);
}

static void segv_worker(long arg)
{
	(void)arg;
	struct sigaction sa;
	sa.sa_handler = segv_worker_handler;
	sa.sa_mask = 0; sa.sa_flags = 0;
	sys_sigaction(SIGSEGV, &sa, 0);
	volatile int *p = (volatile int *)0;
	*p = 1;
	sys_log("segv: BUG continued past fault");
	sys_exit(0);
}

static int test_segv(void)
{
	long tid = sys_spawn(segv_worker, 0);
	if (tid < 0) { puts("segv: FAIL spawn"); return 1; }
	long r = sys_wait((int)tid);
	if (r != 0xCD) {
		printf("segv: FAIL worker exit=%ld want 0xCD\n", r);
		return 1;
	}
	puts("segv: PASS");
	return 0;
}

/* ---- pipe (basic write + read round-trip) ----------------------- */

static int test_pipe(void)
{
	int fds[2];
	if (sys_pipe(fds) < 0) { puts("pipe: FAIL sys_pipe"); return 1; }
	const char *msg = "hello pipe";
	long w = write(fds[1], msg, strlen(msg));
	if (w != (long)strlen(msg)) {
		puts("pipe: FAIL write"); close(fds[0]); close(fds[1]);
		return 1;
	}
	char buf[64];
	long n = read(fds[0], buf, sizeof(buf));

	/* More than one block of the stream head, and more than kmalloc has. */
	static char longer[5000], back[5000];
	size_t got = 0;
	for (size_t i = 0; i < sizeof(longer); i++) longer[i] = (char)(i * 7 + i / 256);
	if (write(fds[1], longer, sizeof(longer)) == (long)sizeof(longer))
		for (long k; got < sizeof(back) && (k = read(fds[0], back + got, sizeof(back) - got)) > 0; )
			got += (size_t)k;
	close(fds[0]); close(fds[1]);
	if (got != sizeof(longer) || memcmp(longer, back, sizeof(back)) != 0) {
		puts("pipe: FAIL long write");
		return 1;
	}
	if (n != (long)strlen(msg)
	    || memcmp(buf, msg, strlen(msg)) != 0) {
		puts("pipe: FAIL data mismatch");
		return 1;
	}
	puts("pipe: PASS");
	return 0;
}

/* ---- pipework (two worker threads, pipe writer + reader) ------- */

static void pipe_writer(long packed)
{
	int keep = (int)(packed >> 16), discard = (int)(packed & 0xffff);
	sys_close(discard);
	const char *msg = "pipework-writer";
	sys_write(keep, msg, (size_t)strlen(msg));
	sys_close(keep);
	sys_exit(0);
}

static void pipe_reader(long packed)
{
	int keep = (int)(packed >> 16), discard = (int)(packed & 0xffff);
	sys_close(discard);
	char buf[64];
	(void)sys_read(keep, buf, sizeof(buf));	/* may be 0 if parent
						 * closed early; smoke test
						 * only verifies clean exit */
	sys_close(keep);
	sys_exit(0);
}

static int test_pipework(void)
{
	int fds[2];
	if (sys_pipe(fds) < 0) { puts("pipework: FAIL pipe"); return 1; }
	long wpacked = ((long)fds[1] << 16) | (long)(fds[0] & 0xffff);
	long rpacked = ((long)fds[0] << 16) | (long)(fds[1] & 0xffff);
	long wtid = sys_spawn(pipe_writer, wpacked);
	long rtid = sys_spawn(pipe_reader, rpacked);
	sys_close(fds[0]); sys_close(fds[1]);
	if (wtid < 0 || rtid < 0) {
		puts("pipework: FAIL spawn"); return 1;
	}
	sys_wait((int)wtid);
	sys_wait((int)rtid);
	puts("pipework: PASS");
	return 0;
}

/* ---- malloc (basic libc malloc/free/calloc round-trip) --------- */

static int test_malloc(void)
{
	char *p = malloc(64);
	if (!p) { puts("malloc: FAIL m64"); return 1; }
	for (int i = 0; i < 64; i++) p[i] = (char)i;
	for (int i = 0; i < 64; i++) {
		if (p[i] != (char)i) { puts("malloc: FAIL p"); return 1; }
	}
	char *q = malloc(128);
	if (!q) { puts("malloc: FAIL m128"); return 1; }
	if ((unsigned long)q < (unsigned long)p + 64) {
		puts("malloc: FAIL overlap"); return 1;
	}
	for (int i = 0; i < 128; i++) q[i] = (char)(i ^ 0x55);
	for (int i = 0; i < 128; i++) {
		if (q[i] != (char)(i ^ 0x55)) {
			puts("malloc: FAIL q"); return 1;
		}
	}
	free(p);
	int *arr = calloc(16, sizeof(int));
	if (!arr) { puts("malloc: FAIL calloc"); return 1; }
	for (int i = 0; i < 16; i++) {
		if (arr[i] != 0) { puts("malloc: FAIL calloc zero"); return 1; }
	}
	for (int i = 0; i < 128; i++) {
		if (q[i] != (char)(i ^ 0x55)) {
			puts("malloc: FAIL q corrupted"); return 1;
		}
	}
	puts("malloc: PASS");
	return 0;
}

/* ---- udp (TPI round-trip via /dev/udp) -------------------------- */

static int udp_bind(int fd, uint16_t port)
{
	struct t_bind_req req = { .prim = T_BIND_REQ, .port = port };
	struct strbuf ctl = { .maxlen = 0, .len = sizeof(req), .buf = &req };
	if (putmsg(fd, &ctl, NULL, 0) < 0) return -1;
	struct t_bind_ack ack;
	struct strbuf cin = { .maxlen = sizeof(ack), .len = 0, .buf = &ack };
	int flags = 0;
	if (getmsg(fd, &cin, NULL, &flags) < 0) return -1;
	return ack.prim == T_BIND_ACK ? 0 : -1;
}

static int test_udp(void)
{
	int fd = open("/dev/udp", 2);
	if (fd < 0) { puts("udp: FAIL open"); return 1; }
	if (udp_bind(fd, 12345) < 0) { puts("udp: FAIL bind"); close(fd); return 1; }
	struct t_unitdata_req req = {
		.prim = T_UNITDATA_REQ,
		.dst_ip = 0x7f000001u, .dst_port = 12345,
	};
	const char payload[] = "udp-test";
	struct strbuf ctl  = { .maxlen = 0, .len = sizeof(req), .buf = &req };
	struct strbuf data = { .maxlen = 0, .len = sizeof(payload) - 1,
	                       .buf = (void *)payload };
	if (putmsg(fd, &ctl, &data, 0) < 0) {
		puts("udp: FAIL send"); close(fd); return 1;
	}
	struct t_unitdata_ind ind;
	char buf[64];
	struct strbuf cin = { .maxlen = sizeof(ind), .len = 0, .buf = &ind };
	struct strbuf din = { .maxlen = sizeof(buf), .len = 0, .buf = buf };
	int flags = 0;
	if (getmsg(fd, &cin, &din, &flags) < 0
	    || din.len != (int)(sizeof(payload) - 1)
	    || memcmp(buf, payload, sizeof(payload) - 1) != 0) {
		puts("udp: FAIL recv"); close(fd); return 1;
	}
	close(fd);
	puts("udp: PASS");
	return 0;
}

/* ---- pktfilt (push/configure/pop the pktfilter module) --------- */

static int test_pktfilt(void)
{
	int fd = open("/dev/udp", 2);
	if (fd < 0) { puts("pktfilt: FAIL open"); return 1; }
	if (udp_bind(fd, 23001) < 0) { puts("pktfilt: FAIL bind"); close(fd); return 1; }

	const char payload[] = "drop-me";
	struct t_unitdata_req sreq = {
		.prim = T_UNITDATA_REQ,
		.dst_ip = 0x7f000001u, .dst_port = 23001,
	};
	struct strbuf sctl = { .maxlen = 0, .len = sizeof(sreq), .buf = &sreq };
	struct strbuf sdat = { .maxlen = 0, .len = sizeof(payload) - 1,
	                       .buf = (void *)payload };

	/* Baseline: send + receive. */
	if (putmsg(fd, &sctl, &sdat, 0) < 0) {
		puts("pktfilt: FAIL baseline send"); close(fd); return 1;
	}
	struct t_unitdata_ind ind;
	char buf[64];
	struct strbuf rcin = { .maxlen = sizeof(ind), .len = 0, .buf = &ind };
	struct strbuf rdin = { .maxlen = sizeof(buf), .len = 0, .buf = buf };
	int flags = 0;
	if (getmsg(fd, &rcin, &rdin, &flags) < 0
	    || rdin.len != (int)(sizeof(payload) - 1)) {
		puts("pktfilt: FAIL baseline recv"); close(fd); return 1;
	}

	/* Push pktfilter. */
	if (ioctl(fd, I_PUSH, (long)(unsigned long)"pktfilter") < 0) {
		puts("pktfilt: FAIL I_PUSH"); close(fd); return 1;
	}

	/* Configure: drop dst_port=23001. */
	struct pf_set_req creq = {
		.prim = PF_T_SET_REQ, .enabled = 1,
		.drop_dst_ip = 0, .drop_dst_port = 23001,
	};
	struct strbuf cctl = { .maxlen = 0, .len = sizeof(creq), .buf = &creq };
	if (putmsg(fd, &cctl, NULL, 0) < 0) {
		puts("pktfilt: FAIL set req"); close(fd); return 1;
	}
	struct pf_set_ack cack;
	struct strbuf rcin2 = { .maxlen = sizeof(cack), .len = 0, .buf = &cack };
	if (getmsg(fd, &rcin2, NULL, &flags) < 0
	    || cack.prim != PF_T_SET_ACK) {
		puts("pktfilt: FAIL set ack"); close(fd); return 1;
	}

	/* Send -- should be dropped. */
	if (putmsg(fd, &sctl, &sdat, 0) < 0) {
		puts("pktfilt: FAIL drop send"); close(fd); return 1;
	}
	struct pf_stats_req qreq = { .prim = PF_T_STATS_REQ };
	struct strbuf qctl = { .maxlen = 0, .len = sizeof(qreq), .buf = &qreq };
	if (putmsg(fd, &qctl, NULL, 0) < 0) {
		puts("pktfilt: FAIL stats req"); close(fd); return 1;
	}
	struct pf_stats_res qres;
	struct strbuf rqcin = { .maxlen = sizeof(qres), .len = 0, .buf = &qres };
	if (getmsg(fd, &rqcin, NULL, &flags) < 0
	    || qres.prim != PF_T_STATS_RES) {
		puts("pktfilt: FAIL stats res"); close(fd); return 1;
	}
	if (qres.dropped != 1) {
		printf("pktfilt: FAIL dropped=%u want 1\n",
		       (unsigned)qres.dropped);
		close(fd); return 1;
	}

	/* Pop and verify traffic flows again. */
	if (ioctl(fd, I_POP, 0) < 0) {
		puts("pktfilt: FAIL I_POP"); close(fd); return 1;
	}
	if (putmsg(fd, &sctl, &sdat, 0) < 0) {
		puts("pktfilt: FAIL post-pop send"); close(fd); return 1;
	}
	rdin.len = 0;
	rcin.len = 0;
	if (getmsg(fd, &rcin, &rdin, &flags) < 0
	    || rdin.len != (int)(sizeof(payload) - 1)) {
		puts("pktfilt: FAIL post-pop recv"); close(fd); return 1;
	}
	close(fd);
	puts("pktfilt: PASS");
	return 0;
}

/* ---- tcp (LISTEN + accept + handshake + data + close) ---------- */

static int tcp_bind_(int fd, uint16_t port, uint16_t *out_port)
{
	struct t_tcp_bind_req req = { .prim = T_TCP_BIND_REQ, .port = port };
	struct strbuf ctl = { .maxlen = 0, .len = sizeof(req), .buf = &req };
	if (putmsg(fd, &ctl, NULL, 0) < 0) return -1;
	struct t_tcp_bind_ack ack;
	struct strbuf cin = { .maxlen = sizeof(ack), .len = 0, .buf = &ack };
	int flags = 0;
	if (getmsg(fd, &cin, NULL, &flags) < 0) return -1;
	if (ack.prim != T_TCP_BIND_ACK) return -1;
	if (out_port) *out_port = ack.port;
	return 0;
}

static int tcp_put_prim(int fd, const void *body, unsigned blen)
{
	struct strbuf ctl = { .maxlen = 0, .len = (int)blen, .buf = (void *)body };
	return putmsg(fd, &ctl, NULL, 0);
}

#define TCP_WAIT_MS	5000		/* no step waits longer, so a fault ends the test */

static int tcp_await_prim(int fd, uint8_t want)
{
	uint8_t buf[64];
	struct strbuf cin = { .maxlen = sizeof(buf), .len = 0, .buf = buf };
	int flags = 0;
	if (!comes(fd, TCP_WAIT_MS) || getmsg(fd, &cin, NULL, &flags) < 0) return -1;
	return (cin.len >= 1 && buf[0] == want) ? 0 : -1;
}

/* One connection of kappara to itself, with data both ways and a graceful
 * close.  The listener is opened through `lpath`, the two ends through
 * `path`; `tag` names the test in what is printed. */
static int tcp_roundtrip(const char *tag, const char *lpath, const char *path,
			 uint16_t port)
{
	int L = open(lpath, 2);
	int C = open(path, 2);
	int R = open(path, 2);
	if (L < 0 || C < 0 || R < 0) { printf("%s: FAIL open\n", tag); goto fail_close; }

	uint16_t lport = 0;
	if (tcp_bind_(L, port, &lport) < 0
	    || tcp_bind_(C, 0, NULL) < 0) {
		printf("%s: FAIL bind\n", tag); goto fail_close;
	}

	struct t_tcp_listen_req lreq = { .prim = T_TCP_LISTEN_REQ };
	if (tcp_put_prim(L, &lreq, sizeof(lreq)) < 0) {
		printf("%s: FAIL listen\n", tag); goto fail_close;
	}

	struct t_tcp_conn_req creq = {
		.prim = T_TCP_CONN_REQ, .dst_ip = 0x7f000001u, .dst_port = lport,
	};
	if (tcp_put_prim(C, &creq, sizeof(creq)) < 0) {
		printf("%s: FAIL connect\n", tag); goto fail_close;
	}

	if (tcp_await_prim(L, T_TCP_CONN_IND) < 0) {
		printf("%s: FAIL CONN_IND\n", tag); goto fail_close;
	}

	/* Accept onto R (the responding endpoint).  L stays in LISTEN. */
	struct t_tcp_conn_res cres = {
		.prim = T_TCP_CONN_RES, .responding_fd = R,
	};
	if (tcp_put_prim(L, &cres, sizeof(cres)) < 0) {
		printf("%s: FAIL accept\n", tag); goto fail_close;
	}
	if (tcp_await_prim(C, T_TCP_CONN_CON) < 0
	    || tcp_await_prim(R, T_TCP_CONN_CON) < 0) {
		printf("%s: FAIL CONN_CON\n", tag); goto fail_close;
	}

	/* Data round-trip both ways. */
	static const char c2r[] = "ping";
	static const char r2c[] = "pong";
	struct t_tcp_data_req dreq = { .prim = T_TCP_DATA_REQ };
	struct strbuf dctl = { .maxlen = 0, .len = sizeof(dreq), .buf = &dreq };
	struct strbuf c2rdat = { .maxlen = 0, .len = sizeof(c2r) - 1,
	                         .buf = (void *)c2r };
	if (putmsg(C, &dctl, &c2rdat, 0) < 0) {
		printf("%s: FAIL C->R send\n", tag); goto fail_close;
	}
	{
		uint8_t ctlbuf[16]; char db[32];
		struct strbuf rcin = { .maxlen = sizeof(ctlbuf), .len = 0, .buf = ctlbuf };
		struct strbuf rdin = { .maxlen = sizeof(db), .len = 0, .buf = db };
		int flags = 0;
		if (getmsg(R, &rcin, &rdin, &flags) < 0
		    || ctlbuf[0] != T_TCP_DATA_IND
		    || rdin.len != (int)(sizeof(c2r) - 1)
		    || memcmp(db, c2r, sizeof(c2r) - 1) != 0) {
			printf("%s: FAIL C->R recv\n", tag); goto fail_close;
		}
	}
	struct strbuf r2cdat = { .maxlen = 0, .len = sizeof(r2c) - 1,
	                         .buf = (void *)r2c };
	if (putmsg(R, &dctl, &r2cdat, 0) < 0) {
		printf("%s: FAIL R->C send\n", tag); goto fail_close;
	}
	{
		uint8_t ctlbuf[16]; char db[32];
		struct strbuf rcin = { .maxlen = sizeof(ctlbuf), .len = 0, .buf = ctlbuf };
		struct strbuf rdin = { .maxlen = sizeof(db), .len = 0, .buf = db };
		int flags = 0;
		if (getmsg(C, &rcin, &rdin, &flags) < 0
		    || ctlbuf[0] != T_TCP_DATA_IND
		    || rdin.len != (int)(sizeof(r2c) - 1)
		    || memcmp(db, r2c, sizeof(r2c) - 1) != 0) {
			printf("%s: FAIL R->C recv\n", tag); goto fail_close;
		}
	}

	/* Graceful close of the accepted connection. */
	struct t_tcp_ordrel_req oreq = { .prim = T_TCP_ORDREL_REQ };
	if (tcp_put_prim(C, &oreq, sizeof(oreq)) < 0
	 || tcp_await_prim(R, T_TCP_ORDREL_IND) < 0
	 || tcp_put_prim(R, &oreq, sizeof(oreq)) < 0
	 || tcp_await_prim(C, T_TCP_ORDREL_IND) < 0) {
		printf("%s: FAIL ORDREL\n", tag); goto fail_close;
	}

	close(L); close(C); close(R);
	return 0;

fail_close:
	if (L >= 0) close(L);
	if (C >= 0) close(C);
	if (R >= 0) close(R);
	return 1;
}

static int test_tcp(void)
{
	if (tcp_roundtrip("tcp", "/dev/tcp", "/dev/tcp", 23456))
		return 1;
	puts("tcp: PASS");
	return 0;
}

/* ---- tcp multi-accept: two concurrent clients onto one listener ---- */
/* Proves the listener stays in LISTEN across accepts: C1's SYN arrives
 * while C2's SYN is also in flight, both get queued, both get accepted
 * onto fresh responder fds, and both round-trip independently. */
static int test_tcpmulti(void)
{
	int L = -1, C1 = -1, C2 = -1, R1 = -1, R2 = -1;
	L  = open("/dev/tcp", 2);
	C1 = open("/dev/tcp", 2);
	C2 = open("/dev/tcp", 2);
	R1 = open("/dev/tcp", 2);
	R2 = open("/dev/tcp", 2);
	if (L < 0 || C1 < 0 || C2 < 0 || R1 < 0 || R2 < 0) {
		puts("tcpmulti: FAIL open"); goto fail;
	}

	uint16_t lport = 0;
	if (tcp_bind_(L, 24680, &lport) < 0
	 || tcp_bind_(C1, 0, NULL) < 0
	 || tcp_bind_(C2, 0, NULL) < 0) {
		puts("tcpmulti: FAIL bind"); goto fail;
	}

	struct t_tcp_listen_req lreq = { .prim = T_TCP_LISTEN_REQ };
	if (tcp_put_prim(L, &lreq, sizeof(lreq)) < 0) {
		puts("tcpmulti: FAIL listen"); goto fail;
	}

	/* Both clients connect.  Lo0 is synchronous so each SYN runs to
	 * completion (queued at L) before the next connect call begins. */
	struct t_tcp_conn_req creq = {
		.prim = T_TCP_CONN_REQ, .dst_ip = 0x7f000001u, .dst_port = lport,
	};
	if (tcp_put_prim(C1, &creq, sizeof(creq)) < 0
	 || tcp_put_prim(C2, &creq, sizeof(creq)) < 0) {
		puts("tcpmulti: FAIL connect"); goto fail;
	}

	/* L sees TWO CONN_INDs and is still in LISTEN. */
	if (tcp_await_prim(L, T_TCP_CONN_IND) < 0
	 || tcp_await_prim(L, T_TCP_CONN_IND) < 0) {
		puts("tcpmulti: FAIL CONN_IND x2"); goto fail;
	}

	/* Accept each onto its own responder. */
	struct t_tcp_conn_res cres1 = {
		.prim = T_TCP_CONN_RES, .responding_fd = R1,
	};
	struct t_tcp_conn_res cres2 = {
		.prim = T_TCP_CONN_RES, .responding_fd = R2,
	};
	if (tcp_put_prim(L, &cres1, sizeof(cres1)) < 0
	 || tcp_put_prim(L, &cres2, sizeof(cres2)) < 0) {
		puts("tcpmulti: FAIL CONN_RES x2"); goto fail;
	}

	/* Each client + each responder sees its own CONN_CON.  The
	 * pairing depends on FIFO order in the pending queue -- the
	 * first SYN's accept lands on the first responder. */
	if (tcp_await_prim(C1, T_TCP_CONN_CON) < 0
	 || tcp_await_prim(C2, T_TCP_CONN_CON) < 0
	 || tcp_await_prim(R1, T_TCP_CONN_CON) < 0
	 || tcp_await_prim(R2, T_TCP_CONN_CON) < 0) {
		puts("tcpmulti: FAIL CONN_CON x4"); goto fail;
	}

	/* Cross-traffic on both connections to make sure the segments
	 * route to the right responder (not interleaved). */
	struct t_tcp_data_req dreq = { .prim = T_TCP_DATA_REQ };
	struct strbuf dctl = { .maxlen = 0, .len = sizeof(dreq), .buf = &dreq };
	static const char m1[] = "AAA";
	static const char m2[] = "BBB";
	struct strbuf d1 = { .maxlen = 0, .len = sizeof(m1) - 1, .buf = (void*)m1 };
	struct strbuf d2 = { .maxlen = 0, .len = sizeof(m2) - 1, .buf = (void*)m2 };
	if (putmsg(C1, &dctl, &d1, 0) < 0 || putmsg(C2, &dctl, &d2, 0) < 0) {
		puts("tcpmulti: FAIL data send"); goto fail;
	}
	for (int i = 0; i < 2; i++) {
		uint8_t ctlbuf[16]; char db[8];
		struct strbuf rcin = { .maxlen = sizeof(ctlbuf), .len = 0, .buf = ctlbuf };
		struct strbuf rdin = { .maxlen = sizeof(db), .len = 0, .buf = db };
		int flags = 0;
		int fd = i ? R2 : R1;
		const char *want = i ? m2 : m1;
		if (getmsg(fd, &rcin, &rdin, &flags) < 0
		    || ctlbuf[0] != T_TCP_DATA_IND
		    || rdin.len != 3 || memcmp(db, want, 3) != 0) {
			puts("tcpmulti: FAIL data recv"); goto fail;
		}
	}

	close(L); close(C1); close(C2); close(R1); close(R2);
	puts("tcpmulti: PASS");
	return 0;
fail:
	if (L  >= 0) close(L);
	if (C1 >= 0) close(C1);
	if (C2 >= 0) close(C2);
	if (R1 >= 0) close(R1);
	if (R2 >= 0) close(R2);
	return 1;
}

/* ---- tcp bulk transfer: exercises cwnd slow-start segmentation ---- */
/* The standard `test tcp` round-trips 4 bytes, well under one MSS, so
 * congestion control never kicks in.  This one ships 2000 bytes
 * (capped under the largest kmalloc size cache of 2048) which
 * still forces ~4 MSS-sized segments + ACK feedback to grow cwnd
 * from IW=2*MSS up through slow start.  Verifies bytes arrive in
 * order and intact. */
#define TCPBIG_LEN	2000

static const char *late_reader(void);	/* 1 MB for a reader that begins late */

static int test_tcpbig(void)
{
	int L = -1, C = -1, R = -1;
	L = open("/dev/tcp", 2);
	C = open("/dev/tcp", 2);
	R = open("/dev/tcp", 2);
	if (L < 0 || C < 0 || R < 0) { puts("tcpbig: FAIL open"); goto fail; }

	uint16_t lport = 0;
	if (tcp_bind_(L, 25000, &lport) < 0 || tcp_bind_(C, 0, NULL) < 0) {
		puts("tcpbig: FAIL bind"); goto fail;
	}
	struct t_tcp_listen_req lreq = { .prim = T_TCP_LISTEN_REQ };
	if (tcp_put_prim(L, &lreq, sizeof(lreq)) < 0) {
		puts("tcpbig: FAIL listen"); goto fail;
	}
	struct t_tcp_conn_req creq = {
		.prim = T_TCP_CONN_REQ, .dst_ip = 0x7f000001u, .dst_port = lport,
	};
	if (tcp_put_prim(C, &creq, sizeof(creq)) < 0
	 || tcp_await_prim(L, T_TCP_CONN_IND) < 0) {
		puts("tcpbig: FAIL CONN_IND"); goto fail;
	}
	struct t_tcp_conn_res cres = {
		.prim = T_TCP_CONN_RES, .responding_fd = R,
	};
	if (tcp_put_prim(L, &cres, sizeof(cres)) < 0
	 || tcp_await_prim(C, T_TCP_CONN_CON) < 0
	 || tcp_await_prim(R, T_TCP_CONN_CON) < 0) {
		puts("tcpbig: FAIL handshake"); goto fail;
	}

	/* Fill a buffer with a verifiable pattern. */
	static char src[TCPBIG_LEN];
	for (int i = 0; i < TCPBIG_LEN; i++)
		src[i] = (char)(i & 0xff);

	struct t_tcp_data_req dreq = { .prim = T_TCP_DATA_REQ };
	struct strbuf dctl = { .maxlen = 0, .len = sizeof(dreq), .buf = &dreq };
	struct strbuf ddat = { .maxlen = 0, .len = TCPBIG_LEN, .buf = src };
	if (putmsg(C, &dctl, &ddat, 0) < 0) {
		puts("tcpbig: FAIL send"); goto fail;
	}

	/* Drain T_DATA_INDs off R until we've collected TCPBIG_LEN
	 * bytes.  cwnd-driven segmentation means R gets several
	 * smaller indications instead of one big one. */
	static char rcv[TCPBIG_LEN];
	int got = 0;
	while (got < TCPBIG_LEN) {
		uint8_t ctlbuf[16];
		struct strbuf rcin = { .maxlen = sizeof(ctlbuf), .len = 0, .buf = ctlbuf };
		struct strbuf rdin = { .maxlen = TCPBIG_LEN - got, .len = 0,
		                       .buf = rcv + got };
		int flags = 0;
		if (getmsg(R, &rcin, &rdin, &flags) < 0
		    || ctlbuf[0] != T_TCP_DATA_IND
		    || rdin.len <= 0) {
			puts("tcpbig: FAIL recv"); goto fail;
		}
		got += rdin.len;
	}
	if (memcmp(src, rcv, TCPBIG_LEN) != 0) {
		puts("tcpbig: FAIL data mismatch"); goto fail;
	}

	struct t_tcp_ordrel_req oreq = { .prim = T_TCP_ORDREL_REQ };
	if (tcp_put_prim(C, &oreq, sizeof(oreq)) < 0
	 || tcp_await_prim(R, T_TCP_ORDREL_IND) < 0
	 || tcp_put_prim(R, &oreq, sizeof(oreq)) < 0
	 || tcp_await_prim(C, T_TCP_ORDREL_IND) < 0) {
		puts("tcpbig: FAIL ordrel"); goto fail;
	}

	close(L); close(C); close(R);
	const char *bad = late_reader();
	if (bad) {
		printf("tcpbig: FAIL %s\n", bad);
		return 1;
	}
	printf("tcpbig: PASS (%d bytes; 1 MB to a reader that begins late, TCP alone, with upper and with "
	       "delay on it; a writer that waits goes on when its connection ends, and at a signal)\n", TCPBIG_LEN);
	return 0;
fail:
	if (L >= 0) close(L);
	if (C >= 0) close(C);
	if (R >= 0) close(R);
	return 1;
}

/* ---- registry --------------------------------------------------- */

struct test_entry { const char *name; int (*fn)(void); };

/* DYNAMIC.md stage 7: dlopen/dlsym/dlclose/dlerror full surface.
 *
 *   1. dlopen libdltest.so, resolve 3 functions, call them.
 *   2. dlopen the same path again -- should return the cached handle.
 *   3. dlsym a missing symbol -- expect NULL + non-empty dlerror.
 *   4. dlclose, then dlopen again -- should re-acquire the same slot.
 *   5. dlclose with a bad handle -- expect non-zero return + dlerror.
 */
static int test_dl(void)
{
	void *h = dlopen("/lib/libdltest.so", 0);
	if (!h) { printf("dl: dlopen failed: %s\n", dlerror()); return 1; }

	int (*answer)(void) = (int (*)(void))dlsym(h, "dltest_answer");
	if (!answer) { puts("dl: dlsym dltest_answer failed"); return 1; }
	if (answer() != 42) { puts("dl: answer wrong"); return 1; }

	const char *(*get_label)(void) =
		(const char *(*)(void))dlsym(h, "dltest_get_label");
	if (!get_label) { puts("dl: dlsym dltest_get_label failed"); return 1; }
	if (strcmp(get_label(), "dltest") != 0) { puts("dl: label wrong"); return 1; }

	int (*use_libc)(void) = (int (*)(void))dlsym(h, "dltest_use_libc");
	if (!use_libc) { puts("dl: dlsym dltest_use_libc failed"); return 1; }
	if (use_libc() != 6) { puts("dl: use_libc wrong"); return 1; }

	/* 2: cached handle. */
	void *h2 = dlopen("/lib/libdltest.so", 0);
	if (h2 != h) { puts("dl: cached dlopen mismatch"); return 1; }

	/* 3: missing symbol -> NULL + non-empty dlerror. */
	void *miss = dlsym(h, "nonexistent_symbol");
	if (miss) { puts("dl: dlsym should have failed"); return 1; }
	const char *err = dlerror();
	if (!err) { puts("dl: dlerror should be set"); return 1; }
	/* POSIX: second call returns NULL. */
	if (dlerror()) { puts("dl: dlerror should reset"); return 1; }

	/* 4: dlclose + re-dlopen at same slot. */
	if (dlclose(h) != 0) { puts("dl: dlclose failed"); return 1; }
	void *h3 = dlopen("/lib/libdltest.so", 0);
	if (h3 != h) {
		printf("dl: re-dlopen got %p, want %p\n", h3, h);
		return 1;
	}

	/* 5: bad-handle dlclose. */
	if (dlclose((void *)0xdeadbeef) == 0) {
		puts("dl: bad dlclose should fail");
		return 1;
	}
	if (!dlerror()) { puts("dl: bad dlclose should set error"); return 1; }

	/* Tidy up. */
	(void)dlclose(h3);

	printf("dl: full dlopen/dlsym/dlclose/dlerror surface OK\n");
	return 0;
}

/* ---- mmap (anonymous + file-backed) -------------------------------- */

#include <sys/mman.h>
#include <sys/auxv.h>

static int test_mmap(void)
{
	/* (1) MAP_ANON: 16 KB zero-filled.  Write a pattern, verify, munmap. */
	size_t  sz   = 16 * 1024;
	uint8_t *a   = mmap(0, sz, PROT_READ | PROT_WRITE,
			    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (a == MAP_FAILED) { puts("mmap: anon FAIL"); return 1; }
	for (size_t i = 0; i < sz; i++) {
		if (a[i] != 0) { puts("mmap: anon not zero-filled"); return 1; }
		a[i] = (uint8_t)(0x5a ^ i);
	}
	for (size_t i = 0; i < sz; i++) {
		if (a[i] != (uint8_t)(0x5a ^ i)) {
			puts("mmap: anon pattern mismatch"); return 1;
		}
	}
	if (munmap(a, sz) < 0) { puts("mmap: munmap FAIL"); return 1; }

	/* (2) MAP_PRIVATE file-backed.  Make a file in /home, mmap it,
	 *     verify contents byte-for-byte. */
	const char *path = "/home/.mmaptest";
	if (creat(path) < 0) { puts("mmap: creat /home/.mmaptest"); return 1; }
	int fd = open(path, 0);
	if (fd < 0) { puts("mmap: open dst FAIL"); return 1; }
	/* Open with O_TRUNC?  Our regfile_open does it via flag 1; we just
	 * write fresh bytes. */
	uint8_t src[2048];
	for (size_t i = 0; i < sizeof(src); i++)
		src[i] = (uint8_t)(0xA5 ^ i);
	if (write(fd, src, sizeof(src)) != (long)sizeof(src)) {
		puts("mmap: write src FAIL"); close(fd); return 1;
	}
	close(fd);

	fd = open(path, 0);
	if (fd < 0) { puts("mmap: reopen FAIL"); return 1; }
	uint8_t *m = mmap(0, sizeof(src), PROT_READ,
			  MAP_PRIVATE, fd, 0);
	if (m == MAP_FAILED) { puts("mmap: file map FAIL"); close(fd); return 1; }
	for (size_t i = 0; i < sizeof(src); i++) {
		if (m[i] != src[i]) {
			puts("mmap: file content mismatch");
			munmap(m, sizeof(src)); close(fd); return 1;
		}
	}
	if (munmap(m, sizeof(src)) < 0) {
		puts("mmap: file munmap FAIL"); close(fd); return 1;
	}
	close(fd);
	unlink(path);

	puts("mmap: PASS");
	return 0;
}

/* ---- badptr (ADR-0008: a bad address gives -1, not a panic) -------- */

static long call(long nr, long a, long b, long c, long d)
{
	register long x8 __asm__("x8") = nr;
	register long x0 __asm__("x0") = a;
	register long x1 __asm__("x1") = b;
	register long x2 __asm__("x2") = c;
	register long x3 __asm__("x3") = d;
	register long x4 __asm__("x4") = 0;
	register long x5 __asm__("x5") = 0;
	__asm__ volatile ("svc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5)
	                  : "r"(x8) : "memory", "cc");
	return x0;
}

/* Each system call that takes an address, with a bad one.  0 from dlopen and
 * dlsym means that it failed. */
static int badptr_calls(const char *what, long bad, int p[2], int file)
{
	struct strbuf in  = { 64, 8, (void *)bad };	/* a good one that points to a bad one */
	long iov[2] = { bad, 8 };
	char room[64];
	const struct { const char *name; long nr, a[4]; } t[] = {
		{ "log",        SYS_log,         { bad } },
		{ "open",       SYS_open,        { bad } },
		{ "creat",      SYS_creat,       { bad } },
		{ "mkdir",      SYS_mkdir,       { bad } },
		{ "unlink",     SYS_unlink,      { bad } },
		{ "rmdir",      SYS_rmdir,       { bad } },
		{ "rename",     SYS_rename,      { bad, (long)"/home/.badptr2" } },
		{ "rename to",  SYS_rename,      { (long)"/home/.badptr", bad } },
		{ "mknod",      46 /* mknod */,  { bad, S_IFCHR, 0 } },
		{ "chdir",      SYS_chdir,       { bad } },
		{ "getcwd",     SYS_getcwd,      { bad, 64 } },
		{ "ls",         SYS_ls,          { bad, (long)room, sizeof(room) } },
		{ "ls out",     SYS_ls,          { (long)"/dev", bad, 512 } },
		{ "ll out",     SYS_ll,          { (long)"/dev", bad, 512 } },
		{ "pipe",       SYS_pipe,        { bad } },
		{ "read file",  SYS_read,        { file, bad, 64 } },
		{ "write file", SYS_write,       { file, bad, 64 } },
		{ "read pipe",  SYS_read,        { p[0], bad, 8 } },
		{ "write pipe", SYS_write,       { p[1], bad, 8 } },
		{ "I_PUSH",     SYS_ioctl,       { p[1], 1, bad } },
		{ "TCGETA",     SYS_ioctl,       { 1, 0x5401 /* TCGETA */, bad } },
		{ "TCSETA",     SYS_ioctl,       { 1, 0x5402 /* TCSETA */, bad } },
		{ "putmsg",     SYS_putmsg,      { p[1], bad, bad } },
		{ "putmsg ctl", SYS_putmsg,      { p[1], (long)&in, 0 } },
		{ "putmsg dat", SYS_putmsg,      { p[1], 0, (long)&in } },
		{ "getmsg",     SYS_getmsg,      { p[0], bad, bad } },
		{ "getmsg dat", SYS_getmsg,      { p[0], 0, (long)&in } },
		{ "getmsg flg", SYS_getmsg,      { p[0], 0, 0, bad } },
		{ "sigaction",  SYS_sigaction,   { SIGTERM, bad, 0 } },
		{ "old action", SYS_sigaction,   { SIGTERM, 0, bad } },
		{ "procmask",   SYS_sigprocmask, { SIG_BLOCK, bad, 0 } },
		{ "old mask",   SYS_sigprocmask, { SIG_BLOCK, 0, bad } },
		{ "waitpid",    SYS_waitpid,     { 1, bad, WNOHANG } },
		{ "clock",      35 /* clock_gettime */, { 0, bad } },
		{ "set clock",  51 /* clock_settime */, { 0, bad } },
		{ "adjtime",    52 /* adjtime */, { bad, 0 } },
		{ "old adjtime", 52,             { 0, bad } },
		{ "poll",       53 /* poll */,   { bad, 1, 0 } },
		{ "execve",     SYS_execve,      { bad } },
		{ "exec argv",  SYS_execve,      { (long)"/bin/none", bad } },
		{ "dlopen",     36 /* dlopen */,      { bad } },
		{ "dlsym",      37 /* dlsym */,     { 0, bad } },
		{ "writev",     66,              { p[1], bad, 1 } },
		{ "writev buf", 66,              { p[1], (long)iov, 1 } },
	};
	int wrong = 0;
	for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		const long nr = t[i].nr;
		long want = nr == 36 || nr == 37 ? 0 : nr == 35 || (nr >= 51 && nr <= 53) ? -EFAULT : -1;
		long r = call(t[i].nr, t[i].a[0], t[i].a[1], t[i].a[2], t[i].a[3]);
		if (r == want) continue;
		printf("badptr: FAIL %s, %s: got %ld\n", what, t[i].name, r);
		wrong = 1;
	}
	return wrong;
}

static void badptr_reads_shell(long arg)
{
	(void)arg;
	sys_exit(*(volatile int *)0x10000000 ? 1 : 2);
}

static void badptr_handler(int sig) { (void)sig; }

/* A signal while the stack pointer is no good: there is no room for the frame. */
static void badptr_no_stack(long arg)
{
	(void)arg;
	struct sigaction sa = { .sa_handler = badptr_handler };
	sys_sigaction(SIGTERM, &sa, 0);
	register long x0 __asm__("x0") = sys_getpid();
	register long x1 __asm__("x1") = SIGTERM;
	register long x8 __asm__("x8") = SYS_kill;
	register long hole __asm__("x9") = 0x29000000;
	__asm__ volatile ("mov sp, x9\nsvc #0\nmov x0, #1\nmov x8, #16\nsvc #0"
	                  : "+r"(x0) : "r"(x1), "r"(x8), "r"(hole) : "memory");
	__builtin_unreachable();
}

static int test_badptr(void)
{
	const char *path = "/home/.badptr";
	int p[2], wrong = 0;
	char seen[16];
	/* The last bytes of a page with nothing behind it. */
	char *two = mmap(0, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (two == MAP_FAILED || munmap(two + 4096, 4096) < 0) { puts("badptr: FAIL mmap"); return 1; }
	char *edge = two + 4096 - 4;
	edge[3] = '/';			/* a path without an end */

	int file = creat(path) < 0 ? -1 : open(path, 0);
	if (file < 0 || sys_pipe(p) < 0) { puts("badptr: FAIL setup"); return 1; }
	for (int i = 0; i < 4; i++) write(file, "0123456789abcdef0123456789abcdef", 32);
	lseek(file, 0, 0);
	write(p[1], "still in", 8);

	wrong |= badptr_calls("the kernel", 0x40100000,    p, file);
	wrong |= badptr_calls("a device",   0x09000000,    p, file);
	wrong |= badptr_calls("the shells", 0x10000000,    p, file);
	wrong |= badptr_calls("a hole",     0x29000000,    p, file);
	wrong |= badptr_calls("the top",    -8,            p, file);
	wrong |= badptr_calls("one byte",   (long)edge + 3, p, file);

	/* What was in the pipe and in the file is still there, once. */
	if (read(p[0], seen, sizeof(seen)) != 8 || memcmp(seen, "still in", 8)) {
		puts("badptr: FAIL the pipe lost its message"); wrong = 1;
	}
	lseek(file, 0, 0);
	if (read(file, seen, 16) != 16 || memcmp(seen, "0123456789abcdef", 16)) {
		puts("badptr: FAIL the file changed"); wrong = 1;
	}
	/* Up to the edge is good. */
	lseek(file, 0, 0);
	if (read(file, edge, 4) != 4 || memcmp(edge, "0123", 4)) {
		puts("badptr: FAIL the last bytes of a page"); wrong = 1;
	}
	/* -1: killed by a signal. */
	if (sys_wait((int)sys_spawn(badptr_reads_shell, 0)) != -1) {
		puts("badptr: FAIL a program can read the shells' memory"); wrong = 1;
	}
	long r = sys_wait((int)sys_spawn(badptr_no_stack, 0));
	if (r != -1) {
		printf("badptr: FAIL signal without a stack: %ld\n", r); wrong = 1;
	}
	close(p[0]); close(p[1]); close(file);
	unlink(path);
	munmap(two, 4096);
	puts(wrong ? "badptr: FAIL" : "badptr: PASS");
	return wrong;
}

static int has_sve;
static int alone;		/* one test was asked for, not all */

/* ---- fp (per-thread FP/SIMD state, ADR-0002) --------------------- */

/*
 * This file is built -mgeneral-regs-only, so the compiler never touches
 * v0..v31 and whatever these leave there survives any C code in between.
 *
 *   fp_fill(seed)   every 64-bit half gets a different value; also sets
 *                   FPCR.RMode and the FPSR flags from the seed
 *   fp_check(seed)  number of halves / control registers that differ
 *   fp_sum()        OR of all registers, FPSR and FPCR: 0 = all clear
 *   fp_low8()       hash of d8..d15
 */
void     fp_fill(uint64_t seed);
uint64_t fp_check(uint64_t seed);
uint64_t fp_sum(void);
uint64_t fp_low8(void);

__asm__ (
"	.text\n"
"	.arch_extension simd\n"
"	.macro	each op\n"
"	.irp	n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
"	\\op	\\n\n"
"	.endr\n"
"	.endm\n"
"	.macro	fill1 n\n"
"	mov	v\\n\\().d[0], x0\n"
"	add	x0, x0, #1\n"
"	mov	v\\n\\().d[1], x0\n"
"	add	x0, x0, #1\n"
"	.endm\n"
"	.macro	check1 n\n"
"	mov	x1, v\\n\\().d[0]\n"
"	cmp	x1, x0\n"
"	cinc	x2, x2, ne\n"
"	add	x0, x0, #1\n"
"	mov	x1, v\\n\\().d[1]\n"
"	cmp	x1, x0\n"
"	cinc	x2, x2, ne\n"
"	add	x0, x0, #1\n"
"	.endm\n"
"	.macro	or1 n\n"
"	mov	x1, v\\n\\().d[0]\n"
"	orr	x0, x0, x1\n"
"	mov	x1, v\\n\\().d[1]\n"
"	orr	x0, x0, x1\n"
"	.endm\n"
"fp_fill:\n"
"	and	x3, x0, #0x1f\n"
"	msr	fpsr, x3\n"
"	ubfiz	x3, x0, #22, #2\n"
"	msr	fpcr, x3\n"
"	each	fill1\n"
"	ret\n"
"fp_check:\n"
"	mov	x2, #0\n"
"	and	x3, x0, #0x1f\n"
"	mrs	x1, fpsr\n"
"	cmp	x1, x3\n"
"	cinc	x2, x2, ne\n"
"	ubfiz	x3, x0, #22, #2\n"
"	mrs	x1, fpcr\n"
"	cmp	x1, x3\n"
"	cinc	x2, x2, ne\n"
"	each	check1\n"
"	mov	x0, x2\n"
"	ret\n"
"fp_sum:\n"
"	mrs	x0, fpsr\n"
"	mrs	x1, fpcr\n"
"	orr	x0, x0, x1\n"
"	each	or1\n"
"	ret\n"
"fp_low8:\n"
"	fmov	x0, d8\n"
"	.irp	n,9,10,11,12,13,14,15\n"
"	fmov	x1, d\\n\n"
"	eor	x0, x1, x0, ror #7\n"
"	.endr\n"
"	ret\n"
);

#define FP_SEED_PARENT	0x1111000000000015UL
#define FP_SEED_CHILD	0x2222000000000a0aUL
#define FP_SEED_SIG	0x3333000000000b1fUL

/* Hold `seed` in every register across voluntary switches (yield) and
 * involuntary ones (spin long enough for timer ticks to land). */
static uint64_t fp_hold(uint64_t seed)
{
	uint64_t bad = 0;
	fp_fill(seed);
	for (int i = 0; i < 100 && !bad; i++) {
		sys_yield();
		bad = fp_check(seed);
	}
	for (int i = 0; i < 40 && !bad; i++) {
		for (volatile int k = 0; k < 200000; k++)
			;
		bad = fp_check(seed);
	}
	return bad;
}

static void fp_fresh_worker(long arg)
{
	(void)arg;
	sys_exit(fp_sum() == 0 ? 0 : 1);
}

static void fp_sig_handler(int sig)
{
	(void)sig;
	fp_fill(FP_SEED_SIG);
	sys_yield();
}

static void fp_sig_first_worker(long arg)
{
	(void)arg;
	/* No FP before the signal: the handler is the first user. */
	struct sigaction sa;
	sa.sa_handler = fp_sig_handler; sa.sa_mask = 0; sa.sa_flags = 0;
	if (sys_sigaction(SIGTERM, &sa, 0) < 0) sys_exit(2);
	sys_kill((int)sys_getpid(), SIGTERM);
	sys_exit(fp_sum() == 0 ? 0 : 1);
}

static int test_fp(void)
{
	/* Two processes, different values, competing for one CPU.  The
	 * child first checks that it inherited the parent's registers. */
	fp_fill(FP_SEED_PARENT);
	pid_t kid = fork();
	if (kid < 0) { puts("fp: FAIL fork"); return 1; }
	if (kid == 0) {
		if (fp_check(FP_SEED_PARENT)) _exit(11);
		_exit(fp_hold(FP_SEED_CHILD) ? 12 : 42);
	}
	uint64_t bad = fp_check(FP_SEED_PARENT);
	if (bad) { printf("fp: FAIL %ld changed by fork\n", (long)bad); return 1; }
	bad = fp_hold(FP_SEED_PARENT);
	int rc = wait((int)kid);
	if (bad) { printf("fp: FAIL parent lost %ld values\n", (long)bad); return 1; }
	if (rc != 42) {
		printf("fp: FAIL child exit=%d (11=inherit 12=lost)\n", rc);
		return 1;
	}

	/* A new thread must see zeros, not our values. */
	fp_fill(FP_SEED_PARENT);
	long tid = sys_spawn(fp_fresh_worker, 0);
	if (tid < 0) { puts("fp: FAIL spawn"); return 1; }
	if (sys_wait((int)tid) != 0) { puts("fp: FAIL new thread saw old values"); return 1; }

	/* A handler that uses FP must not disturb what it interrupted. */
	struct sigaction sa, old;
	sa.sa_handler = fp_sig_handler; sa.sa_mask = 0; sa.sa_flags = 0;
	if (sys_sigaction(SIGTERM, &sa, &old) < 0) { puts("fp: FAIL sigaction"); return 1; }
	fp_fill(FP_SEED_PARENT);
	sys_kill((int)sys_getpid(), SIGTERM);
	bad = fp_check(FP_SEED_PARENT);
	sys_sigaction(SIGTERM, &old, 0);
	if (bad) { printf("fp: FAIL signal lost %ld values\n", (long)bad); return 1; }

	tid = sys_spawn(fp_sig_first_worker, 0);
	if (tid < 0) { puts("fp: FAIL spawn 2"); return 1; }
	if (sys_wait((int)tid) != 0) { puts("fp: FAIL handler's values leaked out"); return 1; }

	/* longjmp brings back d8..d15. */
	static jmp_buf jb;
	fp_fill(FP_SEED_PARENT);
	uint64_t want = fp_low8();
	if (setjmp(jb) == 0) {
		fp_fill(FP_SEED_CHILD);
		longjmp(jb, 1);
	}
	if (fp_low8() != want) { puts("fp: FAIL longjmp"); return 1; }

	puts("fp: PASS");
	return 0;
}

/* ---- sve (per-thread SVE state, ADR-0004) -------------------------- */

/*
 * As with fp, the compiler leaves these registers alone.
 *
 *   sve_put(buf)  load z0..z31, then p0..p15, then FFR
 *   sve_get(buf)  store them in the same order
 *   sve_len()     bytes in a z register
 */
#define SVE_BUF	(256 * 32 + 32 * 17)	/* for 2048-bit vectors, the widest */
void sve_put(const void *buf);
void sve_get(void *buf);
long sve_len(void);

__asm__ (
"	.arch_extension sve\n"
"	.macro	allz op\n"
"	.irp	n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
"	\\op	z\\n, [x0, #\\n, mul vl]\n"
"	.endr\n"
"	rdvl	x1, #16\n"
"	add	x0, x0, x1, lsl #1\n"
"	.endm\n"
"	.macro	allp op\n"
"	.irp	n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n"
"	\\op	p\\n, [x0, #\\n, mul vl]\n"
"	.endr\n"
"	.endm\n"
"sve_put:\n"
"	allz	ldr\n"
"	ldr	p0, [x0, #16, mul vl]\n"
"	wrffr	p0.b\n"
"	allp	ldr\n"
"	ret\n"
"sve_get:\n"
"	allz	str\n"
"	allp	str\n"
"	rdffr	p0.b\n"
"	str	p0, [x0, #16, mul vl]\n"
"	ldr	p0, [x0]\n"
"	ret\n"
"sve_len:\n"
"	rdvl	x0, #1\n"
"	ret\n"
"	.arch_extension nosve\n"
);

static unsigned char sve_mine[SVE_BUF], sve_other[SVE_BUF], sve_got[SVE_BUF];
static long sve_size;			/* bytes of the buffers in use */

/* Different values everywhere.  FFR must be ones and then zeros. */
static void sve_pattern(unsigned char *b, unsigned seed)
{
	long ffr = sve_len() / 8;
	for (long i = 0; i < sve_size; i++)
		b[i] = (unsigned char)((((unsigned)i + seed) * 40503u) >> 7);
	for (long i = 0; i < ffr; i++)
		b[sve_size - ffr + i] = i <= (long)(seed % (unsigned)ffr) ? 0xff : 0;
}

static int sve_differs(const unsigned char *want)
{
	sve_get(sve_got);
	return memcmp(sve_got, want, (size_t)sve_size) != 0;
}

/* Like fp_hold. */
static int sve_hold(const unsigned char *want)
{
	int bad = 0;
	sve_put(want);
	for (int i = 0; i < 100 && !bad; i++) {
		sys_yield();
		bad = sve_differs(want);
	}
	for (int i = 0; i < 40 && !bad; i++) {
		for (volatile int k = 0; k < 200000; k++)
			;
		bad = sve_differs(want);
	}
	return bad;
}

/* 1 if everything beyond v0..v31 is zero. */
static int sve_upper_zero(void)
{
	long vl = sve_len();
	sve_get(sve_got);
	for (long i = 0; i < sve_size; i++)
		if (sve_got[i] && (i >= 32 * vl || i % vl >= 16)) return 0;
	return 1;
}

/* A new thread uses NEON, and then SVE for the first time. */
static void sve_fresh_worker(long arg)
{
	(void)arg;
	fp_fill(FP_SEED_CHILD);
	int zero = sve_upper_zero();
	sys_exit(zero && !fp_check(FP_SEED_CHILD) ? 0 : 1);
}

static void sve_sig_handler(int sig)
{
	(void)sig;
	sve_put(sve_other);
	sys_yield();
}

/* The handler is the first to use SVE; what it interrupted has NEON values. */
static void sve_sig_first_worker(long arg)
{
	(void)arg;
	struct sigaction sa;
	sa.sa_handler = sve_sig_handler; sa.sa_mask = 0; sa.sa_flags = 0;
	if (sys_sigaction(SIGTERM, &sa, 0) < 0) sys_exit(2);
	fp_fill(FP_SEED_CHILD);
	sys_kill((int)sys_getpid(), SIGTERM);
	if (fp_check(FP_SEED_CHILD)) sys_exit(3);
	sys_exit(sve_upper_zero() ? 0 : 1);
}

static int test_sve(void)
{
	if (!has_sve) { puts("sve: PASS (this CPU has none)"); return 0; }
	sve_size = sve_len() * 32 + sve_len() / 8 * 17;
	sve_pattern(sve_mine, 1);
	sve_pattern(sve_other, 1000);

	sve_put(sve_mine);
	pid_t kid = fork();
	if (kid < 0) { puts("sve: FAIL fork"); return 1; }
	if (kid == 0) {
		if (sve_differs(sve_mine)) _exit(11);
		_exit(sve_hold(sve_other) ? 12 : 42);
	}
	int bad = sve_differs(sve_mine) || sve_hold(sve_mine);
	int rc = wait((int)kid);
	if (bad) { puts("sve: FAIL parent lost its values"); return 1; }
	if (rc != 42) {
		printf("sve: FAIL child exit=%d (11=inherit 12=lost)\n", rc);
		return 1;
	}

	sve_put(sve_mine);
	long tid = sys_spawn(sve_fresh_worker, 0);
	if (tid < 0) { puts("sve: FAIL spawn"); return 1; }
	if (sys_wait((int)tid) != 0) { puts("sve: FAIL first use in a new thread"); return 1; }

	struct sigaction sa, old;
	sa.sa_handler = sve_sig_handler; sa.sa_mask = 0; sa.sa_flags = 0;
	if (sys_sigaction(SIGTERM, &sa, &old) < 0) { puts("sve: FAIL sigaction"); return 1; }
	sve_put(sve_mine);
	sys_kill((int)sys_getpid(), SIGTERM);
	bad = sve_differs(sve_mine);
	sys_sigaction(SIGTERM, &old, 0);
	if (bad) { puts("sve: FAIL signal lost values"); return 1; }

	tid = sys_spawn(sve_sig_first_worker, 0);
	if (tid < 0) { puts("sve: FAIL spawn 2"); return 1; }
	rc = (int)sys_wait((int)tid);
	if (rc != 0) { printf("sve: FAIL handler's first use, exit=%d\n", rc); return 1; }

	printf("sve: PASS (%d-bit vectors)\n", (int)sve_len() * 8);
	return 0;
}

/* ---- cpus (threads of one process on several CPUs) --------------- */

#define CPU_THREADS	4
#define CPU_ROUNDS	60
#define CPU_TURNS	2000

static volatile unsigned cpu_turn;
static volatile uint64_t cpu_sum[CPU_THREADS];
static volatile uint64_t * volatile cpu_page;

/* What stands after `line` in /proc/cpuload. */
static const char *cpu_says(const char *line)
{
	static char text[4096];
	int fd = open("/proc/cpuload", 0), n = 0, r;
	if (fd < 0) return NULL;
	while (n < (int)sizeof(text) - 1
	    && (r = (int)read(fd, text + n, sizeof(text) - 1 - (size_t)n)) > 0) n += r;
	close(fd);
	text[n] = 0;
	const char *p = strstr(text, line);
	return p ? p + strlen(line) : NULL;
}

/* What all CPUs have counted so far. */
static long cpu_counted(const char *line)
{
	const char *p = cpu_says(line);
	return p ? atol(p) : -1;
}

/* How many ms they were in the kernel: the file says it in seconds, "8.05". */
static long cpu_kernel(void)
{
	const char *p = cpu_says("\nkernel time: ");
	if (!p) return -1;
	char *point;
	const long seconds = strtol(p, &point, 10);
	return seconds * 1000 + (*point == '.' ? atol(point + 1) * 10 : 0);
}

static unsigned cpu_count(void)
{
	long n = cpu_counted("cores online: ");
	return n > 0 ? (unsigned)n : 1;
}

static unsigned cpu_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (unsigned)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static uint64_t cpu_work(uint64_t x, unsigned n)
{
	while (n--) x = x * 6364136223846793005u + 1442695040888963407u;
	return x;
}

static void cpu_compute(long me)
{
	cpu_sum[me] = cpu_work((uint64_t)me, 30000000);
	sys_exit(0);
}

/* ---- sigcpu (ADR-0009: signals for a program that makes no system call) -- */

static volatile int busy_ready[CPU_THREADS], busy_caught;

static void busy_forever(long me)
{
	busy_ready[me] = 1;
	for (;;) cpu_sum[0] = cpu_work(1, 1000);
}

static void busy_handler(int sig)
{
	(void)sig;
	fp_fill(77);			/* the handler has registers of its own */
	busy_caught++;
}

/* The handler comes between any two instructions of this.  All registers and
 * flags have to be as before, or the sum is wrong. */
static void busy_sums(long want_sum)
{
	struct sigaction sa = { .sa_handler = busy_handler };
	sys_sigaction(SIGTERM, &sa, 0);
	fp_fill(5);
	busy_ready[0] = 1;
	int bad = 0;
	while (busy_caught < 20)
		if ((long)cpu_work(3, 100000) != want_sum) bad = 1;
	sys_exit(bad ? 1 : fp_check(5) ? 2 : 0);
}

static int test_sigcpu(void)
{
	long tid[CPU_THREADS];
	for (int i = 0; i < CPU_THREADS; i++) {
		busy_ready[i] = 0;
		tid[i] = sys_spawn(busy_forever, i);
	}
	for (int i = 0; i < CPU_THREADS; i++) while (!busy_ready[i]) sys_yield();
	unsigned start = cpu_ms();
	for (int i = 0; i < CPU_THREADS; i++) sys_kill((int)tid[i], i % 2 ? SIGKILL : SIGTERM);
	for (int i = 0; i < CPU_THREADS; i++)
		if (sys_wait((int)tid[i]) != -1) { puts("sigcpu: FAIL not killed"); return 1; }
	unsigned took = cpu_ms() - start;

	busy_ready[0] = busy_caught = 0;
	tid[0] = sys_spawn(busy_sums, (long)cpu_work(3, 100000));
	while (!busy_ready[0]) sys_yield();
	for (int seen = 0; seen < 20; ) {
		sys_kill((int)tid[0], SIGTERM);
		while (busy_caught == seen) sys_yield();
		seen = busy_caught;
	}
	long r = sys_wait((int)tid[0]);
	if (r) { printf("sigcpu: FAIL %s changed\n", r == 1 ? "a register" : "an FP register"); return 1; }
	printf("sigcpu: PASS (%d threads ended in %u ms)\n", CPU_THREADS, took);
	return 0;
}

/* Wait in user mode until it is the turn of `t`. */
static void cpu_wait(unsigned t)
{
	while (__atomic_load_n(&cpu_turn, __ATOMIC_ACQUIRE) != t)
		;
}

static void cpu_pass(unsigned t)
{
	__atomic_store_n(&cpu_turn, t, __ATOMIC_RELEASE);
}

/* The odd turns are ours, up to the one after the last. */
static void cpu_partner(long unused)
{
	(void)unused;
	for (unsigned t = 1; t < 2 * CPU_TURNS; t += 2) {
		cpu_wait(t);
		cpu_pass(t + 1);
	}
	sys_exit(0);
}

static void cpu_page_reader(long unused)
{
	(void)unused;
	int bad = 0;
	for (unsigned t = 1; t < 2 * CPU_ROUNDS; t += 2) {
		cpu_wait(t);
		if (*cpu_page != 0) bad = 1;	/* that of the page before */
		*cpu_page = t;
		cpu_pass(t + 1);
	}
	sys_exit(bad);
}

/* Calculate with integers and FP registers, and go into the kernel and out of
 * it all the time, which moves the thread from one CPU to the next. */
static void cpu_mover(long me)
{
	uint64_t want = cpu_work((uint64_t)me, 50000);
	fp_fill((uint64_t)me << 32);
	for (int i = 0; i < CPU_ROUNDS; i++) {
		if (cpu_work((uint64_t)me, 50000) != want) sys_exit(1);
		if (fp_check((uint64_t)me << 32)) sys_exit(2);
		uint64_t *p = mmap(0, 8192, PROT_READ | PROT_WRITE,
				   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (p == MAP_FAILED) sys_exit(3);
		for (int k = 0; k < 1024; k++) p[k] = want + (uint64_t)k;
		for (int k = 0; k < 1024; k++)
			if (p[k] != want + (uint64_t)k) sys_exit(4);
		munmap(p, 8192);
	}
	sys_exit(0);
}

static int cpu_run(void (*fn)(long), unsigned n)
{
	long tid[CPU_THREADS];
	int bad = 0;
	for (unsigned i = 0; i < n; i++) tid[i] = sys_spawn(fn, (long)i);
	for (unsigned i = 0; i < n; i++) {
		int rc = tid[i] < 0 ? -1 : (int)sys_wait((int)tid[i]);
		if (rc) bad = rc;
	}
	return bad;
}

static int test_cpus(void)
{
	unsigned cpus = cpu_count();
	long switches = cpu_counted("\nthread switches: ");
	long calls = cpu_counted("\nsystem calls: ");
	long interrupts = cpu_counted("\ninterrupts: ");
	int rc = cpu_run(cpu_mover, CPU_THREADS);
	if (rc) {
		printf("cpus: FAIL thread that moves, exit=%d (1=int 2=fp 3=mmap 4=memory)\n", rc);
		return 1;
	}
	/* Those threads were switched and called the kernel, and the timer has
	 * come since the start: /proc/cpuload has to have counted that. */
	if (switches < 0 || cpu_counted("\nthread switches: ") <= switches
	 || calls < 0 || cpu_counted("\nsystem calls: ") <= calls
	 || interrupts <= 0 || cpu_counted("\ninterrupts: ") < interrupts) {
		puts("cpus: FAIL /proc/cpuload does not count switches, system calls and interrupts");
		return 1;
	}
	/* Who reads a file of /proc again and again is in the kernel for a good
	 * part of that time.  The time there only goes up.  A child of fork is
	 * counted as in the kernel until the first clock interrupt, so it can
	 * go back by that much. */
	unsigned t0 = cpu_ms();
	const long first_look = cpu_kernel();
	long kernel = first_look, look = first_look;
	for (; first_look >= 0 && look >= kernel - 20 && cpu_ms() - t0 < 300; look = cpu_kernel())
		if (look > kernel) kernel = look;
	if (first_look < 0 || look < kernel - 20 || kernel - first_look < 75) {
		printf("cpus: FAIL kernel time %ld ms, then %ld, then %ld\n", first_look, kernel, look);
		return 1;
	}
	if (cpus == 1) { puts("cpus: PASS (this machine has one)"); return 0; }

	/* Two threads take turns without the kernel.  On one CPU every turn
	 * would last until the timer. */
	cpu_turn = 0;
	t0 = cpu_ms();
	long tid = sys_spawn(cpu_partner, 0);
	if (tid < 0) { puts("cpus: FAIL spawn"); return 1; }
	for (unsigned t = 0; t < 2 * CPU_TURNS; t += 2) {
		cpu_wait(t);
		cpu_pass(t + 1);
	}
	sys_wait((int)tid);
	unsigned turns = cpu_ms() - t0;
	if (turns > 10000) {
		printf("cpus: FAIL two threads do not run together (%u ms)\n", turns);
		return 1;
	}

	/* A page that goes away has to go away for the other CPU too: it reads
	 * the first word of a page that is a new one, all zeros, every time. */
	uint64_t top = ((uint64_t)sys_brk(0) + 4095) & ~4095ul;
	cpu_turn = 0;
	cpu_page = (volatile uint64_t *)top;
	tid = sys_spawn(cpu_page_reader, 0);
	if (tid < 0) { puts("cpus: FAIL spawn 2"); return 1; }
	for (unsigned t = 0; t < 2 * CPU_ROUNDS; t += 2) {
		cpu_wait(t);
		sys_brk(top);
		sys_brk(top + 4096);
		cpu_pass(t + 1);
	}
	rc = (int)sys_wait((int)tid);
	sys_brk(top);
	if (rc) { puts("cpus: FAIL a CPU still had the old page"); return 1; }

	t0 = cpu_ms();
	cpu_run(cpu_compute, 1);
	unsigned one = cpu_ms() - t0;
	uint64_t first = cpu_sum[0];
	kernel = cpu_kernel();
	t0 = cpu_ms();
	cpu_run(cpu_compute, cpus);
	unsigned all = cpu_ms() - t0;
	kernel = cpu_kernel() - kernel;
	if (cpu_sum[0] != first) { puts("cpus: FAIL wrong sum"); return 1; }
	/* They only compute, so hardly any of that is the kernel's. */
	if (kernel > (long)(all * cpus / 4 + 20)) {
		printf("cpus: FAIL %u CPUs compute for %u ms, and %ld ms of it are the kernel's\n",
		       cpus, all, kernel);
		return 1;
	}
	unsigned speed = one * cpus * 10 / (all ? all : 1);
	printf("cpus: PASS (%u CPUs, together %u.%u times as fast as one)\n",
	       cpus, speed / 10, speed % 10);
	return 0;
}

/* ---- model ------------------------------------------------------ */

/* The number in a line of /proc/meminfo. */
static long meminfo(const char *name)
{
	static char text[4096];
	int fd = open("/proc/meminfo", 0), n = 0, r;
	if (fd < 0) return -1;
	while (n < (int)sizeof(text) - 1
	    && (r = (int)read(fd, text + n, sizeof(text) - 1 - (size_t)n)) > 0) n += r;
	close(fd);
	text[n] = 0;
	const char *p = strstr(text, name);
	return p ? atol(p + strlen(name)) : -1;
}

/* The memory that is free and the memory of the kernel's caches together, in KB, or -1.  A cache that
 * grows takes from the first, and every 15 seconds kmem_reap gives back what the caches do not need,
 * also in the middle of a test (ADR-0024).  The sum stays the same. */
static long free_and_caches(void)
{
	static char text[4096];
	int fd = open("/proc/slabinfo", 0), n = 0, r;
	if (fd < 0) return -1;
	while (n < (int)sizeof(text) - 1
	    && (r = (int)read(fd, text + n, sizeof(text) - 1 - (size_t)n)) > 0) n += r;
	close(fd);
	text[n] = 0;
	const char *p = strstr(text, "  (totals)");	/* behind the number of KB in the last row */
	if (!p) return -1;
	while (p > text && p[-1] != ' ') p--;
	return meminfo("pmm_free_KiB:") + atol(p);
}

/* A number from each page. */
static uint64_t model_sum(const uint64_t *p, uint64_t bytes)
{
	uint64_t sum = 0;
	for (uint64_t i = 0; i < bytes / 8; i += 512) sum = sum * 31 + p[i];
	return sum;
}

/* One request to whoever computes the model: a message that is a control part and nothing
 * else (ADR-0019). */
static int model_send(int fd, const void *req, int len)
{
	struct strbuf ctl = { .len = len, .buf = (void *)req };
	return putmsg(fd, &ctl, NULL, 0);
}

#define MODEL_QUIET_MS	50	/* how long the test waits for what must not come */
#define MODEL_WAIT_MS	60000	/* for an answer that 39 others may be before */

static int model_ms;		/* how long model_next_message waits: one of the two */

/* The next message at this end: how long its control part is, -1 when it has none, and
 * -2 when no message comes in time.  *n_data: how long its data part is, -1 for none. */
static int model_next_message(int fd, void *ctl, int room, int *n_data)
{
	char data[16];
	struct strbuf c = { .maxlen = room, .buf = ctl };
	struct strbuf d = { .maxlen = sizeof(data), .buf = data };
	int flags = 0;
	if (!comes(fd, model_ms) || getmsg(fd, &c, &d, &flags) < 0) return -2;
	if (n_data) *n_data = d.len;
	return c.len;
}

/* The answer to a request.  1: it came, and it is this one. */
static int model_gets(int fd, int error, int best)
{
	struct model_ans a;
	return model_next_message(fd, &a, sizeof(a), NULL) == (int)sizeof(a)
	    && a.error == error && a.best == best;
}

/* One request and its answer.  1: the answer came and says that it worked. */
static int model_ask(int fd, uint32_t op, int at, int n, const int *token, struct model_ans *a)
{
	struct model_req r = { .op = op, .at = at, .n = n };
	if (token) memcpy(r.token, token, sizeof(r.token));
	return model_send(fd, &r, sizeof(r)) == 0
	    && model_next_message(fd, a, sizeof(*a), NULL) == (int)sizeof(*a) && !a->error;
}

/* A score as a whole number that is in the same order: no floating point in this program. */
static int32_t model_score(const struct model_ans *a)
{
	uint32_t bits;
	memcpy(&bits, &a->score, sizeof(bits));
	return bits & 0x80000000u ? -(int32_t)(bits & 0x7fffffffu) : (int32_t)bits;
}

/* Is there a file of this name in /dev?  An open() that fails is written to the console. */
static int model_dev(const char *name)
{
	static char names[2048];
	const size_t len = strlen(name);
	long n = ls("/dev", names, sizeof(names) - 1);
	names[n > 0 ? n : 0] = 0;
	for (const char *p = names; (p = strstr(p, name)) != NULL; p += len)
		if ((p == names || p[-1] == '\n') && (p[len] == '\n' || !p[len])) return 1;
	return 0;
}

static int model_in_proc(const char *file, const char *words)
{
	static char text[8192];
	int fd = open(file, 0), n = 0, r;
	if (fd < 0) return 0;
	while (n < (int)sizeof(text) - 1
	    && (r = (int)read(fd, text + n, sizeof(text) - 1 - (size_t)n)) > 0) n += r;
	close(fd);
	text[n] = 0;
	return strstr(text, words) != NULL;
}

#define MODEL_CLOSES	200	/* streams that are closed with requests on them */
#define MODEL_SLACK	4	/* objects that something else may take meanwhile */

static const int model_tokens[MODEL_TOKENS] = { 2, 105, 2364, 107 };	/* any will do */

/* The test as the one that computes, at the other end of a pipe: the next message there
 * must be this request, as it was sent. */
static int model_sees(int fd, const struct model_req *want)
{
	struct model_req got;
	int n_data = 0;
	return model_next_message(fd, &got, sizeof(got), &n_data) == (int)sizeof(got)
	    && n_data < 0 && !memcmp(&got, want, sizeof(got));
}

static int model_quiet(int fd)
{
	struct model_req got;
	return model_next_message(fd, &got, sizeof(got), NULL) == -2;
}

static int model_says(int fd, int best)
{
	struct model_ans a = { .best = best };
	return model_send(fd, &a, sizeof(a)) == 0;
}

/*
 * The module `model` alone, in every version (ADR-0019).  It is pushed on one end of a pipe,
 * and the test reads at the other end what the module lets through, and answers there as
 * the machine would.  Returns what is wrong, or NULL.
 */
static const char *model_module(void)
{
	const struct model_req read4 = { .op = MODEL_READ, .n = MODEL_TOKENS,
					 .token = { 2, 105, 2364, 107 } };
	const struct model_req next  = { .op = MODEL_NEXT, .at = MODEL_TOKENS - 1 };
	const struct model_req hello = { .op = MODEL_HELLO };
	const struct model_req close_it = { .op = MODEL_CLOSE };	/* not for programs */
	const char *why = NULL;
	char big[200], c = 0;
	int p[2], n_data = 0;

	if (pipe(p) < 0) return "no pipe";
	const int me = p[0], machine = p[1];
	if (ioctl(me, I_PUSH, (long)(unsigned long)"model") < 0) {
		close(me);
		close(machine);
		return "it cannot be pushed";
	}
	model_ms = MODEL_QUIET_MS;
	memset(big, 0, sizeof(big));

	/* 1. Five messages before anything is read: a request, what is no request, a request,
	 *    a plain write, a request.  One request is below at a time, and a wrong message is
	 *    answered when its turn comes, so the answers have the order of the messages. */
	if (model_send(me, &read4, sizeof(read4)) || model_send(me, &close_it, sizeof(close_it))
	 || model_send(me, &next, sizeof(next)) || write(me, "x", 1) != 1
	 || model_send(me, &hello, sizeof(hello)))
		why = "five messages cannot be sent";
	else if (!model_sees(machine, &read4))
		why = "a request does not come through as it was sent";
	else if (!model_quiet(machine))
		why = "a second request is below before the first has its answer";
	else if (!model_says(machine, 111) || !model_gets(me, 0, 111))
		why = "the answer does not come up";
	else if (!model_gets(me, MODEL_EINVAL, 0))
		why = "what is no request gets no answer that says so";
	else if (!model_sees(machine, &next) || !model_quiet(machine))
		why = "the request after a wrong one does not go down, or not alone";
	else if (!model_says(machine, 222) || !model_gets(me, 0, 222)
	      || !model_gets(me, MODEL_EINVAL, 0))
		why = "a plain write is not answered as a wrong request, in its turn";
	else if (!model_sees(machine, &hello) || !model_says(machine, 333)
	      || !model_gets(me, 0, 333) || !model_quiet(me))
		why = "the last of five messages is not answered, or more than five answers come";

	/* 2. Wrong sizes, and a request with data behind it.  Each has its answer at once, the
	 *    one that computes sees none of them, and the file goes on working. */
	if (!why) {
		struct strbuf ctl  = { .len = sizeof(hello), .buf = (void *)&hello };
		struct strbuf data = { .len = 3, .buf = "abc" };
		if (model_send(me, &hello, sizeof(hello) - 1) || !model_gets(me, MODEL_EINVAL, 0)
		 || model_send(me, big, sizeof(big)) || !model_gets(me, MODEL_EINVAL, 0)
		 || putmsg(me, &ctl, &data, 0) || !model_gets(me, MODEL_EINVAL, 0))
			why = "a request of a wrong size, or with data, gets no answer";
		else if (!model_quiet(machine))
			why = "a wrong request went down";
		else if (model_send(me, &hello, sizeof(hello)) || !model_sees(machine, &hello)
		      || !model_says(machine, 444) || !model_gets(me, 0, 444))
			why = "the file does not work after wrong requests";
	}

	/* The most likely tokens are a request too (ADR-0028).  The kind after it is none. */
	if (!why) {
		const struct model_req top = { .op = MODEL_TOP, .at = MODEL_TOKENS - 1, .n = 5 };
		const struct model_req beyond = { .op = MODEL_TOP + 1 };
		if (model_send(me, &top, sizeof(top)) || !model_sees(machine, &top)
		 || !model_says(machine, 555) || !model_gets(me, 0, 555))
			why = "a request for the most likely tokens does not go through";
		else if (model_send(me, &beyond, sizeof(beyond))
		      || !model_gets(me, MODEL_EINVAL, 0) || !model_quiet(machine))
			why = "a kind of request that nobody knows goes down";
	}

	/* 3. What comes from below and is no answer goes up as it is. */
	if (!why && (write(machine, "y", 1) != 1
		  || model_next_message(me, big, sizeof(big), &n_data) != -1 || n_data != 1))
		why = "data from below does not come up";

	/* 4. I_POP takes the module off, and the pipe is a pipe again. */
	if (!why && (ioctl(me, I_POP, 0) < 0 || write(me, "p", 1) != 1
		  || read_in(machine, &c, 1, model_ms) != 1 || c != 'p' || write(machine, "q", 1) != 1
		  || read_in(me, &c, 1, model_ms) != 1 || c != 'q'))
		why = "the pipe does not work after the module was popped";
	close(me);
	close(machine);
	if (why) return why;

	/* 5. A stream is closed with one request below and two that wait on the module.  The
	 *    kernel keeps nothing of it. */
	long before = meminfo("slab_objs_used:");
	for (int i = 0; i < MODEL_CLOSES; i++) {
		if (pipe(p) < 0) return "no pipe for the closes";
		if (ioctl(p[0], I_PUSH, (long)(unsigned long)"model") < 0
		 || model_send(p[0], &read4, sizeof(read4)) || model_send(p[0], &next, sizeof(next))
		 || model_send(p[0], &next, sizeof(next)))
			why = "requests cannot be sent before a close";
		close(p[i & 1]);		/* either end first */
		close(p[!(i & 1)]);
		if (why) return why;
	}
	long after = meminfo("slab_objs_used:");
	if (before < 0 || after > before + MODEL_SLACK) {
		printf("model: %ld objects in use before %d closes, %ld after\n",
		       before, MODEL_CLOSES, after);
		return "a stream that is closed with requests on it keeps memory";
	}
	return NULL;
}

/* Where the machine computes the model, as in the iPhone app, every open file has a text of
 * its own (ADR-0015): what one has the model read must not change what the other gets.  The
 * two take turns here, so each request waits for the other's turn to end.  Returns 0 when
 * that holds. */
static int model_texts(void)
{
	static const int two[MODEL_TOKENS] = { 2, 105, 4368, 107 };
	const int last = MODEL_TOKENS - 1;
	struct model_ans a, b, again;
	int x = open("/dev/model", 2), y = open("/dev/model", 2);
	int bad = x < 0 || y < 0
	       || !model_ask(x, MODEL_HELLO, 0, 0, NULL, &a)
	       || !model_ask(y, MODEL_HELLO, 0, 0, NULL, &b)
	       || !model_ask(x, MODEL_READ, 0, MODEL_TOKENS, model_tokens, &a)
	       || !model_ask(y, MODEL_READ, 0, MODEL_TOKENS, two, &b)
	       || !model_ask(x, MODEL_NEXT, last, 0, NULL, &a)
	       || !model_ask(y, MODEL_NEXT, last, 0, NULL, &b)
	       || !model_ask(x, MODEL_NEXT, last, 0, NULL, &again)
	       || memcmp(&a, &again, sizeof(a))	/* bytes: no floating point in this program */
	       || !memcmp(&a.score, &b.score, sizeof(a.score));
	close(x);
	close(y);
	return bad;
}

#define MODEL_FILES	40	/* open at one time, more than the machine takes requests */
#define MODEL_THREADS	4	/* a thread has 16 open files */
#define MODEL_EACH	(MODEL_FILES / MODEL_THREADS)
#define MODEL_GONE	40	/* files that are closed while the machine computes for them */

static int model_sent;		/* requests that are on their way, of all threads */
static volatile int model_go;	/* 1: all are, read the answers.  2: give up */

/* Opens its files and sends a request on each.  When all threads have done that, it reads
 * the answers, and closes each file when it has its answer.  Ends with the number of
 * answers that say "it worked". */
static void model_many(long unused)
{
	int fd[MODEL_EACH], good = 0;
	struct model_req r = { .op = MODEL_READ, .n = MODEL_TOKENS };
	struct model_ans a;
	(void)unused;
	memcpy(r.token, model_tokens, sizeof(r.token));
	for (int i = 0; i < MODEL_EACH; i++) {
		fd[i] = open("/dev/model", 2);
		if (fd[i] < 0 || model_send(fd[i], &r, sizeof(r))) continue;
		__atomic_fetch_add(&model_sent, 1, __ATOMIC_ACQ_REL);
	}
	while (!model_go) sys_yield();
	for (int i = 0; i < MODEL_EACH; i++) {
		if (fd[i] < 0) continue;
		if (model_go == 1) {
			if (model_next_message(fd[i], &a, sizeof(a), NULL) != (int)sizeof(a))
				model_go = 2;	/* lost: nobody waits a minute for each of the rest */
			else if (!a.error)
				good++;
		}
		close(fd[i]);
	}
	sys_exit(good);
}

/*
 * /dev/model, where a machine computes (ADR-0019): the stream has its two pieces, a wrong
 * request has its answer and the file goes on, nobody is refused, and the driver stands
 * without the module above it.  Returns what is wrong, or NULL.
 */
static const char *model_machine(void)
{
	struct model_ans a, b;
	struct model_req r = { .op = MODEL_READ, .n = MODEL_TOKENS };
	const struct model_req what = { .op = 77 };
	const char *why = NULL;
	char big[200];
	long tid[MODEL_THREADS];
	int good = 0;

	memcpy(r.token, model_tokens, sizeof(r.token));
	memset(big, 0, sizeof(big));
	int fd = open("/dev/model", 2);
	if (fd < 0) return "cannot open /dev/model";
	model_ms = MODEL_WAIT_MS;

	/* 1. The two pieces, and what each of them refuses. */
	if (!model_in_proc("/proc/streams", "strhead -> model -> virtio_model"))
		why = "/proc/streams does not show strhead -> model -> virtio_model";
	else if (mmap(0, 4096, PROT_READ, MAP_SHARED, fd, 0) != MAP_FAILED)
		why = "/dev/model can be mapped";
	else if (model_send(fd, &what, sizeof(what)) || !model_gets(fd, MODEL_EINVAL, 0)
	      || write(fd, "x", 1) != 1 || !model_gets(fd, MODEL_EINVAL, 0))
		why = "a wrong request gets no answer that says so";
	else if (!model_ask(fd, MODEL_HELLO, 0, 0, NULL, &a)
	      || !model_ask(fd, MODEL_READ, 0, MODEL_TOKENS, model_tokens, &a)
	      || !model_ask(fd, MODEL_NEXT, MODEL_TOKENS - 1, 0, NULL, &a))
		why = "after a wrong request the file does not work";

	/* The most likely tokens after a position, one for each request (ADR-0028).  The first
	 * is the token that comes next, no score is higher than the one before it, no token
	 * is there twice, and there are MODEL_LIKELY of them.  What comes next is the same
	 * after they were asked for. */
	if (!why) {
		static int32_t seen[MODEL_LIKELY];
		const struct model_req past = { .op = MODEL_TOP, .at = MODEL_TOKENS - 1,
						.n = MODEL_LIKELY };
		int32_t before = 0;
		for (int i = 0; i < MODEL_LIKELY && !why; i++) {
			if (!model_ask(fd, MODEL_TOP, MODEL_TOKENS - 1, i, NULL, &b))
				why = "the most likely tokens are not answered";
			else if (!i && b.best != a.best)
				why = "the most likely token is not the one that comes next";
			else if (i && model_score(&b) > before)
				why = "the most likely tokens are not in the order of their scores";
			for (int k = 0; k < i && !why; k++)
				if (seen[k] == b.best) why = "a token is twice among the most likely";
			seen[i] = b.best;
			before  = model_score(&b);
		}
		if (why) { }
		else if (model_send(fd, &past, sizeof(past))
		      || model_next_message(fd, &b, sizeof(b), NULL) != (int)sizeof(b) || !b.error)
			why = "the machine names more of the most likely tokens than it has";
		else if (!model_ask(fd, MODEL_NEXT, MODEL_TOKENS - 1, 0, NULL, &b)
		      || memcmp(&a, &b, sizeof(a)))
			why = "after the most likely tokens another token comes next";
	}

	/* 2. Without the module the driver takes what comes.  Three requests at once are three
	 *    answers in their order; a message of a wrong size is dropped, since nobody is
	 *    there to answer it; what the machine does not know, the machine refuses. */
	if (!why) {
		struct model_req nx = { .op = MODEL_NEXT, .at = MODEL_TOKENS - 1 };
		if (ioctl(fd, I_POP, 0) < 0
		 || !model_in_proc("/proc/streams", "strhead -> virtio_model"))
			why = "the module cannot be popped";
		else if (model_send(fd, big, 5) || model_send(fd, big, sizeof(big))
		      || write(fd, "x", 1) != 1
		      || model_send(fd, &r, sizeof(r)) || model_send(fd, &nx, sizeof(nx))
		      || model_send(fd, &nx, sizeof(nx)))
			why = "messages cannot be sent to the driver alone";
		else if (model_next_message(fd, &b, sizeof(b), NULL) != (int)sizeof(b) || b.error
		      || model_next_message(fd, &b, sizeof(b), NULL) != (int)sizeof(b)
		      || memcmp(&a, &b, sizeof(a))
		      || model_next_message(fd, &b, sizeof(b), NULL) != (int)sizeof(b)
		      || memcmp(&a, &b, sizeof(a)))
			why = "the driver alone does not answer three requests in their order";
		else if (model_send(fd, &what, sizeof(what))
		      || model_next_message(fd, &b, sizeof(b), NULL) != (int)sizeof(b) || !b.error)
			why = "the machine takes a request that it does not know";
		else if (ioctl(fd, I_PUSH, (long)(unsigned long)"model") < 0
		      || model_send(fd, &what, sizeof(what)) || !model_gets(fd, MODEL_EINVAL, 0)
		      || !model_ask(fd, MODEL_NEXT, MODEL_TOKENS - 1, 0, NULL, &b)
		      || memcmp(&a, &b, sizeof(a)))
			why = "the module does not work when it is pushed again";
	}
	close(fd);
	if (why) return why;

	/* 3. Two files, two texts (ADR-0015). */
	if (model_texts()) return "two open files do not each have a text of their own";

	/* 4. Files that are closed while the machine computes for them, more of them than
	 *    the machine has texts.  It hears of every close: the next file has a text. */
	for (int i = 0; i < MODEL_GONE; i++) {
		fd = open("/dev/model", 2);
		if (fd < 0) return "cannot open /dev/model again";
		if (!model_ask(fd, MODEL_HELLO, 0, 0, NULL, &a)) why = "no answer before a close";
		else if (model_send(fd, &r, sizeof(r))) why = "no request before a close";
		close(fd);
		if (why) return why;
	}

	/* 5. Forty files open at one time, and a request on each before one answer is read.
	 *    The machine takes 32 requests at a time: the others wait on the driver's queue. */
	model_sent = 0;
	model_go = 0;
	for (int i = 0; i < MODEL_THREADS; i++) tid[i] = sys_spawn(model_many, i);
	int sent = 0;
	for (int waited = 0; sent < MODEL_FILES; waited++) {
		sent = __atomic_load_n(&model_sent, __ATOMIC_ACQUIRE);
		if (waited == 200000) { model_go = 2; break; }
		sys_yield();
	}
	if (!model_go) model_go = 1;
	for (int i = 0; i < MODEL_THREADS; i++)
		if (tid[i] >= 0) good += (int)sys_wait((int)tid[i]);
	if (sent != MODEL_FILES || good != MODEL_FILES) {
		printf("model: of %d files at one time %d sent a request and %d got an answer\n",
		       MODEL_FILES, sent, good);
		return "not every file at one time gets its answer";
	}
	return NULL;
}

/* /dev/weights: two processes map it and read the same, a write ends the one that
 * tries, and all of that costs no memory.  Before it, the module `model`; after it,
 * the machine that computes, where there is one. */
static int test_model(void)
{
	const char *why = model_module();
	if (why) { printf("model: FAIL the module: %s\n", why); return 1; }

	long kb = meminfo("model_KiB:");
	const int weights = model_dev("weights"), machine = model_dev("model");
	if (kb <= 0) {
		if (kb == 0 && !weights && !machine) {
			puts("model: PASS (this version has none)");
			return 0;
		}
		puts("model: FAIL /proc/meminfo and /dev do not agree");
		return 1;
	}
	int fd = weights ? open("/dev/weights", 0) : -1;
	if (fd < 0) { puts("model: FAIL cannot open /dev/weights"); return 1; }
	uint64_t bytes = (uint64_t)kb * 1024;
	char c;
	if (read(fd, &c, 1) != 0) {
		puts("model: FAIL /dev/weights gives something to read");
		return 1;
	}
	if (mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) != MAP_FAILED
	 || mmap(0, bytes + (2 << 20), PROT_READ, MAP_SHARED, fd, 0) != MAP_FAILED) {
		puts("model: FAIL mapped for writing, or past the end");
		return 1;
	}
	long before = 0;
	uint64_t sum = 0;
	for (int round = 0; round < 3; round++) {
		pid_t kid = fork();
		if (kid == 0) {
			volatile uint64_t *p = mmap(0, bytes, PROT_READ, MAP_SHARED, fd, 0);
			if (p == MAP_FAILED || memcmp((const void *)p, "KAPMODEL", 8)) _exit(1);
			sum = model_sum((const void *)p, bytes);
			pid_t grandkid = fork();
			if (grandkid == 0) {
				if (model_sum((const void *)p, bytes) != sum) _exit(1);
				p[1] = 5;	/* ends it */
				_exit(2);
			}
			int rc = wait((int)grandkid);
			_exit(rc == 1 || rc == 2 || model_sum((const void *)p, bytes) != sum
			      ? 1 : 42);
		}
		if (kid < 0 || wait((int)kid) != 42) {
			puts("model: FAIL in the child or its child");
			return 1;
		}
		long now = meminfo("pmm_free_KiB:");
		if (round == 0) before = now;	/* the first round fills caches */
		else if (now != before) {
			printf("model: FAIL free memory was %ld KB, is %ld\n", before, now);
			return 1;
		}
	}
	/* Here as well: the same as in the child, seen through another map. */
	const void *p = mmap(0, bytes, PROT_READ, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED) { puts("model: FAIL mmap"); return 1; }
	close(fd);
	if (machine && (why = model_machine()) != NULL) {
		printf("model: FAIL the machine: %s\n", why);
		return 1;
	}
	printf("model: PASS (%ld MB, sum %lx%s)\n", kb / 1024, (unsigned long)model_sum(p, bytes),
	       machine ? ", 40 files at the machine" : "");
	return 0;
}

/* ---- mknod (device files with any numbers; ADR-0018) --------------- */

/* What the test does with a file that opened. */
enum { JUST_CLOSE, WRITE, READ_BLOCK };

/* The 24 files of the trial that ADR-0018 tells of.  The last two hurt the
 * kernel then: after a write to terminal 9 and its close the kernel stopped
 * with a fault, and after the open of a clone file of the terminal driver the
 * console took no more commands.  Both have to be refused now, and after each
 * of the 24 the test has to go on. */
static const struct devtry {
	const char *name;
	char        kind;		/* c or b */
	unsigned    driver, device;
	int         opens;		/* 1: the open has to work.  0: it has to fail. */
	int         then;
} devtries[] = {
	{ "null5",   'c',  2,  5, 1, WRITE },		/* null does not look at the number */
	{ "nullc",   'c', 30,  2, 0, 0 },		/* null takes no clone opens */
	{ "cons1",   'c',  3,  1, 1, WRITE },
	{ "consc",   'c', 30,  3, 0, 0 },		/* nor does the console */
	{ "klog0",   'c',  4,  0, 1, WRITE },
	{ "loop0",   'c',  1,  0, 1, WRITE },
	{ "ksyms0",  'c', 27,  0, 1, WRITE },
	{ "ps0",     'c',  8,  0, 1, WRITE },
	/* Device 0 of tcp can be the connection of another program, which
	 * this open then shares, as on Unix.  So nothing is written to it. */
	{ "tcp0",    'c', 19,  0, 1, JUST_CLOSE },
	{ "clone0",  'c', 30,  0, 0, 0 },		/* no driver 0 */
	{ "clone99", 'c', 30, 99, 0, 0 },		/* no driver 99 */
	{ "clonec",  'c', 30, 30, 0, 0 },		/* a clone file of clone */
	{ "fbconc",  'c', 30,  7, 0, 0 },		/* no clone opens, or no such driver */
	{ "dl9",     'c', 29,  9, 0, 0 },		/* no interface 9, or no network card */
	{ "dlc",     'c', 30, 29, 0, 0 },		/* an interface is named by its file */
	{ "ram0",    'b',  1,  0, 1, READ_BLOCK },
	{ "ram9",    'b',  1,  9, 0, 0 },		/* the driver has one disk */
	{ "rd9",     'b',  3,  9, 0, 0 },		/* and this one has two */
	/* delay and upper are modules that have a driver's number too.  delay
	 * keeps a message for its service routine, and the close comes before
	 * the kernel runs that.  The queue is taken off the kernel's list
	 * first (ADR-0023), so the test does not wait before it closes. */
	{ "delay",   'c',  6,  0, 1, WRITE },
	{ "upper",   'c',  5,  0, 1, WRITE },
	{ "upperc",  'c', 30,  5, 0, 0 },
	{ "tty9",    'c', 14,  9, 0, 0 },		/* there are the terminals 0 to 7 */
	{ "ttyc",    'c', 30, 14, 0, 0 },		/* a terminal is named by its file */
};

/* How many names a directory has, or -1. */
static int names_in(const char *dir)
{
	static char names[8192];
	long n = ls(dir, names, sizeof(names) - 1);
	int count = 0;
	if (n < 0) return -1;
	for (long i = 0; i < n; i++)
		if (names[i] == '\n') count++;
	return count;
}

static int test_mknod(void)
{
	char path[64], block[512];
	int wrong = 0, opened = 0, refused = 0;
	int before = names_in("/dev");

	for (unsigned i = 0; i < sizeof(devtries) / sizeof(devtries[0]); i++) {
		const struct devtry *t = &devtries[i];
		snprintf(path, sizeof(path), "/dev/t-%s", t->name);
		if (mknod(path, t->kind == 'c' ? S_IFCHR : S_IFBLK,
			  makedev(t->driver, t->device)) < 0) {
			printf("mknod: FAIL cannot make %s\n", path); wrong = 1;
			continue;
		}
		int fd = open(path, 2);
		if ((fd >= 0) != t->opens) {
			printf("mknod: FAIL %s (%c %u, %u) %s\n", path, t->kind, t->driver,
			       t->device, t->opens ? "does not open" : "opens");
			wrong = 1;
		}
		if (fd >= 0) {
			opened++;
			if (t->then == WRITE)
				(void)write(fd, " \n", 2);
			if (t->then == READ_BLOCK && read(fd, block, sizeof(block)) != sizeof(block)) {
				printf("mknod: FAIL %s gives no block\n", path); wrong = 1;
			}
			close(fd);
		} else {
			refused++;
		}
		if (unlink(path) < 0) {
			printf("mknod: FAIL cannot remove %s\n", path); wrong = 1;
		}
	}

	/* What mknod itself refuses. */
	if (mknod("/home/t-null", S_IFCHR, makedev(2, 0)) == 0) {
		puts("mknod: FAIL a device file outside /dev"); wrong = 1;
		unlink("/home/t-null");
	}
	if (mknod("/dev/null", S_IFCHR, makedev(2, 0)) == 0) {
		puts("mknod: FAIL a name that is taken"); wrong = 1;
	}
	if (mknod("/dev/t-kind", 0, makedev(2, 0)) == 0) {
		puts("mknod: FAIL a file of no kind"); wrong = 1;
		unlink("/dev/t-kind");
	}
	if (mknod("/dev/t-a-name-that-has-28-letters", S_IFCHR, makedev(2, 0)) == 0) {
		puts("mknod: FAIL a name of 28 letters"); wrong = 1;
		unlink("/dev/t-a-name-that-has-28-letters");
	}
	if (unlink("/dev/t-nothing") == 0) {
		puts("mknod: FAIL removed a name that is not there"); wrong = 1;
	}

	/* A second name for /dev/tcp opens what /dev/tcp opens: a connection
	 * between the two carries data both ways. */
	if (mknod("/dev/t-tcp", S_IFCHR, makedev(30, 19)) < 0
	    || tcp_roundtrip("mknod", "/dev/tcp", "/dev/t-tcp", 23457)) {
		puts("mknod: FAIL a second name for /dev/tcp"); wrong = 1;
	}
	unlink("/dev/t-tcp");

	/* A device that is open stays open when its name goes. */
	int loop = mknod("/dev/t-loop", S_IFCHR, makedev(30, 1)) < 0 ? -1 : open("/dev/t-loop", 2);
	if (loop < 0 || unlink("/dev/t-loop") < 0) {
		puts("mknod: FAIL a second name for /dev/loop"); wrong = 1;
	} else {
		char back[2] = "";
		if (write(loop, "ok", 2) != 2 || read_in(loop, back, 2, 1000) != 2 || memcmp(back, "ok", 2)) {
			puts("mknod: FAIL the device went with its name"); wrong = 1;
		}
	}
	if (loop >= 0) close(loop);

	/* A file of the kernel's own can go, and strsetup -i brings it back. */
	const char *const argv[] = { "strsetup", "-i", NULL };
	int udp = -1, made = -1;
	if (unlink("/dev/udp") < 0 || (udp = open("/dev/udp", 2)) >= 0) {
		puts("mknod: FAIL /dev/udp is not removed"); wrong = 1;
	}
	if (udp >= 0) close(udp);
	if ((made = execve("/bin/strsetup", argv)) < 0 || wait(made) != 0
	    || (udp = open("/dev/udp", 2)) < 0 || udp_bind(udp, 23002) < 0) {
		puts("mknod: FAIL strsetup -i does not bring /dev/udp back"); wrong = 1;
	}
	if (udp >= 0) close(udp);

	if (names_in("/dev") != before) {
		printf("mknod: FAIL /dev had %d names and has %d\n", before, names_in("/dev"));
		wrong = 1;
	}
	if (wrong) return 1;
	printf("mknod: PASS (%d of %d files opened, %d refused)\n", opened, opened + refused, refused);
	return 0;
}

/* ---- tid: the numbers of threads (ADR-0020) --------------------- */

#define TID_OTHERS	1000	/* programs that come and go while an end is kept */
#define TID_SLEEPERS	30	/* threads of a helper; a program gets 31 in its life */
#define TID_HELPERS	12
#define TID_TABLE	256	/* KSCHED_NTHREAD in uts/os/proc/sched.c */

struct tid_report {
	int made, refused;
	int tids[TID_SLEEPERS];
};

/* How many threads there are: the numbers that kill() finds, and the first thread of the
 * kernel, which has number 0 and cannot be asked for. */
static int tid_alive(void)
{
	int n = 1;
	for (int t = 1; t < 30000; t++)
		if (sys_kill(t, 0) == 0) n++;
	return n;
}

static int tid_value(int tid) { return 1 + tid % 97; }

static void tid_told(int sig) { (void)sig; _exit(5); }

/* Wait here until SIGTERM comes, and end with 5 then. */
static void tid_until_told(void)
{
	struct sigaction sa = { .sa_handler = tid_told };
	sys_sigaction(SIGTERM, &sa, 0);
}

/* A thread of a helper: it is there until the first thread of its program has ended, and
 * ends with a value that follows from its own number. */
static void tid_sleeper(long first)
{
	(void)sys_wait((int)first);
	sys_exit(tid_value((int)getpid()));
}

/* Not a test: `test fill N` is a helper of test tid.  It starts as many threads as kappara
 * gives it, writes into file N how many and which, and is there until SIGTERM comes. */
__attribute__((noreturn)) static void tid_fill(int out)
{
	struct tid_report r;
	memset(&r, 0, sizeof(r));
	tid_until_told();
	while (r.made < TID_SLEEPERS) {
		long t = sys_spawn(tid_sleeper, (long)getpid());
		if (t < 0) { r.refused = 1; break; }
		r.tids[r.made++] = (int)t;
	}
	(void)write(out, &r, sizeof(r));
	for (;;) sys_sigsuspend(0);
}

static int tid_read(int fd, void *to, size_t size)
{
	size_t got = 0;
	long k;
	while (got < size && (k = read(fd, (char *)to + got, size - got)) > 0) got += (size_t)k;
	return got == size ? 0 : -1;
}

static int test_tid(void)
{
	static struct tid_report reports[TID_HELPERS];
	int helpers[TID_HELPERS], n_helpers = 0, sleepers = 0, wrong = 0, rc, p[2];
	char c;

	/* A number that kappara does not know: wait and kill say -1.  The number of a program
	 * that has ended and was asked for is such a number. */
	pid_t kid = fork();
	if (kid == 0) _exit(3);
	if (kid < 0 || (rc = wait((int)kid)) != 3) {
		printf("tid: FAIL a program ended with 3, and wait says %d\n", kid < 0 ? -1 : rc);
		return 1;
	}
	if ((rc = wait((int)kid)) != -1 || sys_kill((int)kid, 0) != -1) {
		printf("tid: FAIL after its end was asked for, wait says %d and kill %ld\n",
		       rc, sys_kill((int)kid, 0));
		return 1;
	}

	/* An end is kept until it is asked for, however many programs come and go.  Their
	 * numbers go far above the 255 at which kappara lost its threads before. */
	pid_t first = fork(), low = 0, high = 0;
	if (first == 0) _exit(7);
	if (first < 0) { puts("tid: FAIL fork"); return 1; }
	for (int i = 0; i < TID_OTHERS; i++) {
		int want = 1 + i % 100;
		kid = fork();
		if (kid == 0) _exit(want);
		if (kid < 0 || (rc = wait((int)kid)) != want) {
			printf("tid: FAIL program %d (number %d) ended with %d, and wait says %d\n",
			       i, (int)kid, want, kid < 0 ? -1 : rc);
			return 1;
		}
		if (!i) low = kid;
		high = kid;
	}
	if ((rc = wait((int)first)) != 7) {
		printf("tid: FAIL a program ended with 7; after %d others wait says %d\n", TID_OTHERS, rc);
		return 1;
	}

	/* As many threads at one time as kappara has places for.  One program that waits for a
	 * signal, and helpers with TID_SLEEPERS threads each, until a start is refused. */
	int before = tid_alive();
	if (pipe(p) < 0) { puts("tid: FAIL pipe"); return 1; }
	pid_t one = fork();
	if (one == 0) {
		tid_until_told();
		(void)write(p[1], "r", 1);
		for (;;) sys_sigsuspend(0);
	}
	if (one < 0 || read(p[0], &c, 1) != 1) { puts("tid: FAIL the program that waits"); return 1; }

	int full = 0;
	while (!full && n_helpers < TID_HELPERS) {
		char fd[12];
		const char *const argv[] = { "test", "fill", fd, NULL };
		snprintf(fd, sizeof(fd), "%d", p[1]);
		int h = execve("/usr/bin/test", argv);
		if (h < 0) { full = 1; break; }
		struct tid_report *r = &reports[n_helpers];
		helpers[n_helpers++] = h;
		if (tid_read(p[0], r, sizeof(*r)) < 0) { puts("tid: FAIL a helper said nothing"); wrong = 1; break; }
		sleepers += r->made;
		full = r->refused;
	}
	int most = tid_alive();
	if (!wrong && (!full || most != TID_TABLE)) {
		printf("tid: FAIL %d threads are there%s, and not %d\n", most,
		       full ? " when a start is refused" : " and no start is refused", TID_TABLE);
		wrong = 1;
	}

	/* A start that is refused leaves nothing behind: the memory stays the same.  The look before
	 * them is not used, because the first one of all makes a cache bigger while it counts. */
	long free1 = 0, free3 = 0;
	(void)free_and_caches();
	for (int i = 0; i < 3 && !wrong; i++) {
		kid = fork();
		if (kid == 0) _exit(0);
		if (kid > 0) {
			(void)wait((int)kid);
			puts("tid: FAIL fork starts a program when all places are taken");
			wrong = 1;
		}
		if (i == 0) free1 = free_and_caches();
		if (i == 2) free3 = free_and_caches();
	}
	if (!wrong && free1 != free3) {
		printf("tid: FAIL a refused fork takes memory: %ld KB free, then %ld KB\n", free1, free3);
		wrong = 1;
	}

	/* One thread ends, and a start works again. */
	if (sys_kill((int)one, SIGTERM) < 0 || (rc = wait((int)one)) != 5) {
		printf("tid: FAIL the program that waits ended with %d and not 5\n", rc);
		wrong = 1;
	}
	if (!wrong) {
		kid = fork();
		if (kid == 0) _exit(9);
		if (kid < 0 || (rc = wait((int)kid)) != 9) {
			printf("tid: FAIL after one thread ended, fork says %d and wait %d\n",
			       (int)kid, kid < 0 ? -1 : rc);
			wrong = 1;
		}
	}

	/* The helpers end, their threads after them.  Every one of them left its end, all are
	 * kept at the same time, and each is what its thread ended with. */
	for (int i = 0; i < n_helpers; i++) sys_kill(helpers[i], SIGTERM);
	for (int i = 0; i < n_helpers; i++) {
		(void)wait(helpers[i]);	/* 5, or -1 when one of its threads asked first */
		for (int k = 0; k < reports[i].made; k++) {
			int t = reports[i].tids[k];
			if ((rc = wait(t)) != tid_value(t) && !wrong) {
				printf("tid: FAIL thread %d ended with %d, and wait says %d\n",
				       t, tid_value(t), rc);
				wrong = 1;
			}
		}
	}
	close(p[0]);
	close(p[1]);
	int after = tid_alive();
	if (!wrong && after != before) {
		printf("tid: FAIL %d threads were there before and %d are there after\n", before, after);
		wrong = 1;
	}
	if (wrong) return 1;
	printf("tid: PASS (%d programs with the numbers %d to %d; %d threads at one time, %d of them here)\n",
	       TID_OTHERS, (int)low, (int)high, most, sleepers + n_helpers + 1);
	return 0;
}

/* ---- push (a module goes on a stream and off again; ADR-0023) ------- */

#define PUSH_ROUNDS	200	/* closes, and as many pops, of a module with a service routine */
#define PUSH_LDTERM	1000	/* times that ldterm goes on and off */
#define PUSH_SLACK	4	/* objects that something else may take meanwhile */

static long push_name(const char *name)
{
	return (long)(unsigned long)name;
}

/* /dev/loop with the module delay on it and a byte that delay has given to its
 * service routine. */
static int push_waiting(void)
{
	int fd = open("/dev/loop", 2);
	if (fd < 0) return -1;
	if (ioctl(fd, I_PUSH, push_name("delay")) < 0 || write(fd, "x", 1) != 1) {
		close(fd);
		return -1;
	}
	return fd;
}

/* A queue went while it waited for its service routine.  `behind` is a stream
 * of push_waiting too, and its queue came on the list after that one.  Now two
 * pipes take the memory of the queues that went, and the kernel clears it for
 * them.  When one of those is still on the list, the list ends there, and the
 * queue behind it never has its turn.  So the byte must come back that waits
 * in it.  sys_yield runs the list, as a clock tick does. */
static int push_behind(int behind)
{
	int a[2], b[2], ok = 0;
	char back = 0;

	if (pipe(a) == 0) {
		if (pipe(b) == 0) {
			sys_yield();
			ok = read_in(behind, &back, 1, 1000) == 1 && back == 'x';
			close(b[0]); close(b[1]);
		}
		close(a[0]); close(a[1]);
	}
	close(behind);
	return ok;
}

/* The loop driver sends a byte back.  `first` is a byte that may come before
 * it, or 0: one that was written earlier and was through a module before the
 * module went.  *n_first counts the times that it came. */
static int push_echo(int fd, char c, char first, int *n_first)
{
	char back = 0;
	if (write(fd, &c, 1) != 1 || read_in(fd, &back, 1, 1000) != 1) return 0;
	if (first && back == first) {
		(*n_first)++;
		if (read_in(fd, &back, 1, 1000) != 1) return 0;
	}
	return back == c;
}

/* How long a byte needs through delay and back, in us: the middle one of 21, because the
 * computer under us may be busy.  -1 when it does not come back. */
static long push_quick(void)
{
	long took[21];
	const int n = sizeof took / sizeof took[0];
	int fd = open("/dev/loop", 2), ok = fd >= 0 && ioctl(fd, I_PUSH, push_name("delay")) == 0;

	for (int i = 0; ok && i < n; i++) {
		struct timespec a, b;
		clock_gettime(CLOCK_MONOTONIC, &a);
		ok = push_echo(fd, 'q', 0, NULL);
		clock_gettime(CLOCK_MONOTONIC, &b);
		const long us = (b.tv_sec - a.tv_sec) * 1000000 + (b.tv_nsec - a.tv_nsec) / 1000;
		int k = i;
		for (; k > 0 && took[k - 1] > us; k--) took[k] = took[k - 1];
		took[k] = us;
	}
	if (fd >= 0) close(fd);
	return ok ? took[n / 2] : -1;
}

static const char *push_waits(void);	/* a module goes or comes, and messages or a writer wait */

static int test_push(void)
{
	int p[2], fd = -1, behind, wrong = 0, through = 0;
	long before, after, ld_before, ld_after;

	/* 0. A service routine runs before a program goes on, not at the next clock tick, which
	 *    is up to 10 ms away (ADR-0044). */
	const long quick = push_quick();
	if (quick < 0 || quick >= 1000) {
		printf("push: FAIL a byte needs %ld us through a module with a service routine\n", quick);
		return 1;
	}

	/* 1. A stream with such a module is closed.  Before ADR-0023 the freed
	 *    queue could stay on the kernel's list, and the kernel stopped when
	 *    it ran the list. */
	for (int i = 0; i < PUSH_ROUNDS && !wrong; i++) {
		fd = push_waiting();
		behind = push_waiting();
		if (fd < 0 || behind < 0) {
			puts("push: FAIL cannot push delay on /dev/loop"); wrong = 1;
			break;
		}
		close(fd);
		if (!push_behind(behind)) {
			puts("push: FAIL a stream was closed, and a queue that waited behind its queue "
			     "had no turn"); wrong = 1;
		}
	}

	/* 2. The same with I_POP in place of the close.  The stream has to
	 *    work afterwards.
	 *
	 *    Before the write returns, delay's service routine has passed the
	 *    x on and the loop driver has sent it back.  So it is at the stream
	 *    head before the module goes, and comes first, before the y. */
	for (int i = 0; i < PUSH_ROUNDS && !wrong; i++) {
		fd = push_waiting();
		behind = push_waiting();
		if (fd < 0 || behind < 0) {
			puts("push: FAIL cannot push delay on /dev/loop"); wrong = 1;
			break;
		}
		if (ioctl(fd, I_POP, 0) < 0) { puts("push: FAIL I_POP of delay"); wrong = 1; }
		if (!push_behind(behind) && !wrong) {
			puts("push: FAIL a module was popped, and a queue that waited behind its queue "
			     "had no turn"); wrong = 1;
		}
		if (!wrong && !push_echo(fd, 'y', 'x', &through)) {
			puts("push: FAIL the stream does not work after I_POP"); wrong = 1;
		}
		close(fd);
	}
	if (!wrong && through != PUSH_ROUNDS) {
		printf("push: FAIL in %d of %d pops the byte was not through the module when write returned\n",
		       PUSH_ROUNDS - through, PUSH_ROUNDS);
		wrong = 1;
	}
	if (wrong) return 1;

	/* 2b. The same, and this time messages wait: the pipe behind the module is
	 *     full.  And a writer that sleeps for room, when the module goes or
	 *     another one comes (ADR-0044). */
	const char *bad = push_waits();
	if (bad) {
		printf("push: FAIL %s\n", bad);
		return 1;
	}

	/* 3. ldterm keeps memory for each stream that it is on.  After it
	 *    went on and off 1000 times the kernel has as much in use as
	 *    before.  Before, I_POP did not call a module's close routine. */
	fd = open("/dev/loop", 2);
	if (fd < 0) { puts("push: FAIL cannot open /dev/loop"); wrong = 1; }
	ld_before = meminfo("slab_objs_used:");
	for (int i = 0; i < PUSH_LDTERM && !wrong; i++)
		if (ioctl(fd, I_PUSH, push_name("ldterm")) < 0 || ioctl(fd, I_POP, 0) < 0) {
			printf("push: FAIL ldterm on and off, time %d\n", i); wrong = 1;
		}
	ld_after = meminfo("slab_objs_used:");
	if (!wrong && (ld_before < 0 || ld_after > ld_before + PUSH_SLACK)) {
		printf("push: FAIL %ld objects in use before ldterm went on and off, %ld after\n",
		       ld_before, ld_after);
		wrong = 1;
	}

	/* 4. A module that says no.  The terminal driver can be named in a
	 *    push like a module, and its open routine refuses, because it
	 *    finds no terminal (the kernel says "tty: qopen with no sd
	 *    backref").  I_PUSH has to answer -1, nothing may be kept, and
	 *    the stream works as before.  Then I_POP: there is no module, and
	 *    the driver must stay. */
	before = meminfo("slab_objs_used:");
	if (!wrong && ioctl(fd, I_PUSH, push_name("tty")) != -1) {
		puts("push: FAIL a module that says no at its open is on the stream"); wrong = 1;
	}
	after = meminfo("slab_objs_used:");
	if (!wrong && after > before + PUSH_SLACK) {
		printf("push: FAIL a refused push keeps memory: %ld objects before, %ld after\n",
		       before, after);
		wrong = 1;
	}
	if (!wrong && !push_echo(fd, 'z', 0, NULL)) {
		puts("push: FAIL the stream does not work after a refused push"); wrong = 1;
	}
	if (!wrong && ioctl(fd, I_POP, 0) != -1) {
		puts("push: FAIL I_POP takes the driver off"); wrong = 1;
	}
	if (!wrong && !push_echo(fd, 'z', 0, NULL)) {
		puts("push: FAIL the stream does not work after a refused I_POP"); wrong = 1;
	}
	if (fd >= 0) close(fd);

	/* 5. A pipe whose reading end is closed.  Before, the writing end
	 *    went on pointing at the queues of the closed end, and the write
	 *    stopped the kernel.  It has to answer -1, and SIGPIPE would end
	 *    this program (ADR-0037). */
	struct sigaction ign = { .sa_handler = SIG_IGN_PTR }, old;
	sys_sigaction(SIGPIPE, &ign, &old);
	if (!wrong && pipe(p) == 0) {
		close(p[0]);
		for (int k = 0; k < 3 && !wrong; k++)
			if (write(p[1], "12345678", 8) != -1) {
				puts("push: FAIL a write into a pipe that nobody reads does not answer -1");
				wrong = 1;
			}
		close(p[1]);
	}

	/* 6. A module on one end of a pipe.  The other end cannot take it
	 *    off, and it goes with its own end. */
	if (!wrong && pipe(p) == 0) {
		if (ioctl(p[0], I_PUSH, push_name("delay")) < 0) {
			puts("push: FAIL cannot push delay on a pipe"); wrong = 1;
		}
		if (!wrong && ioctl(p[1], I_POP, 0) != -1) {
			puts("push: FAIL one end of a pipe takes off the module of the other"); wrong = 1;
		}
		if (!wrong && write(p[1], "x", 1) != 1) {
			puts("push: FAIL a write into a pipe with delay on its reading end"); wrong = 1;
		}
		behind = push_waiting();
		close(p[0]);
		if (!push_behind(behind) && !wrong) {
			puts("push: FAIL an end of a pipe was closed, and a queue that waited behind "
			     "its queue had no turn"); wrong = 1;
		}
		if (!wrong && write(p[1], "x", 1) != -1) {
			puts("push: FAIL a write after the end with the module closed does not answer -1");
			wrong = 1;
		}
		close(p[1]);
	}
	sys_sigaction(SIGPIPE, &old, 0);

	if (wrong) return 1;
	printf("push: PASS (a byte is through a module with a service routine and back in %ld us; %d closes "
	       "and %d pops of one; ldterm on and off %d times, %ld objects before and %ld after; a "
	       "refused push; two pipes)\n",
	       quick, PUSH_ROUNDS, PUSH_ROUNDS, PUSH_LDTERM, ld_before, ld_after);
	return 0;
}

/* ---- munmap (the addresses of mmap come back; ADR-0021) ------------- */

#define MAP_PAGE	4096ul
#define MAP_BLOCK	(64 * MAP_PAGE)		/* 256 KB */
#define MAP_PART	(16 * MAP_PAGE)
#define MAP_ROUNDS	10000
#define MAP_FILLERS	256
/* What the free memory may differ by when nothing was lost: a cache of the kernel
 * that grew by some pages meanwhile. */
#define MAP_SLACK_KB	64

static uint8_t *map_take(size_t n)
{
	void *p = mmap(0, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	return p == MAP_FAILED ? 0 : p;
}

static int map_all(const uint8_t *p, size_t n, uint8_t v)
{
	for (size_t i = 0; i < n; i++)
		if (p[i] != v) return 0;
	return 1;
}

/* Not enough memory: mmap says no, and neither memory nor addresses are lost.  One
 * program has 128 MB of addresses, so on a machine with much free memory it cannot ask
 * for more than there is, not even while a second program holds 120 MB.  Then this is
 * not tried.  Returns 0: as it has to be, 1: wrong, 2: not tried.
 *
 * The call asks for more than is free, and kappara says no before it takes a page.  The
 * other case, memory that runs out in the middle of the call, is not in this test: it
 * uses up all memory once, and after that kappara can make no kernel stack for a new
 * thread (pmm_alloc_run).  It was tried by hand when this was built. */
static int map_without_memory(long *free_mb)
{
	long kb = meminfo("pmm_free_KiB:");
	*free_mb = kb >> 10;
	if (kb <= 0 || kb > 224l << 10) return 2;

	/* A second program holds memory until 64 MB are left. */
	long hold_kb = kb > 72l << 10 ? kb - (64l << 10) : 0;
	if (hold_kb > 120l << 10) hold_kb = 120l << 10;
	int up[2], down[2];
	pid_t holder = 0;
	char c = 'n';
	if (hold_kb) {
		if (pipe(up) < 0 || pipe(down) < 0) { puts("munmap: FAIL pipe"); return 1; }
		holder = fork();
		if (holder == 0) {
			c = map_take((size_t)hold_kb << 10) ? 'y' : 'n';
			close(up[0]); close(down[1]);
			(void)write(up[1], &c, 1);
			(void)read(down[0], &c, 1);	/* until the parent closes its end */
			_exit(0);
		}
		close(up[1]); close(down[0]);
		if (holder < 0 || read(up[0], &c, 1) != 1 || c != 'y') {
			close(up[0]); close(down[1]);
			if (holder > 0) (void)wait((int)holder);
			printf("munmap: FAIL a second program did not get %ld MB of %ld MB\n",
			       hold_kb >> 10, kb >> 10);
			return 1;
		}
	}

	long before = meminfo("pmm_free_KiB:");
	size_t ask = ((size_t)before << 10) + (16ul << 20);
	uint8_t *lo = map_take(MAP_BLOCK), *no, *lo2;
	if (lo) munmap(lo, MAP_BLOCK);
	no = map_take(ask);
	long after = meminfo("pmm_free_KiB:");
	lo2 = map_take(MAP_BLOCK);
	if (lo2) munmap(lo2, MAP_BLOCK);
	if (no) munmap(no, ask);
	if (holder > 0) {
		close(up[0]); close(down[1]);
		(void)wait((int)holder);
	}

	if (no) {
		printf("munmap: FAIL mmap gave %lu MB when %ld MB were free\n",
		       (unsigned long)(ask >> 20), before >> 10);
		return 1;
	}
	if (after < before - MAP_SLACK_KB) {
		printf("munmap: FAIL an mmap that was refused kept memory: %ld KB free before "
		       "and %ld after\n", before, after);
		return 1;
	}
	if (!lo || lo2 != lo) {
		printf("munmap: FAIL an mmap that was refused kept addresses: a block was at "
		       "%lx before and is at %lx after\n", (unsigned long)lo, (unsigned long)lo2);
		return 1;
	}
	return 0;
}

static int test_munmap(void)
{
	/* 1. Three blocks, and the middle one is given back: the next block of that size
	 *    gets its addresses.  Each block took the lowest stretch that was long enough,
	 *    so nothing below the middle one has room for it. */
	uint8_t *a = map_take(MAP_BLOCK), *b = map_take(MAP_BLOCK), *c = map_take(MAP_BLOCK);
	if (!a || !b || !c) { puts("munmap: FAIL no three blocks"); return 1; }
	memset(a, 0xA1, MAP_BLOCK);
	memset(b, 0xB2, MAP_BLOCK);
	memset(c, 0xC3, MAP_BLOCK);
	if (munmap(b, MAP_BLOCK) < 0) { puts("munmap: FAIL munmap of the middle block"); return 1; }

	/* A child has the note of its parent, and from then on one of its own. */
	pid_t kid = fork();
	if (kid == 0) {
		uint8_t *d = map_take(MAP_BLOCK);
		if (d != b) _exit(11);
		if (!map_all(d, MAP_BLOCK, 0)) _exit(12);
		if (!map_all(a, MAP_BLOCK, 0xA1) || !map_all(c, MAP_BLOCK, 0xC3)) _exit(13);
		if (munmap(a, MAP_BLOCK) < 0) _exit(14);
		if (map_take(MAP_BLOCK) != a) _exit(15);
		_exit(0);
	}
	int rc = kid > 0 ? wait((int)kid) : -1;
	if (rc) {
		printf("munmap: FAIL the child ended with %d (11: its next block is not where the "
		       "middle one was, 12: it is not empty, 13: the other two changed, 14: munmap, "
		       "15: what the child gave back does not come back)\n", rc);
		return 1;
	}
	uint8_t *d = map_take(MAP_BLOCK);
	if (d != b) {
		printf("munmap: FAIL the middle block was at %lx, and the next block is at %lx\n",
		       (unsigned long)b, (unsigned long)d);
		return 1;
	}
	if (!map_all(d, MAP_BLOCK, 0) || !map_all(a, MAP_BLOCK, 0xA1) || !map_all(c, MAP_BLOCK, 0xC3)) {
		puts("munmap: FAIL the block that came back is not empty, or the other two changed");
		return 1;
	}

	/* An address in the middle of a page is refused, as in System V, and takes nothing. */
	if (munmap(a + 1, MAP_PAGE) != -1 || munmap(a + MAP_PAGE - 1, 2) != -1
	    || !map_all(a, MAP_BLOCK, 0xA1)) {
		puts("munmap: FAIL munmap took an address in the middle of a page");
		return 1;
	}

	/* 2. A part of a block goes, and the rest stays.  First every lower stretch that
	 *    has room for 16 pages is taken, so that the hole in the block is the lowest. */
	static uint8_t *filler[MAP_FILLERS];
	int n_fill = 0, wrong = 0;
	uint8_t *q;
	while ((q = map_take(MAP_PART)) != 0 && q < a && n_fill < MAP_FILLERS) filler[n_fill++] = q;
	if (q) munmap(q, MAP_PART);
	if (!q || q < a) { puts("munmap: FAIL the stretches below the block do not end"); return 1; }
	if (munmap(a + MAP_PART, MAP_PART) < 0) { puts("munmap: FAIL munmap of a part"); return 1; }
	uint8_t *big  = map_take(MAP_PART + MAP_PAGE);	/* 17 pages do not fit into 16 */
	uint8_t *part = map_take(MAP_PART);
	if (!big || big < a + MAP_BLOCK) {
		printf("munmap: FAIL 17 pages are at %lx, where 16 were free\n", (unsigned long)big);
		wrong = 1;
	} else if (part != a + MAP_PART) {
		printf("munmap: FAIL 16 pages of a block were given back at %lx, and the next 16 "
		       "pages are at %lx\n", (unsigned long)(a + MAP_PART), (unsigned long)part);
		wrong = 1;
	} else if (!map_all(part, MAP_PART, 0) || !map_all(a, MAP_PART, 0xA1)
	        || !map_all(a + 2 * MAP_PART, MAP_BLOCK - 2 * MAP_PART, 0xA1)) {
		puts("munmap: FAIL the part that came back is not empty, or the rest of the block changed");
		wrong = 1;
	}
	if (big) munmap(big, MAP_PART + MAP_PAGE);
	if (part && part != a + MAP_PART) munmap(part, MAP_PART);
	for (int i = 0; i < n_fill; i++) munmap(filler[i], MAP_PART);
	munmap(a, MAP_BLOCK);	/* with the part in it */
	munmap(c, MAP_BLOCK);
	munmap(d, MAP_BLOCK);
	if (wrong) return 1;

	/* 3. 2.5 GB in sum, where a program had 128 MB in its life. */
	uint8_t *first = map_take(MAP_BLOCK);
	if (!first || munmap(first, MAP_BLOCK) < 0) { puts("munmap: FAIL a first block"); return 1; }
	long before = free_and_caches();
	for (int i = 0; i < MAP_ROUNDS; i++) {
		uint8_t *p = map_take(MAP_BLOCK);
		if (p != first) {
			printf("munmap: FAIL block %d of %d is at %lx, and the first was at %lx\n",
			       i, MAP_ROUNDS, (unsigned long)p, (unsigned long)first);
			return 1;
		}
		for (size_t at = 0; at < MAP_BLOCK; at += MAP_PAGE) {
			uint64_t *x = (uint64_t *)(void *)(p + at);
			if (*x) { printf("munmap: FAIL a page of block %d is not empty\n", i); return 1; }
			*x = (uint64_t)i + 1;
		}
		if (munmap(p, MAP_BLOCK) < 0) { printf("munmap: FAIL munmap of block %d\n", i); return 1; }
	}
	long after = free_and_caches();
	if (before < 0 || after < before - MAP_SLACK_KB || after > before + MAP_SLACK_KB) {
		printf("munmap: FAIL %ld KB were free before %d blocks, and %ld KB after\n",
		       before, MAP_ROUNDS, after);
		return 1;
	}

	/* 4. An mmap that is refused. */
	long free_mb;
	int nomem = map_without_memory(&free_mb);
	if (nomem == 1) return 1;
	printf("munmap: PASS (%d times %lu KB taken and given back, %ld KB free before and %ld "
	       "after; the middle of three blocks and a part of one come back, in a child too; ",
	       MAP_ROUNDS, MAP_BLOCK >> 10, before, after);
	if (nomem) printf("an mmap without memory was not tried, %ld MB are free)\n", free_mb);
	else puts("an mmap without memory keeps nothing)");
	return 0;
}

/* ---- threads (the place of a stack comes back; ADR-0021) ------------ */

#define THR_ROUNDS	1000
#define THR_MOST	31	/* threads beside the first, at one time */

static volatile int thr_go;				/* the waiting threads may end */
static volatile int thr_end[THR_MOST + 1];		/* this one may end */
static volatile uintptr_t thr_at[THR_MOST + 1];	/* where its stack is */

static void thr_quick(long with)
{
	sys_exit((int)with);
}

/* Writes on its stack, waits, and says with 0 that nobody else wrote there. */
static void thr_waiter(long me)
{
	volatile uint8_t mark[512];
	for (unsigned i = 0; i < sizeof(mark); i++) mark[i] = (uint8_t)(me * 7 + (long)i);
	thr_at[me] = (uintptr_t)mark;
	while (!thr_go && !thr_end[me]) sys_yield();
	for (unsigned i = 0; i < sizeof(mark); i++)
		if (mark[i] != (uint8_t)(me * 7 + (long)i)) sys_exit(1);
	sys_exit(0);
}

/* Start the waiters 0 to n-1, until kappara says no, and wait until each has said where
 * its stack is.  Returns how many were started. */
static int thr_start(long *tid, int n)
{
	int k = 0;
	for (; k < n; k++) {
		thr_at[k] = 0;
		thr_end[k] = 0;
		tid[k] = sys_spawn(thr_waiter, k);
		if (tid[k] < 0) break;
	}
	for (int i = 0; i < k; i++)
		while (!thr_at[i]) sys_yield();
	return k;
}

/* Let the waiters go.  Returns how many did not end with 0. */
static int thr_finish(const long *tid, int n)
{
	int bad = 0;
	thr_go = 1;
	for (int i = 0; i < n; i++)
		if (sys_wait((int)tid[i]) != 0) bad++;
	thr_go = 0;
	return bad;
}

/* A program that starts as many waiters as kappara gives it, and ends with their number;
 * above 100 when one of them found another thread's bytes on its stack. */
static void thr_count(void)
{
	long tid[THR_MOST + 1];
	thr_go = 0;
	int n = thr_start(tid, THR_MOST + 1);
	int bad = thr_finish(tid, n);
	_exit(bad ? 100 + bad : n);
}

/* A thread forks.  Its child has that one thread, on the stack of its place. */
static void thr_forker(long unused)
{
	(void)unused;
	pid_t kid = fork();
	if (kid == 0) thr_count();
	sys_exit(kid > 0 ? wait((int)kid) : 99);
}

static int test_threads(void)
{
	long tid[THR_MOST + 1], more;
	int rc, n;

	/* 1. One after the other, many more than the 31 that a program had in its life.
	 *    They leave nothing behind.  The first one comes before the memory is looked
	 *    at: the kernel keeps the stack that it made for it and uses it for the next. */
	more = sys_spawn(thr_quick, 0);
	if (more < 0 || sys_wait((int)more) != 0) { puts("threads: FAIL a first thread"); return 1; }
	long before = meminfo("pmm_free_KiB:");
	for (int i = 0; i < THR_ROUNDS; i++) {
		int with = 1 + i % 100;
		long t = sys_spawn(thr_quick, with);
		rc = t < 0 ? -1 : (int)sys_wait((int)t);
		if (rc != with) {
			printf("threads: FAIL thread %d of %d %s (%d)\n", i + 1, THR_ROUNDS,
			       t < 0 ? "was not started" : "did not end with its number", rc);
			return 1;
		}
	}
	long after = meminfo("pmm_free_KiB:");
	if (before < 0 || after < before - MAP_SLACK_KB) {
		printf("threads: FAIL %ld KB were free before %d threads, and %ld KB after\n",
		       before, THR_ROUNDS, after);
		return 1;
	}

	/* 2. 31 at one time, each on a place of its own, and no 32nd. */
	thr_go = 0;
	n = thr_start(tid, THR_MOST);
	if (n != THR_MOST) {
		printf("threads: FAIL of %d threads at one time, number %d was not started\n",
		       THR_MOST, n + 1);
		thr_finish(tid, n);
		return 1;
	}
	more = sys_spawn(thr_quick, 0);
	if (more >= 0) {
		sys_wait((int)more);
		puts("threads: FAIL a 32nd thread was started");
		thr_finish(tid, n);
		return 1;
	}
	for (int i = 0; i < n; i++) {
		for (int j = 0; j < i; j++) {
			uintptr_t far = thr_at[i] > thr_at[j] ? thr_at[i] - thr_at[j] : thr_at[j] - thr_at[i];
			if (far >= 60000) continue;
			printf("threads: FAIL the threads %d and %d have one place for a stack\n", j, i);
			thr_finish(tid, n);
			return 1;
		}
	}

	/* A child of the first thread has none of the 31, so it can start 31 itself. */
	pid_t kid = fork();
	if (kid == 0) thr_count();
	rc = kid > 0 ? wait((int)kid) : -1;
	if (rc != THR_MOST) {
		printf("threads: FAIL a child of a program with 31 threads started %d threads\n", rc);
		thr_finish(tid, n);
		return 1;
	}

	/* 3. One of the 31 ends, and the next thread has its place. */
	uintptr_t was = thr_at[7];
	thr_end[7] = 1;
	rc = (int)sys_wait((int)tid[7]);
	thr_end[7] = 0;
	thr_at[7] = 0;
	tid[7] = sys_spawn(thr_waiter, 7);
	if (rc || tid[7] < 0) {
		printf("threads: FAIL one of 31 threads ended with %d, and the start after it says "
		       "%ld\n", rc, tid[7]);
		tid[7] = tid[n - 1];	/* the others still have to end */
		thr_finish(tid, n - 1);
		return 1;
	}
	while (!thr_at[7]) sys_yield();
	uintptr_t far = thr_at[7] > was ? thr_at[7] - was : was - thr_at[7];
	more = sys_spawn(thr_quick, 0);
	if (more >= 0) sys_wait((int)more);
	rc = thr_finish(tid, n);
	if (far >= 60000 || more >= 0 || rc) {
		printf("threads: FAIL after one of 31 ended: the next thread is %lu bytes from its "
		       "place, a 32nd %s, %d threads found the bytes of another on their stack\n",
		       (unsigned long)far, more >= 0 ? "was started" : "was refused", rc);
		return 1;
	}

	/* 4. A thread forks: its child has one place taken, its own. */
	more = sys_spawn(thr_forker, 0);
	rc = more < 0 ? -1 : (int)sys_wait((int)more);
	if (rc != THR_MOST - 1) {
		printf("threads: FAIL the child of a thread started %d threads, not %d\n", rc, THR_MOST - 1);
		return 1;
	}

	printf("threads: PASS (%d threads one after the other, %ld KB free before and %ld after; "
	       "%d at one time, each on a place of its own, and no 32nd; a place is used again; "
	       "a child has all %d places and the child of a thread %d)\n",
	       THR_ROUNDS, before, after, THR_MOST, THR_MOST, THR_MOST - 1);
	return 0;
}

/* ---- tcpfind: TCP finds the stream that a segment is for (ADR-0022) ----
 *
 * TCP keeps every connection and listener in one list, and finds the stream of an arriving
 * segment by four numbers: our address and port, the other side's address and port.  Each
 * point failed before:
 *   1. a port has one owner: a second bind is refused, and after the owner's close the port
 *      is free; a caller of a port where nobody is gets a refusal at once
 *   2. a listener is closed, and the connection that it accepted carries 1 MB each way
 *   3. a new listener at the same port takes a second connection, and every byte comes out
 *      of the connection that it went into
 *   4. 40 streams are connected at one time, in 5 programs, and each carries data
 *   5. more ports are asked for than there are, and none is a port of a living connection
 */
#define FIND_PORT	7777
#define FIND_BYTES	(1024 * 1024)
#define FIND_PIECE	4096
#define FIND_KIDS	5		/* programs ... */
#define FIND_PAIRS	4		/* ... with so many connections each: 40 streams */
#define FIND_BINDS	16500		/* the counter has the 16384 ports from 49152 */
#define FIND_WAIT_MS	30000		/* for the other programs */

/* Asks for a port (0: any).  The port that the stream got; 0: refused; -1: no answer. */
static long find_bind(int fd, uint16_t port)
{
	struct t_tcp_bind_req req = { .prim = T_TCP_BIND_REQ, .port = port };
	struct t_tcp_bind_ack ack = { .prim = 0 };
	struct strbuf ctl = { .maxlen = 0, .len = sizeof(req), .buf = &req };
	struct strbuf cin = { .maxlen = sizeof(ack), .len = 0, .buf = &ack };
	int flags = 0;
	if (putmsg(fd, &ctl, NULL, 0) < 0 || !comes(fd, TCP_WAIT_MS)
	    || getmsg(fd, &cin, NULL, &flags) < 0 || cin.len < 1)
		return -1;
	if (ack.prim == T_TCP_BIND_NAK) return 0;
	return ack.prim == T_TCP_BIND_ACK ? (long)ack.port : -1;
}

/* A stream that listens, or -1.  *port: the port to ask for (0: any), then the port it has. */
static int find_listen(uint16_t *port)
{
	struct t_tcp_listen_req lreq = { .prim = T_TCP_LISTEN_REQ };
	int L = open("/dev/tcp", 2);
	long p = L < 0 ? -1 : find_bind(L, *port);
	if (p <= 0 || tcp_put_prim(L, &lreq, sizeof(lreq)) < 0) {
		if (L >= 0) close(L);
		return -1;
	}
	*port = (uint16_t)p;
	return L;
}

/* A connection of kappara to itself through the listener L: *c asked for it, from the port
 * *cport, and *r is the end that L accepted.  0: made; else the step that failed. */
static int find_pair(int L, uint16_t port, int *c, int *r, uint16_t *cport)
{
	struct t_tcp_conn_req creq = {
		.prim = T_TCP_CONN_REQ, .dst_ip = 0x7f000001u, .dst_port = port,
	};
	struct t_tcp_conn_res cres = { .prim = T_TCP_CONN_RES };
	*c = open("/dev/tcp", 2);
	*r = open("/dev/tcp", 2);
	if (*c < 0 || *r < 0) return 1;
	long p = find_bind(*c, 0);
	if (p <= 0) return 2;
	if (cport) *cport = (uint16_t)p;
	if (tcp_put_prim(*c, &creq, sizeof(creq)) < 0 || tcp_await_prim(L, T_TCP_CONN_IND) < 0)
		return 3;
	cres.responding_fd = *r;
	if (tcp_put_prim(L, &cres, sizeof(cres)) < 0 || tcp_await_prim(*c, T_TCP_CONN_CON) < 0)
		return 4;
	return tcp_await_prim(*r, T_TCP_CONN_CON) < 0 ? 5 : 0;
}

/* Byte `at` of the data that the end `who` of a connection sends. */
static unsigned char find_byte(unsigned who, unsigned long at)
{
	return (unsigned char)(at * 7 + (at >> 8) * 13 + who * 31 + 1);
}

/* `len` bytes go into `from` and have to come out of `to`, each as it went in.  `at` is where
 * they are in the data of `who`.  0: they did; -1: they did not come; -2: other bytes came. */
static int find_carry(int from, int to, unsigned who, unsigned long at, unsigned len)
{
	static unsigned char out[FIND_PIECE], in[FIND_PIECE];
	struct t_tcp_data_req dreq = { .prim = T_TCP_DATA_REQ };
	struct strbuf dctl = { .maxlen = 0, .len = sizeof(dreq), .buf = &dreq };
	struct strbuf ddat = { .maxlen = 0, .len = (int)len, .buf = out };

	for (unsigned i = 0; i < len; i++) out[i] = find_byte(who, at + i);
	if (putmsg(from, &dctl, &ddat, 0) < 0) return -1;
	for (unsigned got = 0; got < len; ) {
		uint8_t ctl[16];
		struct strbuf rc = { .maxlen = sizeof(ctl), .len = 0, .buf = ctl };
		struct strbuf rd = { .maxlen = (int)(len - got), .len = 0, .buf = in + got };
		int flags = 0;
		if (!comes(to, TCP_WAIT_MS) || getmsg(to, &rc, &rd, &flags) < 0
		    || rc.len < 1 || ctl[0] != T_TCP_DATA_IND || rd.len <= 0)
			return -1;
		got += (unsigned)rd.len;
	}
	return memcmp(out, in, len) ? -2 : 0;
}

static void find_close(int *fd)
{
	if (*fd >= 0) close(*fd);
	*fd = -1;
}

/* Point 1. */
static int find_owner(void)
{
	struct t_tcp_conn_req creq = {
		.prim = T_TCP_CONN_REQ, .dst_ip = 0x7f000001u, .dst_port = FIND_PORT,
	};
	int a = open("/dev/tcp", 2), b = open("/dev/tcp", 2), rc = 1;
	long first = a < 0 ? -1 : find_bind(a, FIND_PORT);
	long second = b < 0 ? -1 : find_bind(b, FIND_PORT);

	if (first != FIND_PORT) {
		printf("tcpfind: FAIL port %d could not be bound (%ld)\n", FIND_PORT, first);
	} else if (second) {
		printf("tcpfind: FAIL a second stream asked for port %d, which has an owner, and %s\n",
		       FIND_PORT, second > 0 ? "got it" : "got no answer");
	} else {
		find_close(&a);
		second = find_bind(b, FIND_PORT);
		find_close(&b);
		a = open("/dev/tcp", 2);
		if (second != FIND_PORT)
			printf("tcpfind: FAIL after its owner's close port %d is not free (%ld)\n",
			       FIND_PORT, second);
		else if (a < 0 || find_bind(a, 0) <= 0 || tcp_put_prim(a, &creq, sizeof(creq)) < 0
			 || tcp_await_prim(a, T_TCP_DISCON_IND) < 0)
			printf("tcpfind: FAIL nobody is at port %d, and a caller was not refused\n",
			       FIND_PORT);
		else
			rc = 0;
	}
	find_close(&a);
	find_close(&b);
	return rc;
}

/* Points 2 and 3. */
static int find_listener_closed(void)
{
	uint16_t port = FIND_PORT;
	int c1 = -1, r1 = -1, c2 = -1, r2 = -1, rc = 1, step, bad = 0;
	int L = find_listen(&port);

	step = L < 0 ? 9 : find_pair(L, port, &c1, &r1, NULL);
	find_close(&L);
	if (step) {
		printf("tcpfind: FAIL no connection through a listener at port %d (step %d)\n",
		       FIND_PORT, step);
		goto out;
	}
	for (unsigned long at = 0; at < FIND_BYTES && !bad; at += FIND_PIECE) {
		bad = find_carry(c1, r1, 1, at, FIND_PIECE);
		if (!bad) bad = find_carry(r1, c1, 2, at, FIND_PIECE);
		if (bad)
			printf("tcpfind: FAIL the listener is closed, and after %lu bytes each way its "
			       "connection %s\n", at, bad == -1 ? "carries nothing" : "gave other bytes");
	}
	if (bad) goto out;

	/* 3. The port has no owner now, and r1 still has it. */
	L = find_listen(&port);
	step = L < 0 ? 9 : find_pair(L, port, &c2, &r2, NULL);
	if (step) {
		printf("tcpfind: FAIL no second listener and connection at port %d beside the first "
		       "connection (step %d)\n", FIND_PORT, step);
		goto out;
	}
	for (unsigned long at = 0; at < 16 * FIND_PIECE && !bad; at += FIND_PIECE) {
		if (at == 8 * FIND_PIECE) find_close(&L);
		bad = find_carry(c1, r1, 1, at, FIND_PIECE) || find_carry(c2, r2, 3, at, FIND_PIECE)
		   || find_carry(r1, c1, 2, at, FIND_PIECE) || find_carry(r2, c2, 4, at, FIND_PIECE);
	}
	if (bad) {
		puts("tcpfind: FAIL two connections at one port: bytes did not come out of the "
		     "connection that they went into");
		goto out;
	}
	rc = 0;
out:
	find_close(&L);
	find_close(&c1);
	find_close(&r1);
	find_close(&c2);
	find_close(&r2);
	return rc;
}

/* One of the programs of point 4: connections through a listener of its own, which it then
 * closes.  It says when they stand, waits until all programs have said so, and sends data
 * through each of them. */
static void find_kid(int k, int ready, int go)
{
	int c[FIND_PAIRS], r[FIND_PAIRS], step;
	uint16_t port = 0;
	char turn;
	int L = find_listen(&port);

	step = L < 0 ? 9 : 0;
	for (int i = 0; !step && i < FIND_PAIRS; i++) step = find_pair(L, port, &c[i], &r[i], NULL);
	find_close(&L);
	turn = step ? 'F' : 'R';
	(void)write(ready, &turn, 1);
	if (step) {
		printf("tcpfind: FAIL program %d of %d could not make its %d connections (step %d)\n",
		       k + 1, FIND_KIDS, FIND_PAIRS, step);
		_exit(1);
	}
	if (read_in(go, &turn, 1, FIND_WAIT_MS) != 1 || turn != 'G') _exit(2);
	for (unsigned long at = 0; at < 4 * FIND_PIECE; at += FIND_PIECE) {
		for (int i = 0; i < FIND_PAIRS; i++) {
			unsigned who = (unsigned)(k * 2 * FIND_PAIRS + i * 2);
			if (find_carry(c[i], r[i], who, at, FIND_PIECE)
			    || find_carry(r[i], c[i], who + 1, at, FIND_PIECE)) {
				printf("tcpfind: FAIL program %d of %d: connection %d did not carry its "
				       "data\n", k + 1, FIND_KIDS, i + 1);
				_exit(3);
			}
		}
	}
	_exit(0);
}

/* Point 4. */
static int find_forty(void)
{
	int ready[2], go[2], started = 0, stand = 0, carried = 0;
	pid_t kid[FIND_KIDS];
	char turn;

	if (pipe(ready) < 0) { puts("tcpfind: FAIL no pipe"); return 1; }
	if (pipe(go) < 0) { close(ready[0]); close(ready[1]); puts("tcpfind: FAIL no pipe"); return 1; }
	for (int k = 0; k < FIND_KIDS; k++) {
		kid[k] = fork();
		if (kid[k] == 0) {
			close(ready[0]);
			close(go[1]);
			find_kid(k, ready[1], go[0]);
		}
		if (kid[k] < 0) break;
		started++;
	}
	for (int k = 0; k < started; k++)
		if (read_in(ready[0], &turn, 1, FIND_WAIT_MS) == 1 && turn == 'R') stand++;
	/* Here all the streams are connected at one time, or a program has said why not. */
	turn = stand == FIND_KIDS ? 'G' : 'S';
	for (int k = 0; k < started; k++) (void)write(go[1], &turn, 1);
	for (int k = 0; k < started; k++)
		if (wait((int)kid[k]) == 0) carried++;
	close(ready[0]);
	close(ready[1]);
	close(go[0]);
	close(go[1]);
	if (carried != FIND_KIDS) {
		printf("tcpfind: FAIL %d programs with %d connections each: %d were started, %d made "
		       "their connections, %d carried their data\n",
		       FIND_KIDS, FIND_PAIRS, started, stand, carried);
		return 1;
	}
	return 0;
}

/* Point 5. */
static int find_round(void)
{
	uint16_t port = 0, cport = 0;
	int c = -1, r = -1, rc = 1, step;
	int L = find_listen(&port);

	step = L < 0 ? 9 : find_pair(L, port, &c, &r, &cport);
	find_close(&L);		/* r has the listener's port from here on, and nobody owns it */
	if (step) {
		printf("tcpfind: FAIL no connection through a listener at any port (step %d)\n", step);
		goto out;
	}
	for (int i = 0; i < FIND_BINDS; i++) {
		int fd = open("/dev/tcp", 2);
		long got = fd < 0 ? -1 : find_bind(fd, 0);
		if (fd >= 0) close(fd);
		if (got <= 0) {
			printf("tcpfind: FAIL stream %d of %d that asked for any port got none (%ld)\n",
			       i + 1, FIND_BINDS, got);
			goto out;
		}
		if (got == port || got == cport) {
			printf("tcpfind: FAIL stream %d of %d that asked for any port got %ld, the port "
			       "of a living connection\n", i + 1, FIND_BINDS, got);
			goto out;
		}
	}
	if (find_carry(c, r, 5, 0, FIND_PIECE) || find_carry(r, c, 6, 0, FIND_PIECE)) {
		printf("tcpfind: FAIL after %d streams had asked for a port, the connection that was "
		       "there all the time carries no data\n", FIND_BINDS);
		goto out;
	}
	rc = 0;
out:
	find_close(&c);
	find_close(&r);
	return rc;
}

static int test_tcpfind(void)
{
	if (find_owner() || find_listener_closed() || find_forty() || find_round()) return 1;
	printf("tcpfind: PASS (a second bind to port %d refused, the port free after the close, "
	       "nobody there refuses; the listener closed and %d KB each way through its "
	       "connection; a second listener and connection at the port; %d streams connected at "
	       "one time in %d programs; %d streams asked for a port and none got the port of a "
	       "living connection)\n",
	       FIND_PORT, FIND_BYTES / 1024, FIND_KIDS * FIND_PAIRS * 2, FIND_KIDS, FIND_BINDS);
	return 0;
}

/* ---- tcpidle: a connection of kappara to itself that rests (ADR-0026) ------
 *
 * 4 KB go through a connection to 127.0.0.1, it rests, and 4 KB more go.  To
 * itself the confirmation of data is there before the send returns.  TCP
 * counted the data as sent only after the send, so the confirmation left its
 * timer running with nothing on the way: after a second the timer ended, TCP
 * took that for a loss, and after a minute it closed the connection.
 */
#define IDLE_REST_MS	3000

static void idle_nap(unsigned ms)
{
	(void)poll(NULL, 0, (int)ms);
}

/* What /proc/tcp says of the stream with the port `lport` whose peer has `pport`. */
static int idle_row(unsigned lport, unsigned pport, char *state, unsigned *ssthresh, unsigned *rto)
{
	static char text[16384];
	char needle[64];
	int fd = open("/proc/tcp", 0), n = 0, got;
	if (fd < 0) return -1;
	while (n < (int)sizeof(text) - 1
	    && (got = (int)read(fd, text + n, sizeof(text) - 1 - (unsigned)n)) > 0)
		n += got;
	close(fd);
	text[n] = 0;
	snprintf(needle, sizeof(needle), " %u  127.0.0.1:%u  sbuf=", lport, pport);
	char *at = strstr(text, needle);
	if (!at) return -1;
	char *line = at;
	while (line > text && line[-1] != '\n') line--;
	int i = 0;
	while (line[i] && line[i] != ' ' && i < 15) { state[i] = line[i]; i++; }
	state[i] = 0;
	char *st = strstr(at, "ssthresh="), *r = strstr(at, "rto=");
	if (!st || !r) return -1;
	*ssthresh = (unsigned)atoi(st + 9);
	*rto = (unsigned)atoi(r + 4);
	return 0;
}

static int idle_run(unsigned rest_ms)
{
	uint16_t port = 0, cport = 0;
	int c = -1, r = -1, fails = 0;
	int L = find_listen(&port);
	char state[16] = "";
	unsigned ssthresh = 0, rto = 0;

	if (L < 0 || find_pair(L, port, &c, &r, &cport)) {
		printf("tcpidle: FAIL no connection\n");
		fails++;
	} else if (find_carry(c, r, 1, 0, FIND_PIECE)) {
		printf("tcpidle: FAIL the first 4 KB did not arrive\n");
		fails++;
	} else {
		idle_nap(rest_ms);
		if (idle_row(cport, port, state, &ssthresh, &rto) < 0) {
			printf("tcpidle: FAIL /proc/tcp does not show the connection\n");
			fails++;
		} else if (strcmp(state, "ESTABLISHED") || ssthresh != 65535 || rto != 1000) {
			printf("tcpidle: FAIL after %u s of rest the end that sent is %s, with "
			       "ssthresh=%u and rto=%u ms: its timer ran with nothing on the way\n",
			       rest_ms / 1000, state, ssthresh, rto);
			fails++;
		}
		int rc = find_carry(c, r, 1, FIND_PIECE, FIND_PIECE);
		if (rc) {
			printf("tcpidle: FAIL after the rest the connection carries nothing (%d)\n", rc);
			fails++;
		}
	}
	find_close(&c);
	find_close(&r);
	find_close(&L);
	if (!fails)
		printf("tcpidle: PASS (4 KB to itself, %u s of rest, 4 KB more; after the rest "
		       "ssthresh=%u and rto=%u ms, as at the start)\n", rest_ms / 1000, ssthresh, rto);
	return fails ? 1 : 0;
}

static int test_tcpidle(void) { return idle_run(IDLE_REST_MS); }

/* ---- turn: a thread that waits for the kernel gets its turn (ADR-0025) -----
 *
 * Eight threads pass four bytes round through two pipes.  Each of them sleeps
 * often and so keeps its priority, and together they keep the first CPU busy.
 * The thread that started them computes, asks the kernel for the time,
 * computes, asks again.  Computing costs it its priority.  Before ADR-0025 it
 * then waited for the kernel as long as the others went on.
 */
#define TURN_SIDE	4	/* threads at each of the two pipes */
#define TURN_BYTES	4	/* bytes that go round */
#define TURN_PLAY_MS	8000
#define TURN_MAY_WAIT	3000	/* ms.  The kernel lifts it after 1 to 2 s. */

static unsigned turn_end;
static int turn_p[2][2];
static volatile unsigned long turn_passes[2 * TURN_SIDE];

static unsigned turn_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (unsigned)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

/* Takes a byte from one pipe and puts it into the other. */
static void turn_player(long who)
{
	int side = (int)(who & 1);
	int in = turn_p[side][0], out = turn_p[!side][1];
	char c;

	/* A plain read: one with a time limit looks for its byte only at the
	 * clock tick, and then nobody keeps the first CPU busy. */
	while (read(in, &c, 1) == 1) {
		if ((int)(turn_ms() - turn_end) >= 0) break;
		turn_passes[who]++;
		if (write(out, &c, 1) != 1) break;
	}
	sys_exit(0);
}

/* How often the clock has interrupted CPU 0. */
static long turn_clock(void)
{
	const char *p = cpu_says("\ninterrupts: ");
	p = p ? strstr(p, " clock ") : NULL;
	return p ? atol(p + 7) : -1;
}

static int test_turn(void)
{
	long tid[2 * TURN_SIDE];
	char bytes[2 * TURN_SIDE];
	int started = 0;

	memset(bytes, 'x', sizeof(bytes));
	if (pipe(turn_p[0]) < 0) { puts("turn: FAIL no pipe"); return 1; }
	if (pipe(turn_p[1]) < 0) {
		close(turn_p[0][0]); close(turn_p[0][1]);
		puts("turn: FAIL no pipe");
		return 1;
	}
	long clock = turn_clock();
	unsigned t0 = turn_ms();
	turn_end = t0 + TURN_PLAY_MS;
	for (; started < 2 * TURN_SIDE; started++) {
		turn_passes[started] = 0;
		tid[started] = sys_spawn(turn_player, started);
		if (tid[started] < 0) break;
	}
	if (started < 2 * TURN_SIDE)
		turn_end = t0;			/* nobody plays */
	else
		(void)write(turn_p[0][1], bytes, TURN_BYTES);

	volatile uint64_t x = 1;
	unsigned asked = 0, longest = 0, last = turn_ms();
	while ((int)(last - turn_end) < 0) {
		for (unsigned i = 0; i < 3000000; i++)
			x = x * 6364136223846793005ULL + 1442695040888963407ULL;
		unsigned now = turn_ms();
		if (now - last > longest) longest = now - last;
		last = now;
		asked++;
	}
	clock = turn_clock() - clock;
	/* So that each one that waits for a byte gets one and sees the time. */
	(void)write(turn_p[0][1], bytes, sizeof(bytes));
	(void)write(turn_p[1][1], bytes, sizeof(bytes));
	unsigned long passes = 0;
	for (int i = 0; i < started; i++) {
		sys_wait((int)tid[i]);
		passes += turn_passes[i];
	}
	for (int i = 0; i < 2; i++) { close(turn_p[i][0]); close(turn_p[i][1]); }
	if (started < 2 * TURN_SIDE) {
		printf("turn: FAIL thread %d of %d could not be started\n", started + 1, 2 * TURN_SIDE);
		return 1;
	}
	if (longest > TURN_MAY_WAIT) {
		printf("turn: FAIL a thread that computes waited %u ms for the kernel, and may wait "
		       "%u (in %u s the clock came %ld times to CPU 0, and has to come about %u times; "
		       "the thread asked %u times, while %d others passed %d bytes on %lu times)\n",
		       longest, TURN_MAY_WAIT, (last - t0) / 1000, clock, (last - t0) / 10,
		       asked, 2 * TURN_SIDE, TURN_BYTES, passes);
		return 1;
	}
	printf("turn: PASS (%d threads passed %d bytes on %lu times in %u s; a ninth, which "
	       "computes, asked the kernel %u times and never waited longer than %u ms)\n",
	       2 * TURN_SIDE, TURN_BYTES, passes, (last - t0) / 1000, asked, longest);
	return 0;
}

/* ---- jobs (ADR-0030: a program stops with all its threads, and goes on) ----
 *
 * The first thread of a program does one of these things, and the second one writes a dot
 * every 5 ms.  Then the program is stopped, and no dot comes any more.  What it waits for
 * happens during the stop in one round, and after the stop in the other.  Until SIGCONT
 * nothing may come of it, and then the program has to end as if it had never stopped.
 */
enum { JOB_COMPUTES, JOB_READS, JOB_SLEEPS, JOB_WAITS, JOB_LISTENS, JOB_KINDS };
static const char *const job_does[JOB_KINDS] = {
	"computes", "reads", "sleeps", "waits for a program", "waits for a signal",
};
#define JOB_MS		500	/* that long it computes or sleeps */

static int job_in[2], job_out[2];

static void job_dots(long me)
{
	(void)me;
	while (write(job_out[1], ".", 1) == 1)
		for (unsigned t0 = cpu_ms(); cpu_ms() - t0 < 5; ) sys_yield();
	sys_exit(0);
}

static void job_told(int sig) { (void)sig; _exit(10 + JOB_LISTENS); }

/* The program.  It ends with 10 + kind when all was right. */
__attribute__((noreturn)) static void job_program(int kind)
{
	const struct sigaction sa = { .sa_handler = job_told };
	const uint64_t want = cpu_work(3, 100000);
	int right = 0;
	pid_t kid = 0;
	char c = 0;

	close(job_out[0]);		/* so that the dots end when nobody reads them any more */
	if (kind == JOB_LISTENS) sys_sigaction(SIGTERM, &sa, 0);
	if (kind == JOB_WAITS && (kid = fork()) == 0) _exit(read(job_in[0], &c, 1) == 1 ? 33 : 1);
	if (kid < 0) _exit(2);
	const unsigned t0 = cpu_ms();
	if (sys_spawn(job_dots, 0) < 0) _exit(3);

	switch (kind) {
	case JOB_COMPUTES:
		for (right = 1; cpu_ms() - t0 < JOB_MS; ) right &= cpu_work(3, 100000) == want;
		break;
	case JOB_READS:
		right = read(job_in[0], &c, 1) == 1 && c == 'x';
		break;
	case JOB_SLEEPS:
		right = poll(NULL, 0, JOB_MS) == 0 && cpu_ms() - t0 >= JOB_MS;
		break;
	case JOB_WAITS:
		right = wait(kid) == 33;
		break;
	case JOB_LISTENS:		/* it does not come back: job_told ends the program */
		sys_sigsuspend(0);
		break;
	}
	_exit(right ? 10 + kind : 1);
}

/* 1 when no dot comes for 50 ms, after those that are there already. */
static int job_quiet(void)
{
	char dots[64];
	for (int i = 0; i < 40; i++)
		if (read_in(job_out[0], dots, sizeof(dots), 50) <= 0) return 1;
	return 0;
}

static int job_writes(void)
{
	char dots[64];
	return read_in(job_out[0], dots, sizeof(dots), 3000) > 0;
}

/* What the program waits for. */
static void job_event(int kind, pid_t pid, unsigned started)
{
	if (kind == JOB_LISTENS)    sys_kill((int)pid, SIGTERM);
	else if (kind == JOB_WAITS || kind == JOB_READS) (void)write(job_in[1], "x", 1);
	else while (cpu_ms() - started < JOB_MS + 50) sys_yield();
}

#define JOB_MUST(is_so, text) do { if (!bad && !(is_so)) bad = text; } while (0)

static int job_round(int kind, int during)
{
	static const int signals[] = { SIGTSTP, SIGSTOP, SIGTTIN, SIGTTOU };
	const int sig = signals[(2 * kind + during) % 4];
	const char *bad = 0;
	int st = 0;

	if (pipe(job_in) < 0) { puts("jobs: FAIL no pipe"); return 1; }
	if (pipe(job_out) < 0) {
		close(job_in[0]); close(job_in[1]);
		puts("jobs: FAIL no pipe");
		return 1;
	}
	const unsigned t0 = cpu_ms();
	const pid_t pid = fork();
	if (pid == 0) job_program(kind);

	JOB_MUST(pid > 0, "fork said no");
	JOB_MUST(job_writes(), "it does not run");
	while (cpu_ms() - t0 < 30) sys_yield();		/* it is where it waits now */
	JOB_MUST(waitpid(pid, &st, WNOHANG | WUNTRACED) == 0, "waitpid has news of it before the stop");
	JOB_MUST(_syscall2(SYS_setpgid, pid, pid) == 0 && sys_kill((int)-pid, sig) == 0,
	         "no signal to its group");
	JOB_MUST(waitpid(pid, &st, WUNTRACED) == pid && WIFSTOPPED(st) && WSTOPSIG(st) == sig,
	         "waitpid does not say that it was stopped");
	JOB_MUST(waitpid(pid, &st, WNOHANG | WUNTRACED) == 0, "waitpid says it twice");
	JOB_MUST(job_quiet(), "its second thread did not stop");
	if (!bad && during) job_event(kind, pid, t0);
	JOB_MUST(job_quiet(), "its second thread did not stay stopped");
	JOB_MUST(waitpid(pid, &st, WNOHANG) == 0, "it did not stay stopped");
	JOB_MUST(sys_kill((int)-pid, SIGCONT) == 0, "no SIGCONT to its group");
	if (!during) {
		JOB_MUST(waitpid(pid, &st, WCONTINUED) == pid && WIFCONTINUED(st),
		         "waitpid does not say that it goes on");
		JOB_MUST(job_writes(), "its second thread does not go on");
		if (!bad) job_event(kind, pid, t0);
	}
	JOB_MUST(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 10 + kind,
	         "it did not end as if it had never stopped");
	if (bad && pid > 0) {
		printf("jobs: FAIL signal %d to a program that %s, and what it waits for comes %s: "
		       "%s (status 0x%x)\n", sig, job_does[kind], during ? "during the stop" : "after it",
		       bad, (unsigned)st);
		sys_kill((int)-pid, SIGKILL);
		sys_kill((int)pid, SIGKILL);
		(void)waitpid(pid, 0, 0);
	} else if (bad) {
		printf("jobs: FAIL %s\n", bad);
	}
	for (int i = 0; i < 2; i++) { close(job_in[i]); close(job_out[i]); }
	return bad != 0;
}

static int test_jobs(void)
{
	const char *bad = 0;
	int st = 0;

	for (int kind = 0; kind < JOB_KINDS; kind++)
		if (job_round(kind, 0) || job_round(kind, 1)) return 1;

	/* SIGKILL ends a stopped program at once.  Then nobody knows its number any more. */
	const pid_t pid = fork();
	if (pid == 0) for (;;) sys_sigsuspend(0);
	JOB_MUST(pid > 0 && sys_kill((int)pid, SIGSTOP) == 0, "no program to stop");
	JOB_MUST(waitpid(pid, &st, WUNTRACED) == pid && WIFSTOPPED(st), "SIGSTOP did not stop it");
	if (pid > 0) sys_kill((int)pid, SIGKILL);
	JOB_MUST(waitpid(pid, &st, 0) == pid && WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL,
	         "SIGKILL did not end a stopped program");
	JOB_MUST(waitpid(pid, &st, 0) == -1 && errno == ECHILD, "waitpid knows a program that is gone");
	JOB_MUST(waitpid(getpid(), &st, 0x40) == -1 && errno == EINVAL, "waitpid takes any option");

	/* A program can catch or ignore Ctrl-Z, but not SIGSTOP. */
	struct sigaction sa = { .sa_handler = sig_handler }, old;
	JOB_MUST(sys_sigaction(SIGSTOP, &sa, 0) == -1, "SIGSTOP can be caught");
	JOB_MUST(sys_sigaction(SIGTSTP, &sa, &old) == 0, "SIGTSTP cannot be caught");
	if (!bad) {
		sig_marker = 0;
		sys_kill((int)getpid(), SIGTSTP);
		JOB_MUST(sig_marker == 0xC0DE, "the handler for SIGTSTP was not called");
		sa.sa_handler = SIG_IGN_PTR;
		sys_sigaction(SIGTSTP, &sa, 0);
		sys_kill((int)getpid(), SIGTSTP);
		sys_sigaction(SIGTSTP, &old, 0);
	}
	if (bad) { printf("jobs: FAIL %s\n", bad); return 1; }
	printf("jobs: PASS (a program that computes, reads, sleeps, waits for a program or a signal "
	       "was stopped with both its threads, and went on)\n");
	return 0;
}

/* ---- slabs: what a stream takes comes back (ADR-0024, ADR-0039) ------------
 *
 * STREAMS and TCP have caches of their own, so /proc/slabinfo counts stream
 * heads, pairs of queues, message blocks and connections.  Pipes, streams
 * with a module and connections of kappara to itself are opened, used and
 * closed, every second one with data in it that nobody has read.  Afterwards
 * each of these caches has to have as many objects in use as before.
 */
#define SLABS_ROUNDS	200
#define SLABS_WAITING	100
#define SLABS_PINGS	20
#define SLABS_ROWS	24
#define SLABS_WAIT_MS	10000	/* how long the last message may be on its way */
#define SLABS_FULL	20	/* 4 KB each: 64 KB fill the receiver, the rest waits
				 * at the sender */

struct slabs_row {
	char name[16];
	long used;
};

/* The rows of /proc/slabinfo, without those of kmalloc's general sizes.  The
 * number of rows, 0 when the file cannot be read. */
static int slabs_read(struct slabs_row *row)
{
	static char text[4096];
	int fd = open("/proc/slabinfo", 0), n = 0, got, rows = 0;
	if (fd < 0) return 0;
	while (n < (int)sizeof(text) - 1
	    && (got = (int)read(fd, text + n, sizeof(text) - 1 - (size_t)n)) > 0) n += got;
	close(fd);
	text[n] = 0;
	char *line = strstr(text, "\nNAME ");
	while (line && (line = strchr(line + 1, '\n')) && rows < SLABS_ROWS) {
		char *p = line + 1;
		int len = 0;
		while (p[len] && p[len] != ' ' && p[len] != '\n') len++;
		if (!len || len >= (int)sizeof(row->name) || !strncmp(p, "size-", 5)) continue;
		memcpy(row[rows].name, p, (size_t)len);
		row[rows].name[len] = 0;
		(void)strtol(p + len, &p, 10);		/* bytes of one object */
		row[rows++].used = strtol(p, NULL, 10);
	}
	return rows;
}

/* What is in use when nothing happens: a message of another program, or one
 * on its way to the terminal, may count for a moment.  So the fewest of ten
 * looks. */
static int slabs_rest(struct slabs_row *row)
{
	struct slabs_row now[SLABS_ROWS];
	int rows = slabs_read(row);
	for (int k = 0; rows && k < 9; k++) {
		idle_nap(20);
		if (slabs_read(now) != rows) return 0;
		for (int i = 0; i < rows; i++)
			if (now[i].used < row[i].used) row[i].used = now[i].used;
	}
	return rows;
}

/* Whether everything comes back.  0, or 1 after saying what does not. */
static int slabs_back(const struct slabs_row *before, int rows, const char *what)
{
	struct slabs_row now[SLABS_ROWS];
	for (unsigned end = turn_ms() + SLABS_WAIT_MS; ; idle_nap(20)) {
		int more = 0;
		if (slabs_read(now) != rows) {
			puts("slabs: FAIL /proc/slabinfo has changed its rows");
			return 1;
		}
		for (int i = 0; i < rows; i++) more += now[i].used > before[i].used;
		if (!more) return 0;
		if ((int)(turn_ms() - end) >= 0) break;
	}
	for (int i = 0; i < rows; i++)
		if (now[i].used > before[i].used)
			printf("slabs: FAIL after %s %s has %ld objects in use, and %ld before\n",
			       what, now[i].name, now[i].used, before[i].used);
	return 1;
}

static char slabs_out[2048], slabs_in[2048];

/* Messages for all the caches that a write can use, up to 1024 bytes, and at
 * the borders between them; more bytes than that go as two messages. */
static int slabs_pipes(void)
{
	static const int size[] = { 1, 64, 65, 128, 129, 264, 265, 576, 577, 1024, 1025, 2000 };
	char *const out = slabs_out, *const in = slabs_in;
	for (int i = 0; i < SLABS_ROUNDS; i++) {
		int p[2], len = size[i / 2 % (int)(sizeof(size) / sizeof(size[0]))], got = 0, r = 1;
		if (pipe(p) < 0) return 1;
		memset(out, 'a' + i % 26, (size_t)len);
		int wrong = write(p[1], out, (size_t)len) != len;
		while (!wrong && i % 2 && got < len
		    && (r = (int)read(p[0], in + got, (size_t)(len - got))) > 0) got += r;
		if (i % 2 && (got != len || memcmp(in, out, (size_t)len))) wrong = 1;
		close(p[i / 2 % 2]);		/* either end first */
		close(p[1 - i / 2 % 2]);
		if (wrong) return 1;
	}
	return 0;
}

/* The control part of putmsg is one message, however long.  So these are the
 * borders between the caches for the longest. */
static int slabs_long(void)
{
	static const int size[] = { 1352, 1353, 2024, 2025, 2048 };
	int p[2], wrong = 0;
	if (pipe(p) < 0) return 1;
	for (int i = 0; i < SLABS_ROUNDS && !wrong; i++) {
		int len = size[i % (int)(sizeof(size) / sizeof(size[0]))], flags = 0;
		struct strbuf to   = { .maxlen = 0, .len = len, .buf = slabs_out };
		struct strbuf from = { .maxlen = sizeof(slabs_in), .len = 0, .buf = slabs_in };
		memset(slabs_out, 'a' + i % 26, (size_t)len);
		wrong = putmsg(p[1], &to, NULL, 0) < 0 || getmsg(p[0], &from, NULL, &flags) < 0
		     || from.len != len || memcmp(slabs_in, slabs_out, (size_t)len);
	}
	close(p[0]);
	close(p[1]);
	return wrong;
}

/* Each message has its message block from the cache mblk, a short one and a
 * longer one.  So while they wait in a pipe, as many more are in use there.
 * A message of another program may count for a moment too. */
static int slabs_waiting(void)
{
	struct slabs_row before[SLABS_ROWS], now[SLABS_ROWS];
	int p[2], rows = slabs_rest(before), mblk = 0, sent = 0, got = 0, r = 1;
	long more = 0;
	while (mblk < rows && strcmp(before[mblk].name, "mblk")) mblk++;
	if (mblk == rows || pipe(p) < 0) return 1;
	for (int i = 0; i < SLABS_WAITING; i++) sent += (int)write(p[1], slabs_out, i % 2 ? 100 : 1);
	for (unsigned end = turn_ms() + SLABS_WAIT_MS; ; idle_nap(20)) {
		if (slabs_read(now) == rows) more = now[mblk].used - before[mblk].used;
		if (more == SLABS_WAITING || (int)(turn_ms() - end) >= 0) break;
	}
	while (got < sent && (r = (int)read(p[0], slabs_in, sizeof(slabs_in))) > 0) got += r;
	close(p[0]);
	close(p[1]);
	if (more != SLABS_WAITING)
		printf("slabs: %d messages wait in a pipe, and %ld more of mblk are in use\n",
		       SLABS_WAITING, more);
	return more != SLABS_WAITING || got != sent;
}

/* delay keeps a message for its service routine, upper sends it on, and the
 * driver sends it back.  Nothing goes through ldterm: its echo would come
 * back from the driver, and be echoed again. */
static int slabs_modules(void)
{
	static const char *const module[] = { "delay", "upper", "ldterm" };
	for (int i = 0; i < SLABS_ROUNDS; i++) {
		const char *name = module[i % 3];
		int fd = open("/dev/loop", 2);
		if (fd < 0) return 1;
		int wrong = ioctl(fd, I_PUSH, push_name(name)) < 0;
		if (!wrong && i % 3 != 2) wrong = write(fd, "HELLO", 5) != 5;
		if (!wrong && i % 6 == 1) {
			char back[5];
			wrong = read_in(fd, back, 5, 1000) != 5 || memcmp(back, "HELLO", 5);
		}
		close(fd);
		if (wrong) return 1;
	}
	return 0;
}

/* 4 KB go each way.  Then half of them get data that nobody reads, and each
 * tenth so much that the last of it is not even taken in at the other end. */
static int slabs_connections(void)
{
	static char left[FIND_PIECE];
	struct t_tcp_data_req dreq = { .prim = T_TCP_DATA_REQ };
	struct strbuf dctl = { .maxlen = 0, .len = sizeof(dreq), .buf = &dreq };
	struct strbuf ddat = { .maxlen = 0, .len = sizeof(left), .buf = left };
	uint16_t port = 0;
	int L = find_listen(&port), wrong = L < 0;
	for (int i = 0; i < SLABS_ROUNDS && !wrong; i++) {
		int c = -1, r = -1;
		wrong = find_pair(L, port, &c, &r, NULL)
		     || find_carry(c, r, 1, 0, FIND_PIECE) || find_carry(r, c, 2, 0, FIND_PIECE);
		for (int k = i % 10 == 1 ? SLABS_FULL : i % 2; k > 0 && !wrong; k--)
			wrong = putmsg(c, &dctl, &ddat, 0) < 0;
		find_close(i / 2 % 2 ? &c : &r);
		find_close(&c);
		find_close(&r);
	}
	find_close(&L);
	return wrong;
}

/* Two streams of ICMP.  IP gives each of them what comes in: a second message
 * block for the same bytes. */
static int slabs_pings(void)
{
	int a = open("/dev/icmp", 2), b = open("/dev/icmp", 2), wrong = a < 0 || b < 0;
	for (int i = 0; i < SLABS_PINGS && !wrong; i++) {
		struct icmp_ping_req req = { .dst_ip = 0x7f000001u, .seq = (uint16_t)(i + 1) };
		struct icmp_ping_rep rep = { .seq = 0 };
		wrong = write(a, &req, sizeof(req)) != (long)sizeof(req)
		     || read_in(a, &rep, sizeof(rep), 3000) != (long)sizeof(rep) || rep.seq != req.seq;
	}
	find_close(&a);
	find_close(&b);
	return wrong;
}

static int test_slabs(void)
{
	static const struct {
		int (*run)(void);
		const char *what;
	} part[] = {
		{ slabs_pipes,       "200 pipes" },
		{ slabs_long,        "200 long messages" },
		{ slabs_waiting,     "100 messages that wait in a pipe" },
		{ slabs_modules,     "200 streams with a module" },
		{ slabs_connections, "200 TCP connections" },
		{ slabs_pings,       "20 pings that two streams get" },
	};
	struct slabs_row before[SLABS_ROWS];
	int rows = slabs_rest(before);
	if (rows < 10) {
		printf("slabs: FAIL /proc/slabinfo has %d caches of STREAMS and TCP\n", rows);
		return 1;
	}
	for (int k = 0; k < (int)(sizeof(part) / sizeof(part[0])); k++) {
		if (part[k].run()) {
			printf("slabs: FAIL one of %s did not work\n", part[k].what);
			return 1;
		}
		if (slabs_back(before, rows, part[k].what)) return 1;
	}
	printf("slabs: PASS (");
	for (int k = 0; k < (int)(sizeof(part) / sizeof(part[0])); k++)
		printf("%s%s", part[k].what, k + 1 < (int)(sizeof(part) / sizeof(part[0])) ? ", " : "");
	printf(": in use as before are");
	for (int i = 0; i < rows; i++)
		if (before[i].used) printf(" %ld %s", before[i].used, before[i].name);
	puts(")");
	return 0;
}

/* ---- dispq: the scheduler's record can be played (ADR-0032) ----------------
 *
 * Six threads compute, more than there are CPUs, so they go round through the
 * run queues.  Then the record in /proc/dispq is played: each step has to fit
 * what was before it.  A thread runs only after it has waited, nobody is at
 * two places, and the first CPU takes the first thread of the highest queue.
 * In the class EEVDF it may be another one of that queue: see the test eevdf.
 * Only the first CPU has threads that are in the kernel (ADR-0006).
 *
 * One that computes and has to leave its CPU before its turn is over goes to the
 * front of its queue (ADR-0076).  And when it was more urgent than all that wait,
 * it left the first CPU to one that needs the kernel: that one may stand further
 * back than others, which can go on on any CPU.
 *
 * The interrupts between the steps have to fit too (ADR-0047): the thread that one
 * stopped is the one which that CPU had, so many threads came into a queue as it
 * says, and the CPU went to another thread when it says so, and not before the
 * handler was done.  /proc/cpuload has counted all of them, and their time.
 */
#define DISPQ_THREADS	6
#define DISPQ_MS	300
#define DISPQ_SEEN	512	/* threads in one record */
#define DISPQ_CPUS	8
#define DISPQ_KINDS	8	/* of interrupts */

static volatile int dispq_stop;

static struct dispq_thread {
	int tid;		/* 0: from here on the table is empty */
	enum { DISPQ_AWAY, DISPQ_WAITS, DISPQ_RUNS, DISPQ_LEAVES } is;
	int cpu, pri, since;	/* since: the step that put it into its queue; at the front: below 0 */
	char mode;
	int passed;		/* it has left the first CPU to one that stood behind one with this priority; -1: it has not */
} dispq_thread[DISPQ_SEEN], *dispq_on[DISPQ_CPUS];
static int dispq_queued, dispq_in_turn;	/* in_turn: each queue is first come, first served */
static int dispq_front;			/* so often a thread went to the front */

struct dispq_step {
	long us, owed, due;
	char what, mode;	/* q, f, r, s, e, or i: an interrupt, and then */
	int  tid, pri, cpu, used;
	long took;		/* so many us the kernel worked on it, */
	int  woke, gives;	/* so many threads came into a queue, and the CPU goes to another one */
	char who[9];
};

/* The last interrupt of each CPU, and what has not come of it yet. */
static struct { long over; int tid, gives, queues; } dispq_intr[DISPQ_CPUS];
static int dispq_queues;	/* steps into a queue, so far */

/* The table of the interrupts: a row for each kind. */
struct dispq_kind { char who[9]; long came[DISPQ_CPUS], us; };

static void dispq_worker(long me)
{
	while (!dispq_stop) cpu_sum[me % CPU_THREADS] = cpu_work((uint64_t)me, 10000);
	sys_exit(0);
}

/* The class of all programs is this one from now on. */
static int class_set(const char *name) { return (int)sys_priocntl(0, 0, PC_SETDFLCL, (void *)(uintptr_t)name); }

static int class_is(const char *name)
{
	char now[PC_CLNMSZ];
	return sys_priocntl(0, 0, PC_GETDFLCL, now) == 0 && !strcmp(now, name);
}

/* A look at /proc/dispq ends the record and begins the next.  One at /proc/runq does not. */
static char *dispq_look(const char *file)
{
	static char text[192 * 1024];		/* 2048 steps of 75 characters, and who waits now */
	int fd = open(file, 0), n = 0, got;
	if (fd < 0) return NULL;
	while (n < (int)sizeof(text) - 1
	    && (got = (int)read(fd, text + n, sizeof(text) - 1 - (size_t)n)) > 0) n += got;
	close(fd);
	text[n] = 0;
	return text;
}

/* The record in it, behind the line with the names of the columns, or NULL. */
static char *dispq_record(char *text)
{
	char *at = text ? strstr(text, "\nrecord, begun ") : NULL;
	for (int i = 0; at && i < 2; i++) at = strchr(at + 1, '\n');
	return at;
}

/* A number of ms, "-1.23", in hundredths: -123.  Where a line has no more of them, 0. */
static long dispq_ms(char **at)
{
	char *p = *at;
	long n = 0;
	while (*p == ' ') p++;
	const int minus = *p == '-';
	for (p += minus; *p == '.' || (*p >= '0' && *p <= '9'); p++)
		if (*p != '.') n = n * 10 + *p - '0';
	*at = p;
	return minus ? -n : n;
}

/* The rest of the line of an interrupt: "-  2  109  clock  3  switch". */
static char *dispq_interrupt(char *p, struct dispq_step *s)
{
	size_t n = 0;
	while (*p == ' ' || *p == '-') p++;
	s->cpu  = (int)strtol(p, &p, 10);
	s->took = strtol(p, &p, 10);
	while (*p == ' ') p++;
	for (; *p > ' '; p++)
		if (n < sizeof(s->who) - 1) s->who[n++] = *p;
	s->who[n] = 0;
	s->woke = (int)strtol(p, &p, 10);
	while (*p == ' ') p++;
	s->gives = *p == 's';
	return p;
}

/* The next line of the record.  0: that was the last one, an empty line follows. */
static int dispq_next(char **at, struct dispq_step *s)
{
	char *p = *at;
	if (*p != '\n' || p[1] == '\n' || !p[1]) return 0;
	s->us = strtol(p, &p, 10);
	while (*p == ' ') p++;
	s->what = *p;
	while (*p > ' ') p++;
	s->tid = (int)strtol(p, &p, 10);
	if (s->what == 'i') {
		for (p = dispq_interrupt(p, s); *p && *p != '\n'; ) p++;
		*at = p;
		return 1;
	}
	s->pri = (int)strtol(p, &p, 10);
	while (*p == ' ') p++;
	if (*p == '-') { s->cpu = -1; p++; }
	else s->cpu = (int)strtol(p, &p, 10);
	s->used = (int)strtol(p, &p, 10);	/* so many ms of its turn */
	while (*p == ' ') p++;
	s->mode = *p;				/* user, call, kernel, new */
	while (*p > ' ') p++;
	s->owed = dispq_ms(&p);			/* in the class EEVDF: what it is owed, */
	s->due  = dispq_ms(&p);			/* and how far away its deadline is */
	while (*p && *p != '\n') p++;
	*at = p;
	return 1;
}

static struct dispq_thread *dispq_of(int tid)
{
	struct dispq_thread *t = dispq_thread;
	while (t->tid && t->tid != tid && t < &dispq_thread[DISPQ_SEEN - 1]) t++;
	t->tid = tid;
	return t;
}

/* The rows of /proc/cpuload, or 0 when they are not together the number above them. */
static int dispq_kinds(struct dispq_kind row[DISPQ_KINDS])
{
	const int cpus = (int)cpu_count();
	const char *line = cpu_says("\ninterrupts: ");
	long all = 0;
	int n = 0;
	char *p;
	if (!line) return 0;
	const long said = strtol(line, &p, 10);
	for (int i = 0; p && i < 2; i++) p = strchr(p + (i > 0), '\n');	/* over the names of the columns */
	while (p && p[1] == ' ' && n < DISPQ_KINDS) {
		struct dispq_kind *k = &row[n++];
		size_t length = 0;
		memset(k, 0, sizeof(*k));
		for (p++; *p == ' '; p++) ;
		for (p = strchr(p, ' '); *p == ' '; p++) ;	/* over the number of the interrupt */
		for (; *p > ' '; p++)
			if (length < sizeof(k->who) - 1) k->who[length++] = *p;
		for (int i = 0; i < cpus && i < DISPQ_CPUS; i++) all += k->came[i] = strtol(p, &p, 10);
		k->us = strtol(p, &p, 10);
	}
	return all == said ? n : 0;
}

/* What an interrupt has said has to come before the next step of its CPU, or with it. */
static const char *dispq_came(const struct dispq_step *s)
{
	__typeof__(&dispq_intr[0]) i = &dispq_intr[s->cpu];
	if (s->us < i->over) return "comes while an interrupt is still at work there";
	if (dispq_queues < i->queues) return "comes before the threads that the last interrupt has woken";
	if (i->gives && (s->what != 'r' || s->tid == i->tid)) return "comes, but the last interrupt gave the CPU away";
	i->gives = 0;
	return NULL;
}

/* What does not fit, or NULL. */
static const char *dispq_play(const struct dispq_step *s, int number)
{
	if (s->what != 'q' && s->what != 'f' && s->cpu >= 0 && s->cpu < DISPQ_CPUS) {
		const char *wrong = dispq_came(s);
		if (wrong) return wrong;
	}
	if (s->what == 'i') {
		if (s->cpu < 0 || s->cpu >= DISPQ_CPUS) return "is stopped on no CPU";
		if (s->tid != (dispq_on[s->cpu] ? dispq_on[s->cpu]->tid : 0)) return "is stopped, but was not there";
		dispq_intr[s->cpu].over   = s->us + s->took;
		dispq_intr[s->cpu].tid    = s->tid;
		dispq_intr[s->cpu].gives  = s->gives;
		dispq_intr[s->cpu].queues = dispq_queues + s->woke;
		return NULL;
	}
	struct dispq_thread *t = dispq_of(s->tid);
	if (s->what == 'q' || s->what == 'f') {
		const int front = s->what == 'f', ran = t->is == DISPQ_RUNS || t->is == DISPQ_LEAVES;
		dispq_queues++;
		/* Who has waited a second goes into a higher queue. */
		if (t->is == DISPQ_WAITS && s->pri <= t->pri) return "waited already";
		if (s->mode == 'n' && t->is != DISPQ_AWAY) return "is not new";
		if (t->is == DISPQ_LEAVES && t->passed >= s->pri) return "left the first CPU to one that was not the first";
		/* `since` is 0 when it was on its way from its CPU to its queue as the record began. */
		if (front && (!dispq_in_turn || !(ran || !t->since) || s->mode != 'u'))
			return "goes to the front, but did not compute";
		/* After its turn it has a new one and has used nothing of it.  On the first CPU equals take turns with
		 * each tick, so there it may go to the end with a part of its turn. */
		if (!front && dispq_in_turn && ran && t->cpu && s->mode == 'u' && s->used)
			return "goes to the end, but its turn was not over";
		if (t->is == DISPQ_RUNS) dispq_on[t->cpu] = NULL;
		*t = (struct dispq_thread){ s->tid, DISPQ_WAITS, 0, s->pri, front ? -number : number, s->mode, -1 };
		dispq_queued = 1;
		dispq_front += front;
		return NULL;
	}
	if (s->cpu < 0 || s->cpu >= DISPQ_CPUS) return "has no CPU";
	if (s->what == 'r') {
		if (s->cpu && s->mode != 'u') return "is in the kernel, but not on the first CPU";
		if (t->is == DISPQ_RUNS && t->cpu == s->cpu) {
			/* No step: the clock saw that a system call began, or ended. */
			if (s->cpu || s->mode == t->mode) return "runs there already";
			t->mode = s->mode;
			return NULL;
		}
		/* The first lines say who runs already. */
		if (t->is != DISPQ_WAITS && (t->is != DISPQ_AWAY || dispq_queued || dispq_on[s->cpu]))
			return "had not waited";
		int passed = -1;
		for (int i = 0; s->cpu == 0 && t->is == DISPQ_WAITS && i < DISPQ_SEEN; i++) {
			const struct dispq_thread *o = &dispq_thread[i];
			if (o->is != DISPQ_WAITS
			 || !(o->pri > t->pri || (dispq_in_turn && o->pri == t->pri && o->since < t->since)))
				continue;
			if (!dispq_in_turn || o->mode != 'u' || s->mode == 'u' || !dispq_on[0]) return "was not the first";
			if (o->pri > passed) passed = o->pri;
		}
		if (dispq_on[s->cpu]) {
			dispq_on[s->cpu]->is     = DISPQ_LEAVES;
			dispq_on[s->cpu]->passed = passed;
		}
		dispq_on[s->cpu] = t;
		*t = (struct dispq_thread){ s->tid, DISPQ_RUNS, s->cpu, s->pri, number, s->mode, -1 };
		return NULL;
	}
	if (t->is != DISPQ_RUNS || t->cpu != s->cpu) return "did not run there";
	if (s->mode == 'u') return "leaves out of user mode";
	dispq_on[s->cpu] = NULL;
	t->is = DISPQ_AWAY;
	return NULL;
}

static int test_dispq(void)
{
	long tid[DISPQ_THREADS], first = -1, last = 0;
	int started = 0, steps = 0, seen = 0, lowest = 63, computing = 0, intrs = 0, woke = 0, gave = 0;
	const int cpus = (int)cpu_count();
	const char *wrong = NULL;
	struct dispq_step s = { 0 };
	static struct dispq_kind before[DISPQ_KINDS], after[DISPQ_KINDS], found[DISPQ_KINDS];

	dispq_stop = dispq_queued = dispq_queues = dispq_front = 0;
	dispq_in_turn = !class_is("EEVDF");
	memset(dispq_thread, 0, sizeof(dispq_thread));
	memset(dispq_on, 0, sizeof(dispq_on));
	memset(dispq_intr, 0, sizeof(dispq_intr));
	memset(found, 0, sizeof(found));
	for (; started < DISPQ_THREADS; started++)
		if ((tid[started] = sys_spawn(dispq_worker, started)) < 0) break;
	idle_nap(50);
	const unsigned began = cpu_ms();
	const int kinds = dispq_kinds(before);
	char *text = dispq_look("/proc/dispq");
	idle_nap(DISPQ_MS);
	if (text) text = dispq_look("/proc/dispq");
	const int again = dispq_kinds(after);
	const unsigned lasted = cpu_ms() - began;
	dispq_stop = 1;
	for (int i = 0; i < started; i++) sys_wait((int)tid[i]);
	if (!text) { puts("dispq: FAIL no /proc/dispq"); return 1; }
	if (started < DISPQ_THREADS) { puts("dispq: FAIL spawn"); return 1; }

	char *at = dispq_record(text);
	while (at && !wrong && dispq_next(&at, &s)) {
		steps++;
		wrong = s.tid < (s.what != 'i') ? "is no thread" : s.us < last ? "comes before the step above it"
		      : dispq_play(&s, steps);
		if (s.what == 'i') {
			int k = 0;
			while (k < kinds && strcmp(before[k].who, s.who)) k++;
			if (k == kinds) wrong = "is stopped by one that /proc/cpuload does not know";
			if (wrong) break;
			found[k].came[s.cpu]++;
			found[k].us += s.took;
			intrs++;
			woke += s.woke > 0;
			gave += s.gives;
			last  = s.us;
			continue;
		}
		for (int i = 0; i < started; i++) {
			if (s.tid != (int)tid[i]) continue;
			if (s.mode == 'k') wrong = "is not the kernel's";
			computing += s.mode == 'u';
		}
		if (first < 0) first = s.us;
		last = s.us;
		if (s.pri < lowest) lowest = s.pri;
	}
	if (wrong) {
		printf("dispq: FAIL step %d, at %ld us: thread %d %s (step '%c', priority %d, CPU %d, "
		       "mode '%c')\n", steps, s.us, s.tid, wrong, s.what, s.pri, s.cpu, s.mode);
		return 1;
	}
	/* /proc/cpuload was read before the record and after it, so it counted all of them, and their time.
	 * That is the time in the record, of which each line leaves out less than a microsecond, and a little
	 * more.  The clock came to each CPU that computed, once in 10 ms at most. */
	for (int k = 0; k < kinds && again == kinds; k++) {
		const long us = after[k].us - before[k].us, clock = !strcmp(before[k].who, "clock");
		long lines = 0;
		for (int i = 0; i < cpus && i < DISPQ_CPUS; i++) {
			const long came = after[k].came[i] - before[k].came[i];
			lines += found[k].came[i];
			if (came < found[k].came[i]
			 || (clock && (came > (long)lasted / 10 + 2 || (i < DISPQ_THREADS && !found[k].came[i]))))
				wrong = before[k].who;
		}
		if (us < found[k].us || (clock && us / 2 > found[k].us + lines)) wrong = before[k].who;
	}
	if (!kinds || again != kinds || wrong || !woke || !gave) {
		printf("dispq: FAIL the interrupts in /proc/cpuload do not add up, or are not those of the record "
		       "(%s; %d kinds, then %d; %d interrupts, %d woke a thread, %d gave the CPU away)\n",
		       wrong ? wrong : "all", kinds, again, intrs, woke, gave);
		return 1;
	}
	for (int i = 0; i < started; i++) {
		seen += dispq_of((int)tid[i])->is != DISPQ_AWAY;	/* they never sleep */
	}
	/* This program slept meanwhile, and then it has displaced one of them. */
	if (dispq_in_turn && !dispq_front) { puts("dispq: FAIL nobody went to the front of its queue"); return 1; }
	if (steps < DISPQ_THREADS || seen < DISPQ_THREADS || computing < DISPQ_THREADS) {
		printf("dispq: FAIL %d steps, %d of the %d threads that compute are in them, "
		       "%d times in user mode\n", steps, seen, DISPQ_THREADS, computing);
		return 1;
	}
	printf("dispq: PASS (%d steps in %ld ms fit together, %d of them interrupts: %d woke a thread, %d gave "
	       "the CPU away; %d times a thread went to the front of its queue; CPUs %d, threads that compute %d, "
	       "lowest queue %d)\n", steps, (last - first) / 1000, intrs, woke, gave, dispq_front, cpus, DISPQ_THREADS,
	       lowest);
	return 0;
}

/* ---- queues: busy programs go down through the run queues, and up (ADR-0033)
 *
 * Threads compute, two more than there are CPUs, so there is always one that
 * waits.  The scheduler's record says in which queue.  In a second it has to be
 * each queue from 25 down to 0, and then a high one again.  A machine that does
 * not keep up gets more seconds.  The last thread starts while the record runs,
 * and its first queue has to be that of programs, 30, and not the kernel's.
 * All this is the class TS, so the programs are in that one while the test runs.
 */
#define QUEUES_SECONDS	10
#define QUEUES_THREADS	(DISPQ_CPUS + 2)

static int test_queues(void)
{
	long tid[QUEUES_THREADS];
	int before[QUEUES_THREADS];
	const int all = (int)cpu_count() + 2, equal = class_is("EEVDF");
	int started = 0, seconds = 0, ups = 0, first = -1, in_kernels = 0;
	unsigned seen = 0;			/* bit 0: queue 0, bit 1: queue 5, ... */
	struct dispq_step s = { 0 };

	if (all > QUEUES_THREADS) { puts("queues: FAIL more CPUs than the test knows"); return 1; }
	dispq_stop = 0;
	class_set("TS");
	for (; started < all - 1; started++)
		if ((tid[started] = sys_spawn(dispq_worker, started)) < 0) break;
	char *text = dispq_look("/proc/dispq");
	if (started == all - 1 && (tid[started] = sys_spawn(dispq_worker, started)) >= 0) started++;
	while (text && started == all && ((seen & 0x3f) != 0x3f || !ups) && seconds < QUEUES_SECONDS) {
		seconds++;
		idle_nap(1000);
		text = dispq_look("/proc/dispq");
		char *at = dispq_record(text);
		for (int i = 0; i < started; i++) before[i] = -1;
		while (at && dispq_next(&at, &s)) {
			if (s.what != 'q') continue;
			in_kernels += (s.mode == 'u' || s.mode == 'c') && s.pri >= 50;
			for (int i = 0; i < started; i++) {
				if (s.tid != (int)tid[i]) continue;
				if (s.mode == 'n') first = s.pri;
				ups += before[i] >= 0 && before[i] <= 10 && s.pri >= 20;
				before[i] = s.pri;
				seen |= 1u << s.pri / 5;
			}
		}
	}
	dispq_stop = 1;
	for (int i = 0; i < started; i++) sys_wait((int)tid[i]);
	if (equal) class_set("EEVDF");
	if (!text) { puts("queues: FAIL no /proc/dispq"); return 1; }
	if (started < all) { puts("queues: FAIL spawn"); return 1; }
	if (first != 30 || in_kernels) {
		printf("queues: FAIL a new thread waits in queue %d, and programs %d times in one of the "
		       "kernel\n", first, in_kernels);
		return 1;
	}
	if ((seen & 0x3f) != 0x3f || !ups) {
		printf("queues: FAIL in %d s the threads that compute have waited in", seconds);
		for (int pri = 60; pri >= 0; pri -= 5)
			if (seen >> pri / 5 & 1) printf(" %d", pri);
		printf(", and went up %d times\n", ups);
		return 1;
	}
	printf("queues: PASS (%d threads on %d CPUs: a new one waits in 30, busy ones in 25, 20, 15, 10, 5 "
	       "and 0; up again %d times in %d s)\n", all, all - 2, ups, seconds);
	return 0;
}

/* ---- eevdf: two schedulers, and the switch between them (ADR-0034) ---------
 *
 * Threads compute, twice as many as there are CPUs, and one more computes 40 ms
 * and naps, again and again.  In the class TS this one gets more time than the
 * others.  In the class EEVDF it does not, and the others all get the same.
 *
 * Between the two measurements the class changes 50 times while all of them run,
 * and with several CPUs many times more, as fast as it goes: sooner or later the
 * clock of another CPU ticks in the middle of a change (ADR-0035).  When that left
 * a thread with a wrong priority, the kernel says so on the console at the next
 * change, and `make test` looks for the line.  A thread that got lost, or a wrong
 * account, shows in the second measurement.  At the end the accounts have to add
 * up: what some are owed, others got too much.
 *
 * Then one computes alone, and is looked at ten times.  Its turn goes by, though
 * nobody waits: its deadline is near, and then far away again (ADR-0040).  A turn
 * lasts 20 ms, and the looks come 7 ms apart, so they find it at different moments.
 *
 * A turn ends only when the clock interrupts.  Where not even half of its interrupts
 * come, who got how much says nothing about the kernel, and is not judged (ADR-0069).
 */
#define EEVDF_MS	2000	/* so long each class is measured */
#define EEVDF_THREADS	(2 * DISPQ_CPUS + 1)
#define EEVDF_CHANGES	50
#define EEVDF_FAST	(alone ? 500000 : 50000)	/* 10 seconds, or 1 */
#define EEVDF_TICK_MS	10
#define EEVDF_LOOK_MS	7	/* between two looks at a turn of 20 ms */

static uint64_t eevdf_clock(void)
{
	uint64_t t;
	__asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r"(t));
	return t;
}

/* 40 ms of its own time: a jump of the clock says that others had the CPU. */
static void eevdf_naps(long me)
{
	uint64_t hz, had = 0, last;
	__asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(hz));
	for (last = eevdf_clock(); !dispq_stop; ) {
		cpu_sum[me % CPU_THREADS] = cpu_work((uint64_t)me, 1000);
		const uint64_t now = eevdf_clock();
		if (now - last < hz / 1000) had += now - last;
		last = now;
		if (had < hz / 25) continue;
		idle_nap(EEVDF_TICK_MS);
		had  = 0;
		last = eevdf_clock();
	}
	sys_exit(0);
}

/* The CPU time that the threads have used, in ms, from /proc/ps. */
static int eevdf_times(const long *tid, int n, long *ms)
{
	static char text[32 * 1024];
	int fd = open("/proc/ps", 0), len = 0, got, found = 0;
	if (fd < 0) return 0;
	while (len < (int)sizeof(text) - 1
	    && (got = (int)read(fd, text + len, sizeof(text) - 1 - (size_t)len)) > 0) len += got;
	close(fd);
	text[len] = 0;
	for (char *line = strchr(text, '\n'); line; line = strchr(line + 1, '\n')) {
		char *p;
		const long t = strtol(line + 1, &p, 10);
		int i = 0;
		while (i < n && tid[i] != t) i++;
		if (t <= 0 || i == n) continue;
		for (int word = 0; word < 3; word++) {	/* the state, the priority and the class */
			while (*p == ' ') p++;
			while (*p > ' ') p++;
		}
		ms[i] = strtol(p, &p, 10) * 1000;
		if (*p == '.') ms[i] += strtol(p + 1, NULL, 10) * 10;
		found++;
	}
	return found == n;
}

/* How much each thread gets in EEVDF_MS, and how often the clock comes meanwhile. */
static int eevdf_measure(const long *tid, int n, long *ms, long *came)
{
	long before[EEVDF_THREADS];
	const long clock = turn_clock();
	if (clock < 0 || !eevdf_times(tid, n, before)) return 0;
	idle_nap(EEVDF_MS);
	if (!eevdf_times(tid, n, ms)) return 0;
	for (int i = 0; i < n; i++) ms[i] -= before[i];
	*came += turn_clock() - clock;
	return 1;
}

/* Who runs and who waits now: the end of the line with the names of the columns, or NULL. */
static char *eevdf_now(void)
{
	char *text = dispq_look("/proc/runq"), *at = text ? strstr(text, "  US  STEP") : NULL;
	return at ? strchr(at, '\n') : NULL;
}

/* What all are owed together, in hundredths of a ms: 0, but for the rounding. */
static long eevdf_owed(void)
{
	struct dispq_step s = { 0 };
	long sum = 0;
	char *at = eevdf_now();
	if (!at) return -1000000;
	while (dispq_next(&at, &s)) sum += s.owed;
	return sum;
}

/* One computes alone.  From how far to how near its deadline is seen, in hundredths of a ms; -1: no thread. */
static long eevdf_alone(void)
{
	long near = 1000000, far = -1000000;
	uint64_t hz;
	__asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(hz));
	dispq_stop = 0;
	const long tid = sys_spawn(dispq_worker, 0);
	if (tid < 0) return -1;
	idle_nap(100);
	const uint64_t begin = eevdf_clock();
	for (uint64_t i = 1; i <= 10; i++) {
		struct dispq_step s = { 0 };
		for (char *at = eevdf_now(); at && dispq_next(&at, &s); ) {
			if (s.tid != tid) continue;
			if (s.due < near) near = s.due;
			if (s.due > far)  far  = s.due;
		}
		while (eevdf_clock() - begin < i * EEVDF_LOOK_MS * hz / 1000) { }	/* a nap ends at a tick */
	}
	dispq_stop = 1;
	sys_wait((int)tid);
	return far - near;
}

static const char *eevdf_calls(void)
{
	char name[PC_CLNMSZ];
	if (class_set("SYS") != -1 || class_set("FSS") != -1 || class_set("") != -1)
		return "a class that is not for programs was taken";
	if (sys_priocntl(0, 0, 0, name) != -1 || sys_priocntl(0, 0, PC_GETDFLCL, (void *)8) != -1)
		return "priocntl took a wrong function or address";
	return NULL;
}

static int test_eevdf(void)
{
	long tid[EEVDF_THREADS], ts[EEVDF_THREADS], eq[EEVDF_THREADS], owed = 0;
	const int equal = class_is("EEVDF"), busy = 2 * (int)cpu_count(), all = busy + 1;
	int started = 0, ok, set = 1;
	long changes = 1, came = 0;
	const char *wrong = eevdf_calls();

	if (all > EEVDF_THREADS) { puts("eevdf: FAIL more CPUs than the test knows"); return 1; }
	dispq_stop = 0;
	for (; started < all; started++)
		if ((tid[started] = sys_spawn(started < busy ? dispq_worker : eevdf_naps, started)) < 0) break;
	class_set("TS");
	set &= class_is("TS");
	idle_nap(100);
	ok = started == all && eevdf_measure(tid, all, ts, &came);
	for (int i = 0; i < EEVDF_CHANGES; i++, changes++) {
		class_set(i % 2 ? "TS" : "EEVDF");
		idle_nap(EEVDF_TICK_MS);
	}
	for (long i = 0; busy > 2 && i < EEVDF_FAST; i++, changes++)
		class_set(i % 2 ? "TS" : "EEVDF");
	class_set("EEVDF");
	set &= class_is("EEVDF");
	idle_nap(100);
	ok = ok && eevdf_measure(tid, all, eq, &came);
	/* A thread on its way from a CPU into the queue is in no list for a moment. */
	for (int i = 0; ok && i < 10; i++)
		if ((owed = eevdf_owed()) > -100 && owed < 100) break;
	dispq_stop = 1;
	for (int i = 0; i < started; i++) sys_wait((int)tid[i]);
	const long moves = eevdf_alone();
	class_set(equal ? "EEVDF" : "TS");
	if (wrong) { printf("eevdf: FAIL %s\n", wrong); return 1; }
	if (!set) { puts("eevdf: FAIL the class did not change"); return 1; }
	if (!ok) { puts("eevdf: FAIL spawn, or a thread is not in /proc/ps, or the clock not in /proc/cpuload"); return 1; }

	long sum[2] = { 0, 0 }, least = eq[0], most = eq[0];
	for (int i = 0; i < busy; i++) {
		sum[0] += ts[i];
		sum[1] += eq[i];
		if (eq[i] < least) least = eq[i];
		if (eq[i] > most)  most  = eq[i];
	}
	const long in_ts = sum[0] / busy, in_eq = sum[1] / busy;
	const int wanted = 2 * EEVDF_MS / EEVDF_TICK_MS, punctual = came > wanted / 2;
	if (punctual && ts[busy] * 10 < in_ts * 12)
		wrong = "in TS the one that naps got too little";
	else if (punctual && most - least > in_eq / 10 + 2 * EEVDF_TICK_MS)
		wrong = "in EEVDF they did not get the same";
	else if (eq[busy] > in_eq + in_eq / 10 + EEVDF_TICK_MS)
		wrong = "in EEVDF the one that naps got more";
	else if (owed <= -100 || owed >= 100)
		wrong = "the accounts do not add up";
	else if (moves < 100 * EEVDF_TICK_MS / 2)
		wrong = "the turn of one that computes alone does not go by";
	printf("eevdf: %s%s (%d threads compute, one naps too, %d ms each; TS: %ld ms, the one that naps %ld; "
	       "%ld changes; EEVDF: %ld to %ld ms, the one that naps %ld; owed together %ld us; "
	       "one alone: its deadline moves by %ld ms; the clock came %ld times of %d%s)\n",
	       wrong ? "FAIL " : "PASS", wrong ? wrong : "",
	       busy, EEVDF_MS, in_ts, ts[busy], changes, least, most, eq[busy], owed * 10, moves / 100,
	       came, wanted, punctual ? "" : ", so who got how much is not judged");
	return wrong != NULL;
}

/* ---- rename: another name for a file or a directory (ADR-0035) ------------- */

#define REN	"/home/.r"

/* The file has this text and nothing else. */
static int file_is(const char *path, const char *want)
{
	char got[32];
	const int fd = open(path, 0);
	if (fd < 0) return 0;
	const long n = read(fd, got, sizeof(got));
	close(fd);
	return n == (long)strlen(want) && !memcmp(got, want, (size_t)n);
}

static int file_make(const char *path, const char *text)
{
	const size_t n = strlen(text);
	const int fd = creat(path) < 0 ? -1 : open(path, 0);
	if (fd < 0) return 0;
	const int ok = write(fd, text, n) == (long)n;
	close(fd);
	return ok;
}

static const char *rename_names(void)
{
	const char *bad = 0;
	char text[8] = "";
	if (mkdir(REN) < 0 || mkdir(REN "/d") < 0) return "cannot make " REN;

	JOB_MUST(file_make(REN "/a", "one") && rename(REN "/a", REN "/b") == 0
	         && file_is(REN "/b", "one") && names_in(REN) == 2, "a file did not get its new name");
	const int fd = open(REN "/b", 0);
	JOB_MUST(file_make(REN "/c", "two") && rename(REN "/c", REN "/b") == 0
	         && file_is(REN "/b", "two") && names_in(REN) == 2, "a file did not get a name that was taken");
	JOB_MUST(fd >= 0 && read(fd, text, sizeof(text)) == 3 && !memcmp(text, "one", 3),
	         "whoever had the file open that was there has lost it");
	if (fd >= 0) close(fd);
	JOB_MUST(rename(REN "/b", REN "/b") == 0 && file_is(REN "/b", "two"), "the same name again");
	JOB_MUST(rename(REN "/b", REN "/d/b") == 0 && file_is(REN "/d/b", "two") && names_in(REN) == 1,
	         "a file did not go into another directory");
	JOB_MUST(rename(REN "/d", REN "/e") == 0 && file_is(REN "/e/b", "two") && names_in(REN) == 1,
	         "a directory did not get a new name");

	JOB_MUST(file_make(REN "/f", "three") && rename(REN "/e", REN "/e/e") == -1, "a directory went into itself");
	JOB_MUST(rename(REN "/f", REN "/e") == -1, "a file went over a directory");
	JOB_MUST(rename(REN "/e", REN "/f") == -1, "a directory went over a file");
	JOB_MUST(rename(REN "/none", REN "/f") == -1, "a file that is not there got a name");
	JOB_MUST(rename(REN "/f", REN "/a-name-that-has-28-letters..") == -1, "a name of 28 letters was taken");
	JOB_MUST(rename(REN "/f", "/usr/bin/.r") == -1 && errno == EXDEV, "another disk is not told with EXDEV");
	JOB_MUST(file_is(REN "/f", "three") && file_is(REN "/e/b", "two") && names_in(REN) == 2,
	         "what was refused changed something");
	return bad;
}

static int test_rename(void)
{
	const char *bad = rename_names();
	unlink(REN "/e/b"); unlink(REN "/d/b"); unlink(REN "/a"); unlink(REN "/b"); unlink(REN "/c"); unlink(REN "/f");
	rmdir(REN "/d"); rmdir(REN "/e");
	JOB_MUST(rmdir(REN) == 0, REN " cannot be removed");
	if (bad) printf("rename: FAIL %s\n", bad);
	else     puts("rename: PASS (a new name, one that was taken, another directory, a directory; 6 refused)");
	return bad ? 1 : 0;
}

/* ---- pipefull: a full pipe, and the caller decides whether it waits (ADR-0037) --
 *
 * A pipe is full with 16 KB, and it takes data again when 8 KB are left.  A write
 * waits meanwhile, or with O_NONBLOCK it says EAGAIN at once.  When nobody can
 * read any more it says EPIPE, and SIGPIPE ends a program that has not said
 * anything else.
 */
#define FULL_AT		(16 * 1024)
#define FULL_BYTES	(256 * 1024)

static unsigned char *full_data;
static volatile long full_answer;		/* 0: the thread is still at it */
static volatile int full_told;

static void full_tell(int sig)
{
	(void)sig;
	full_told++;
}

/* Writes everything with one call.  It gives up its own copy of the reader's end,
 * or the pipe would still have a reader when the real one has gone. */
static void full_writer(long ends)
{
	struct sigaction ign = { .sa_handler = SIG_IGN_PTR }, tell = { .sa_handler = full_tell };
	sys_sigaction(SIGPIPE, &ign, 0);	/* a new thread has none of its starter's */
	sys_sigaction(SIGHUP, &tell, 0);
	sys_close((int)(ends >> 16));
	full_answer = sys_write((int)(ends & 0xffff), full_data, FULL_BYTES);
	sys_exit(0);
}

static long full_start(const int *p)
{
	full_answer = 0;
	const long tid = sys_spawn(full_writer, (long)p[0] << 16 | p[1]);
	idle_nap(50);
	return tid;
}

static int full_again(long answer)
{
	const int why = errno;
	errno = 0;
	return answer == -1 && why == EAGAIN;
}

#define FULL_WAIT_MS	3000		/* for what has to be there, or to come */

/* n bytes come out of fd, each as it went in. */
static int full_take(int fd, unsigned long from, unsigned long n)
{
	unsigned char buf[1024];
	while (n) {
		const long got = read_in(fd, buf, n < sizeof(buf) ? n : sizeof(buf), FULL_WAIT_MS);
		if (got <= 0 || memcmp(buf, full_data + from, (size_t)got)) return 0;
		from += (unsigned long)got;
		n    -= (unsigned long)got;
	}
	return 1;
}

static const char *full_pipe(void)
{
	const char *bad = 0;
	struct strbuf one = { .maxlen = 0, .len = 1, .buf = full_data };
	char c;
	long tid;
	int p[2], d;
	if (pipe(p) < 0 || (d = dup(p[0])) < 0) return "no pipe";

	JOB_MUST(fcntl(p[0], F_GETFL) == 0, "a new pipe does not wait");
	JOB_MUST(fcntl(d, F_SETFL, O_NONBLOCK) == 0 && fcntl(p[0], F_GETFL) == O_NONBLOCK,
	         "the flag set through dup is not there");
	JOB_MUST(fcntl(p[1], F_GETFL) == 0, "the other end changed as well");
	JOB_MUST(full_again(read(p[0], &c, 1)), "O_NONBLOCK: an empty pipe does not say EAGAIN");

	(void)fcntl(p[1], F_SETFL, O_NONBLOCK);
	JOB_MUST(write(p[1], full_data, FULL_BYTES) == FULL_AT, "O_NONBLOCK: a pipe does not take 16 KB");
	JOB_MUST(full_again(write(p[1], full_data, 1)) && full_again(putmsg(p[1], NULL, &one, 0)),
	         "O_NONBLOCK: a full pipe does not say EAGAIN");
	JOB_MUST(full_take(p[0], 0, FULL_AT / 4) && full_again(write(p[1], full_data, 1)),
	         "a pipe goes on before it is half empty");
	JOB_MUST(full_take(p[0], FULL_AT / 4, FULL_AT / 4) && write(p[1], full_data, 1) == 1,
	         "a pipe that is half empty takes nothing");
	JOB_MUST(full_take(p[0], FULL_AT / 2, FULL_AT / 2) && full_take(p[0], 0, 1)
	         && full_again(read(p[0], &c, 1)), "other bytes came out than went in");

	close(d);
	(void)fcntl(p[0], F_SETFL, 0);
	(void)fcntl(p[1], F_SETFL, 0);
	tid = full_start(p);
	JOB_MUST(tid > 0 && !full_answer, "the writer did not wait at a full pipe");
	JOB_MUST(full_take(p[0], 0, FULL_BYTES), "the writer that waited sent something else");
	JOB_MUST(sys_wait((int)tid) == 0 && full_answer == FULL_BYTES, "its write did not say 256 KB");

	tid = full_start(p);
	JOB_MUST(tid > 0 && !full_answer, "the second writer did not wait");
	if (tid > 0) (void)sys_kill((int)tid, SIGTERM);
	(void)sys_wait((int)tid);
	JOB_MUST(!full_answer, "a signal did not end the wait");
	JOB_MUST(full_take(p[0], 0, FULL_AT), "what it wrote before the signal is not there");

	/* A signal with a handler: the program goes on.  The first writer has sent 16 KB before it,
	 * the second one nothing. */
	full_told = 0;
	for (int i = 0; i < 2; i++) {
		tid = full_start(p);
		JOB_MUST(tid > 0 && !full_answer, "a writer did not wait for the signal");
		if (tid > 0) (void)sys_kill((int)tid, SIGHUP);
		(void)sys_wait((int)tid);
		JOB_MUST(full_told == i + 1, "the handler was not called");
		JOB_MUST(full_answer == (i ? -EINTR : FULL_AT),
		         i ? "a signal before the first byte does not say EINTR"
		           : "a signal after 16 KB does not say 16 KB");
	}
	JOB_MUST(full_take(p[0], 0, FULL_AT), "the bytes before the signal are not there");

	tid = full_start(p);
	JOB_MUST(tid > 0 && !full_answer, "the third writer did not wait");
	close(p[0]);
	(void)sys_wait((int)tid);
	JOB_MUST(full_answer == FULL_AT, "the writer still waits, and its reader has gone");
	JOB_MUST(write(p[1], full_data, 1) == -1 && errno == EPIPE, "a pipe without a reader does not say EPIPE");
	close(p[1]);

	/* A program that has said nothing about SIGPIPE. */
	const int pid = fork();
	if (pid == 0) {
		struct sigaction dfl = { .sa_handler = SIG_DFL_PTR };
		sys_sigaction(SIGPIPE, &dfl, 0);
		if (pipe(p) < 0) _exit(1);
		close(p[0]);
		(void)write(p[1], full_data, 1);
		_exit(2);
	}
	int word = 0;
	JOB_MUST(pid > 0 && waitpid(pid, &word, 0) == pid && (word & 0x7f) == SIGPIPE,
	         "SIGPIPE does not end a program that writes for nobody");
	return bad;
}

/* Two threads write at one time, each its own letter: one PIPE_BUF bytes with each call, the other
 * 3000, so that the pipe is full in the middle of a piece.  No piece may have bytes of the other
 * writer in it (write(2)). */
#define FULL_PIECES	64

static const int full_size[2] = { 4096, 3000 };
static char full_letters[2][4096];

static void full_letter(long ends)
{
	const int who = (int)(ends >> 24);
	sys_close((int)(ends >> 16 & 0xff));
	for (int i = 0; i < FULL_PIECES; i++)
		(void)sys_write((int)(ends & 0xffff), full_letters[who], (size_t)full_size[who]);
	sys_exit(0);
}

static const char *full_two(void)
{
	static char piece[4096];
	const char *bad = 0;
	int p[2], had[2] = { 0, 0 };
	long tid[2], got;
	if (pipe(p) < 0) return "no pipe";
	for (long i = 0; i < 2; i++) {
		memset(full_letters[i], 'a' + (int)i, sizeof(full_letters[i]));
		tid[i] = sys_spawn(full_letter, i << 24 | (long)p[0] << 16 | p[1]);
	}
	close(p[1]);
	while (!bad && read(p[0], piece, 1) == 1) {
		const int who = piece[0] == 'b', len = full_size[who];
		int n = 1, same = 1;
		while (n < len && (got = read(p[0], piece + n, (size_t)(len - n))) > 0) n += (int)got;
		for (int i = 0; i < n; i++) same &= piece[i] == piece[0];
		JOB_MUST(same && n == len, "pieces of two writers are mixed");
		had[who]++;
	}
	close(p[0]);
	for (int i = 0; i < 2; i++) (void)sys_wait((int)tid[i]);
	JOB_MUST(had[0] == FULL_PIECES && had[1] == FULL_PIECES, "a piece of one of two writers is missing");
	return bad;
}

/* With one descriptor left there is no pipe, and all of it is given back. */
static const char *full_files(void)
{
	const char *bad = 0;
	int fd[16], n = 0, p[2];
	while (n < 16 && (fd[n] = dup(0)) >= 0) n++;
	JOB_MUST(n > 0 && n < 16, "there is no end of descriptors");
	if (n > 0) close(fd[--n]);
	const long before = meminfo("pmm_free_KiB:");
	for (int i = 0; i < 4000 && !bad; i++)
		JOB_MUST(pipe(p) == -1 && errno == EMFILE, "a pipe with one descriptor does not say EMFILE");
	JOB_MUST(before - meminfo("pmm_free_KiB:") < 512, "pipes that failed keep memory");
	JOB_MUST((fd[n] = dup(0)) >= 0, "a pipe that failed keeps a descriptor");
	if (!bad) n++;
	while (n > 0) close(fd[--n]);
	return bad;
}

/* The same on other streams: the driver loop, and a TCP connection to itself. */
static const char *full_streams(void)
{
	const char *bad = 0;
	struct t_tcp_data_req dreq = { .prim = T_TCP_DATA_REQ };
	struct strbuf ctl = { .maxlen = 0, .len = sizeof(dreq), .buf = &dreq };
	struct strbuf dat = { .maxlen = 0, .len = FIND_PIECE, .buf = full_data };
	char c = 0;
	uint16_t port = 0;
	int a = -1, b = -1, sent = 0;

	const int fd = open("/dev/loop", O_NONBLOCK);
	JOB_MUST(fd >= 0 && fcntl(fd, F_GETFL) == O_NONBLOCK, "open does not take O_NONBLOCK");
	JOB_MUST(full_again(read(fd, &c, 1)), "O_NONBLOCK: /dev/loop does not say EAGAIN");
	JOB_MUST(write(fd, "x", 1) == 1 && read(fd, &c, 1) == 1 && c == 'x', "/dev/loop does not send it back");
	if (fd >= 0) close(fd);

	int L = find_listen(&port);
	JOB_MUST(L >= 0 && !find_pair(L, port, &a, &b, NULL), "no TCP connection");
	if (!bad) {
		(void)fcntl(a, F_SETFL, O_NONBLOCK);
		JOB_MUST(full_again(getmsg(a, NULL, &dat, &(int){ 0 })), "O_NONBLOCK: TCP without data does not say EAGAIN");
		while (sent < 100 && putmsg(a, &ctl, &dat, 0) == 0) sent++;
		JOB_MUST(sent > 0 && sent < 100 && errno == EAGAIN, "O_NONBLOCK: a full TCP stream does not say EAGAIN");
	}
	find_close(&a);
	find_close(&b);
	find_close(&L);
	return bad;
}

/* A program that is started gets every open file but the marked ones.  head reads until nobody can
 * write any more, so it stays until this program closes `in`. */
static const char *full_exec(void)
{
	static const char *const argv[] = { "head", 0 };
	const char *bad = 0;
	char said[8] = "";
	int in[2], out[2], a[2], b[2], had[2] = { dup(0), dup(1) };
	if (pipe(in) < 0 || pipe(out) < 0 || pipe(a) < 0 || pipe(b) < 0) return "no pipes";

	JOB_MUST(fcntl(a[1], F_GETFD) == 0 && fcntl(a[1], F_SETFD, FD_CLOEXEC) == 0
	         && fcntl(a[1], F_GETFD) == FD_CLOEXEC, "F_SETFD was not kept");
	(void)fcntl(in[1], F_SETFD, FD_CLOEXEC);
	(void)dup2(in[0], 0);
	(void)dup2(out[1], 1);
	const int tid = execve("/usr/bin/head", argv);
	(void)dup2(had[0], 0);
	(void)dup2(had[1], 1);
	JOB_MUST(tid > 0, "head did not start");
	JOB_MUST(fcntl(a[1], F_GETFD) == FD_CLOEXEC, "the starter lost the mark, or the file");
	close(in[0]); close(out[1]); close(a[1]); close(b[1]); close(had[0]); close(had[1]);
	(void)fcntl(a[0], F_SETFL, O_NONBLOCK);
	(void)fcntl(b[0], F_SETFL, O_NONBLOCK);
	JOB_MUST(read(a[0], said, 1) == 0, "FD_CLOEXEC: the program has the marked file");
	JOB_MUST(full_again(read(b[0], said, 1)), "the program does not have the file without a mark");
	JOB_MUST(write(in[1], "abc", 3) == 3 && read_in(out[0], said, sizeof(said), FULL_WAIT_MS) == 3
	         && !memcmp(said, "abc", 3), "head does not send on what it gets");
	JOB_MUST(full_again(read(b[0], said, 1)), "head has ended too early");
	close(in[1]);
	JOB_MUST(read_in(out[0], said, 1, FULL_WAIT_MS) == 0, "FD_CLOEXEC: head waits for itself");
	if (bad && tid > 0) (void)sys_kill(tid, SIGKILL);
	if (tid > 0) (void)wait(tid);
	JOB_MUST(read(b[0], said, 1) == 0, "head has ended, and its file is still open");
	close(out[0]); close(a[0]); close(b[0]);
	return bad;
}

/* ---- who waits for room is called (ADR-0044): more of push and tcpbig ------------ */

#define WAIT_ROUNDS	100	/* closes, and as many pops, of a module in which messages wait */

/* A pipe that is full to the top, with the module delay on the end that writes: 16 KB wait at the
 * other end, 16 KB in the module, and somebody has asked for room in vain.  1: p is such a pipe. */
static int wait_fill(int *p)
{
	long all = 0, n;
	if (pipe(p) < 0) return 0;
	(void)fcntl(p[1], F_SETFL, O_NONBLOCK);
	if (ioctl(p[1], I_PUSH, push_name("delay")) < 0) return 0;
	while ((n = write(p[1], full_data + all, FULL_AT)) > 0) all += n;
	return full_again(n) && all == 2 * FULL_AT;
}

/* When the module goes, its messages go with it, and it calls the stream head because of the room.
 * After a close the stream head goes too, and its queue has to leave the kernel's list first
 * (ADR-0023).  This test would not see one that stays: the list is worked off before the program
 * goes on, and a queue that is closed is passed over. */
static const char *wait_gone(void)
{
	const char *bad = 0;
	int p[2];
	char c = 0;

	for (int i = 0; i < 2 * WAIT_ROUNDS && !bad; i++) {
		JOB_MUST(wait_fill(p), "a full pipe with delay on it does not hold 32 KB");
		if (!bad && i % 2) {
			JOB_MUST(ioctl(p[1], I_POP, 0) == 0 && full_again(write(p[1], full_data, 1)),
			         "delay was popped, and the full pipe behind it takes data");
			JOB_MUST(full_take(p[0], 0, FULL_AT), "what was through delay is not there");
			JOB_MUST(write(p[1], "y", 1) == 1 && read(p[0], &c, 1) == 1 && c == 'y',
			         "a pipe does not work after delay was popped");
		}
		close(p[1]);
		close(p[0]);
	}
	return bad;
}

static const char *wait_modules(void)
{
	const char *bad = 0;
	char buf[1024];
	long tid, n, got = 0;
	int p[2];

	/* The module that is full goes, with the 16 KB in it. */
	if (pipe(p) < 0) return "no pipe";
	JOB_MUST(ioctl(p[1], I_PUSH, push_name("delay")) == 0, "cannot push delay on a pipe");
	tid = full_start(p);
	JOB_MUST(tid > 0 && !full_answer, "the writer does not wait for delay");
	JOB_MUST(ioctl(p[1], I_POP, 0) == 0, "delay cannot be popped while a writer waits");
	while (got < FULL_BYTES - FULL_AT && (n = read_in(p[0], buf, sizeof(buf), FULL_WAIT_MS)) > 0) got += n;
	JOB_MUST(got == FULL_BYTES - FULL_AT, "delay was popped, and its writer still waits");
	if (bad && tid > 0) (void)sys_kill((int)tid, SIGKILL);
	if (tid > 0) (void)sys_wait((int)tid);
	JOB_MUST(full_answer == FULL_BYTES, "a write that waited for delay does not say 256 KB");
	close(p[0]); close(p[1]);

	/* A module comes in front of the queue that is full. */
	if (pipe(p) < 0) return "no pipe";
	tid = full_start(p);
	JOB_MUST(tid > 0 && !full_answer, "the writer does not wait at a full pipe");
	JOB_MUST(ioctl(p[0], I_PUSH, push_name("delay")) == 0, "delay cannot be pushed while a writer waits");
	JOB_MUST(full_take(p[0], 0, FULL_BYTES), "delay was pushed, and its writer still waits");
	if (bad && tid > 0) (void)sys_kill((int)tid, SIGKILL);
	if (tid > 0) (void)sys_wait((int)tid);
	close(p[0]); close(p[1]);
	return bad;
}

static const char *push_waits(void)
{
	const char *bad = "no memory";
	if ((full_data = malloc(FULL_BYTES))) {
		for (unsigned long i = 0; i < FULL_BYTES; i++) full_data[i] = find_byte(9, i);
		bad = wait_gone();
		if (!bad) bad = wait_modules();
		free(full_data);
	}
	return bad;
}

/* 1 MB goes through a TCP connection to a reader that begins late.  The writer has to sleep: it can
 * give TCP about 100 KB, what the reader's end takes and what waits to be sent. */
#define LATE_BYTES	(1024 * 1024)

/* No small letters: the module upper would change them. */
static unsigned char late_byte(unsigned long at)
{
	return find_byte(1, at) & 0x5f;
}

static volatile unsigned long late_sent;	/* how much the writer has sent */
static volatile long late_answer;		/* 0: it is still at it; 1: all is sent; else why not */

static void late_writer(long ends)
{
	const int fd = (int)(ends & 0xff);
	static unsigned char out[FIND_PIECE];
	struct sigaction tell = { .sa_handler = full_tell };
	struct t_tcp_data_req dreq = { .prim = T_TCP_DATA_REQ };
	struct strbuf ctl = { .maxlen = 0, .len = sizeof(dreq), .buf = &dreq };
	struct strbuf dat = { .maxlen = 0, .len = sizeof(out), .buf = out };
	long why = 1;

	close((int)(ends >> 8));	/* a thread has every file of its parent, the reader's end too */
	sys_sigaction(SIGHUP, &tell, 0);
	while (why == 1 && late_sent < LATE_BYTES) {
		for (unsigned i = 0; i < sizeof(out); i++) out[i] = late_byte(late_sent + i);
		if (putmsg(fd, &ctl, &dat, 0) < 0) why = -errno;
		else late_sent += sizeof(out);
	}
	late_answer = why;
	sys_exit(0);
}

/* A writer on a that waits for the reader at b, or -1. */
static long late_start(int a, int b)
{
	late_sent = 0;
	late_answer = 0;
	const long tid = sys_spawn(late_writer, a | (long)b << 8);
	idle_nap(50);
	return tid > 0 && !late_answer && late_sent ? tid : -1;
}

/* The writer goes on and ends.  0: after 5 s it still waits, and it is killed. */
static int late_ends(long tid)
{
	for (int i = 0; i < 100 && !late_answer; i++) idle_nap(50);
	const int ended = late_answer != 0;
	if (!ended) (void)sys_kill((int)tid, SIGKILL);
	(void)sys_wait((int)tid);
	return ended;
}

/* Everything that the writer sends comes out of fd, each byte as it went in. */
static int late_take(int fd)
{
	static unsigned char in[FIND_PIECE];
	for (unsigned long at = 0; at < LATE_BYTES; ) {
		uint8_t ctl[16];
		struct strbuf rc = { .maxlen = sizeof(ctl), .len = 0, .buf = ctl };
		struct strbuf rd = { .maxlen = sizeof(in), .len = 0, .buf = in };
		int flags = 0;
		if (!comes(fd, TCP_WAIT_MS) || getmsg(fd, &rc, &rd, &flags) < 0
		    || rc.len < 1 || ctl[0] != T_TCP_DATA_IND || rd.len <= 0)
			return 0;
		for (int i = 0; i < rd.len; i++, at++)
			if (in[i] != late_byte(at)) return 0;
	}
	return 1;
}

static const char *late_reader(void)
{
	static const char *const with[] = { NULL, "upper", "delay" };
	static const struct t_tcp_discon_req over = { .prim = T_TCP_DISCON_REQ };
	const char *bad = 0;
	uint16_t port = 0;
	int a = -1, b = -1, L = find_listen(&port);
	long tid;
	if (L < 0) return "no listener";

	for (unsigned i = 0; i < 3 && !bad; i++) {
		JOB_MUST(!find_pair(L, port, &a, &b, NULL), "no TCP connection");
		JOB_MUST(!with[i] || ioctl(a, I_PUSH, push_name(with[i])) == 0, "a module cannot be pushed on TCP");
		tid = bad ? -1 : late_start(a, b);
		JOB_MUST(tid > 0, "the writer does not wait for a late reader");
		JOB_MUST(late_take(b), "1 MB for a late reader did not arrive whole");
		JOB_MUST(tid <= 0 || late_ends(tid), "all is read, and the writer still waits");
		JOB_MUST(late_answer == 1, "a write for a late reader failed");
		find_close(&a);
		find_close(&b);
	}
	/* The reader closes; the writer's own side ends the connection; a signal. */
	for (int i = 0; i < 3 && !bad; i++) {
		JOB_MUST(!find_pair(L, port, &a, &b, NULL), "no TCP connection");
		tid = bad ? -1 : late_start(a, b);
		JOB_MUST(tid > 0, "the writer does not wait for a reader that does nothing");
		if (bad) break;
		if (i == 0) find_close(&b);
		else if (i == 1) (void)tcp_put_prim(a, &over, sizeof(over));
		else (void)sys_kill((int)tid, SIGHUP);
		JOB_MUST(late_ends(tid), i == 0 ? "the reader has closed, and the writer still waits"
		                       : i == 1 ? "the connection was ended, and the writer still waits"
		                       : "a signal does not wake the writer");
		JOB_MUST(i < 2 || late_answer == -EINTR, "a signal does not say EINTR to a writer at TCP");
		find_close(&a);
		find_close(&b);
	}
	find_close(&a);
	find_close(&b);
	find_close(&L);
	return bad;
}

static int test_pipefull(void)
{
	const char *bad = "no memory";
	struct sigaction ign = { .sa_handler = SIG_IGN_PTR }, old;
	sys_sigaction(SIGPIPE, &ign, &old);
	if ((full_data = malloc(FULL_BYTES))) {
		for (unsigned long i = 0; i < FULL_BYTES; i++) full_data[i] = find_byte(9, i);
		bad = full_pipe();
		if (!bad) bad = full_two();
		if (!bad) bad = full_streams();
		if (!bad) bad = full_exec();
		if (!bad) bad = full_files();
		JOB_MUST(fcntl(15, F_GETFL) == -1 && errno == EBADF && fcntl(0, 77) == -1 && errno == EINVAL,
		         "a wrong file or a wrong command is not refused");
		free(full_data);
	}
	sys_sigaction(SIGPIPE, &old, 0);
	if (bad) printf("pipefull: FAIL %s\n", bad);
	else     printf("pipefull: PASS (16 KB fill a pipe; then a write waits, or with O_NONBLOCK it says "
	                "EAGAIN; without a reader EPIPE and SIGPIPE)\n");
	return bad ? 1 : 0;
}

/* ---- clock: the time of day (ADR-0041) ------------------------------------- */

#define CLOCK_US	200L		/* to make up for, in millionths of a second: at 0.05 % 0.4 s */

static long clock_ns(clockid_t which)
{
	struct timespec t = { 0, 0 };
	(void)clock_gettime(which, &t);
	return t.tv_sec * 1000000000 + t.tv_nsec;
}

/* How far the time of day is ahead of the time since the start.  Nobody can look at both at once, so
 * this looks again until hardly any time has passed in between. */
static long clock_ahead(void)
{
	long a = 0, day = 0, b = 1000000;
	for (int i = 0; i < 1000 && b - a > 50000; i++) {
		a   = clock_ns(CLOCK_MONOTONIC);
		day = clock_ns(CLOCK_REALTIME);
		b   = clock_ns(CLOCK_MONOTONIC);
	}
	return day - a - (b - a) / 2;
}

/* The clock gets there at 0.05 %, and never goes back meanwhile. */
static const char *clock_slowly(long us)
{
	const struct timeval by = { 0, us };
	struct timeval left = { 1, 1 };
	const long was = clock_ahead(), began = clock_ns(CLOCK_MONOTONIC);
	long now, last = 0;
	if (adjtime(&by, NULL) < 0) return "adjtime does not work";
	do {
		now = clock_ns(CLOCK_REALTIME);
		if (now < last) return "adjtime: the time went back";
		last = now;
		if (adjtime(NULL, &left) < 0) return "adjtime does not say what is left";
	} while (left.tv_usec && clock_ns(CLOCK_MONOTONIC) - began < 3000000000);
	const long took = clock_ns(CLOCK_MONOTONIC) - began, off = clock_ahead() - was - us * 1000;
	if (left.tv_sec || left.tv_usec) return "adjtime does not get there";
	if (took < CLOCK_US * 2000 * 1000 - 3000000) return "adjtime is too quick";
	return off < -100000 || off > 100000 ? "adjtime: the clock is not where it has to be" : 0;
}

/* Set the clock to the year 2000 and back, for less than a millisecond. */
static const char *clock_there_and_back(void)
{
	const struct timespec leap_day = { 951782400, 500000000 };
	struct timespec seen = { 0, 0 };
	struct timeval left;
	const char *bad = 0;
	(void)adjtime(NULL, &left);
	const long ahead = clock_ahead();
	const int set = clock_settime(CLOCK_REALTIME, &leap_day);
	(void)clock_gettime(CLOCK_REALTIME, &seen);
	const long now = clock_ns(CLOCK_MONOTONIC) + ahead;
	const struct timespec back = { now / 1000000000, now % 1000000000 };
	const int again = clock_settime(CLOCK_REALTIME, &back);
	(void)adjtime(&left, NULL);
	const long off = clock_ahead() - ahead;
	JOB_MUST(set == 0 && again == 0, "clock_settime does not work");
	JOB_MUST(seen.tv_sec == leap_day.tv_sec && seen.tv_nsec >= leap_day.tv_nsec,
	         "the clock was set and shows something else");
	JOB_MUST(off > -1000000 && off < 1000000, "the clock is not back, or the time since the start changed");
	return bad;
}

static const char *clock_refused(void)
{
	const struct timespec early = { -1, 0 }, late = { 1L << 32, 0 }, odd = { 0, 1000000000 }, fine = { 0, 0 };
	const struct timeval much = { 0, 1000001 };
	const time_t before = -1;
	const char *bad = 0;
	struct timespec t;
	JOB_MUST(clock_gettime(2, &t) == -1 && errno == EINVAL, "there is a clock 2");
	JOB_MUST(clock_settime(CLOCK_MONOTONIC, &fine) == -1 && errno == EINVAL, "the time since the start can be set");
	JOB_MUST(clock_settime(CLOCK_REALTIME, &early) == -1 && errno == EINVAL
	         && clock_settime(CLOCK_REALTIME, &odd) == -1 && errno == EINVAL
	         && clock_settime(CLOCK_REALTIME, &late) == -1 && errno == EINVAL
	         && stime(&before) == -1 && errno == EINVAL && adjtime(&much, NULL) == -1 && errno == EINVAL,
	         "a wrong time is not refused");
	return bad;
}

static const char *clock_dates(void)
{
	const time_t leap_day = 951782400, now = time(NULL);
	const char *bad = 0;
	struct timeval day;
	char text[40];
	JOB_MUST(strftime(text, sizeof text, "%a %d.%m.%Y %H:%M:%S %j", gmtime(&leap_day))
	         && !strcmp(text, "Tue 29.02.2000 00:00:00 060"), "strftime or gmtime is wrong");
	JOB_MUST(mktime(localtime(&now)) == now, "mktime does not undo localtime");
	JOB_MUST(gettimeofday(&day, NULL) == 0 && day.tv_sec - now >= 0 && day.tv_sec - now < 3,
	         "gettimeofday is wrong");
	return bad;
}

static int test_clock(void)
{
	const char *bad = clock_refused();
	if (!bad) bad = clock_dates();
	/* ntpd may correct the clock just now.  It does not do that twice in a minute. */
	for (int i = 0; i < 2; i++) {
		if (!bad || i) bad = clock_there_and_back();
		if (!bad) bad = clock_slowly(CLOCK_US);
		if (!bad) bad = clock_slowly(-CLOCK_US);
		if (!bad) break;
	}
	if (bad) printf("clock: FAIL %s\n", bad);
	else     printf("clock: PASS (set to 2000 and back; %ld us faster and slower at 0.05 %%, never back)\n", CLOCK_US);
	return bad ? 1 : 0;
}

/* ---- poll: a program waits for several files at once (ADR-0044) ------------
 *
 * One thread waits in poll, and another one does something to a file meanwhile.
 * Whoever forgets to call the one that waits is found: poll then comes back only
 * when its time is over, and that is too late.
 */
#define POLL_IN		(POLLIN | POLLRDNORM)
#define POLL_ANY	(POLL_IN | POLLOUT)
#define POLL_LATER	50	/* ms until the other thread does its part */
#define POLL_MOST	5000	/* ms, the longest wait here */
#define POLL_LATE	2500	/* ms: nobody has called */

static int poll_took;			/* how many ms the last wait was */

static int poll_timed(struct pollfd *f, nfds_t n, int ms)
{
	const long began = clock_ns(CLOCK_MONOTONIC);
	const int got = poll(f, n, ms);
	poll_took = (int)((clock_ns(CLOCK_MONOTONIC) - began) / 1000000);
	return got;
}

/* What poll says of one file.  -1: it failed, or it counted wrong. */
static int poll_one(int fd, int events, int ms)
{
	struct pollfd f = { .fd = fd, .events = (short)events, .revents = -1 };
	const int got = poll_timed(&f, 1, ms);
	return got < 0 || got != (f.revents != 0) ? -1 : f.revents;
}

enum { LATER_WRITE, LATER_SEND, LATER_READ, LATER_CLOSE, LATER_END, LATER_RESET, LATER_SIGNAL, LATER_RESCUE };

/* The other thread.  It has a copy of every open file, and its end closes them. */
static void poll_later(long job)
{
	static const struct t_tcp_data_req data = { .prim = T_TCP_DATA_REQ };
	static const struct t_tcp_ordrel_req end = { .prim = T_TCP_ORDREL_REQ };
	static const struct t_tcp_discon_req reset = { .prim = T_TCP_DISCON_REQ };
	static char room[4096];
	const struct strbuf say_data = { .len = sizeof(data), .buf = (void *)&data };
	const struct strbuf say_end = { .len = sizeof(end), .buf = (void *)&end };
	const struct strbuf say_reset = { .len = sizeof(reset), .buf = (void *)&reset };
	const struct strbuf byte = { .len = 1, .buf = room };
	const int fd = (int)(job >> 8);
	uint8_t head[64];

	(void)call(53 /* poll */, 0, 0, (job & 0xff) == LATER_RESCUE ? POLL_MOST : POLL_LATER, 0);
	switch (job & 0xff) {
	case LATER_RESCUE:
	case LATER_WRITE:  (void)sys_write(fd, "x", 1); break;
	case LATER_SEND:   (void)call(SYS_putmsg, fd, (long)&say_data, (long)&byte, 0); break;
	case LATER_END:    (void)call(SYS_putmsg, fd, (long)&say_end, 0, 0); break;
	case LATER_RESET:  (void)call(SYS_putmsg, fd, (long)&say_reset, 0, 0); break;
	case LATER_SIGNAL: (void)sys_kill(fd, SIGHUP); break;
	case LATER_READ:
		for (;;) {			/* until nothing has come for 100 ms */
			struct pollfd in = { .fd = fd, .events = POLLIN };
			struct strbuf c = { .maxlen = sizeof(head), .buf = head };
			struct strbuf d = { .maxlen = sizeof(room), .buf = room };
			int flags = 0;
			if (call(53 /* poll */, (long)&in, 1, 100, 0) != 1 || in.revents != POLLIN
			    || call(SYS_getmsg, fd, (long)&c, (long)&d, (long)&flags) < 0)
				break;
		}
	}
	sys_exit(0);
}

/* poll waits for `events` of fd, and the other thread does `what` to `other` meanwhile.  Then what
 * poll says; -1 when it failed, -2 when nobody has called it. */
static int poll_until(int fd, int events, int what, int other)
{
	const long tid = sys_spawn(poll_later, what | (long)other << 8);
	if (what == LATER_CLOSE) close(other);		/* now only the other thread has it open */
	const int got = poll_one(fd, events, POLL_MOST);
	if (tid < 0) return -1;
	(void)sys_wait((int)tid);
	return poll_took < POLL_LATE ? got : -2;
}

static int poll_full_pipe(int *p)
{
	if (pipe(p) < 0) return 0;
	(void)fcntl(p[1], F_SETFL, O_NONBLOCK);
	return write(p[1], full_data, FULL_BYTES) == FULL_AT;
}

static const char *poll_pipe(void)
{
	const char *bad = 0;
	char c[2];
	int p[2];
	if (pipe(p) < 0) return "no pipe";

	JOB_MUST(poll_one(p[0], POLL_ANY, 0) == POLLOUT && poll_one(p[1], POLL_ANY, 0) == POLLOUT,
	         "an empty pipe is not ready to be written to, and only to that");
	JOB_MUST(poll_until(p[0], POLLIN, LATER_WRITE, p[1]) == POLLIN, "data in a pipe does not wake its reader");
	JOB_MUST(poll_one(p[0], POLL_ANY, -1) == POLL_ANY, "a pipe with data is not ready to be read from");
	JOB_MUST(read(p[0], c, 1) == 1 && poll_one(p[0], POLL_IN, 0) == 0, "an empty pipe is ready to be read from");
	JOB_MUST(poll_until(p[0], POLLRDNORM, LATER_WRITE, p[1]) == POLLRDNORM, "POLLRDNORM is not as POLLIN");
	JOB_MUST(write(p[1], "y", 1) == 1, "no write into a pipe");
	close(p[1]);
	JOB_MUST(poll_one(p[0], POLL_ANY, -1) == (POLL_IN | POLLHUP), "a closed pipe with data: not POLLIN and POLLHUP");
	JOB_MUST(read(p[0], c, 1) == 1 && read(p[0], c, 1) == 1 && poll_one(p[0], 0, -1) == POLLHUP
	         && read(p[0], c, 1) == 0, "a closed pipe without data: not POLLHUP alone");
	close(p[0]);

	if (pipe(p) < 0) return "no second pipe";
	JOB_MUST(poll_until(p[0], POLLIN, LATER_CLOSE, p[1]) == POLLHUP, "the close of a pipe does not wake its reader");
	close(p[0]);

	JOB_MUST(poll_full_pipe(p) && poll_one(p[1], POLLOUT, 0) == 0, "a full pipe is ready to be written to");
	JOB_MUST(full_take(p[0], 0, FULL_AT / 4) && poll_one(p[1], POLLOUT, 0) == 0,
	         "a pipe is ready to be written to before it is half empty");
	JOB_MUST(poll_until(p[1], POLLOUT, LATER_READ, p[0]) == POLLOUT, "room in a pipe does not wake its writer");
	close(p[0]); close(p[1]);
	JOB_MUST(poll_full_pipe(p) && poll_until(p[1], POLLOUT, LATER_CLOSE, p[0]) == POLLHUP,
	         "the close of a full pipe does not wake its writer");
	close(p[1]);
	return bad;
}

/* A connection of kappara to itself: one end waits, and the other end does something. */
static const char *poll_tcp(void)
{
	static const struct { int full, events, what; uint8_t says; const char *text; } t[] = {
		{ 0, POLLIN,  LATER_SEND,  T_TCP_DATA_IND,   "data for a TCP stream does not wake its reader" },
		{ 0, POLLIN,  LATER_END,   T_TCP_ORDREL_IND, "the end of a connection does not wake its reader" },
		{ 0, POLLIN,  LATER_CLOSE, T_TCP_DISCON_IND, "the close of a connection does not wake its reader" },
		{ 0, POLLIN,  LATER_RESET, T_TCP_DISCON_IND, "the reset of a connection does not wake its reader" },
		{ 1, POLLOUT, LATER_READ,  0,                "room in a TCP stream does not wake its writer" },
		{ 1, POLLOUT, LATER_CLOSE, 0,                "the close of a full connection does not wake its writer" },
		{ 1, POLLOUT, LATER_RESET, 0,                "the reset of a full connection does not wake its writer" },
	};
	struct t_tcp_data_req dreq = { .prim = T_TCP_DATA_REQ };
	struct strbuf ctl = { .maxlen = 0, .len = sizeof(dreq), .buf = &dreq };
	struct strbuf dat = { .maxlen = 0, .len = FIND_PIECE, .buf = full_data };
	const char *bad = 0;
	uint16_t port = 0;
	int a = -1, b = -1, L = find_listen(&port);
	if (L < 0) return "no listener";

	for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]) && !bad; i++) {
		JOB_MUST(!find_pair(L, port, &a, &b, NULL), "no TCP connection");
		JOB_MUST(poll_one(a, POLL_ANY, 0) == POLLOUT, "a new connection is not ready to be written to, and only to that");
		if (t[i].full) {
			(void)fcntl(a, F_SETFL, O_NONBLOCK);
			while (putmsg(a, &ctl, &dat, 0) == 0) ;
			JOB_MUST(poll_one(a, POLLOUT, 0) == 0, "a full TCP stream is ready to be written to");
		}
		JOB_MUST(poll_until(a, t[i].events, t[i].what, b) == t[i].events, t[i].text);
		JOB_MUST(!t[i].says || tcp_await_prim(a, t[i].says) == 0, "a connection says something else than what happened");
		if (t[i].what == LATER_CLOSE) b = -1;	/* poll_until has closed it */
		find_close(&a);
		find_close(&b);
	}
	find_close(&a);
	find_close(&b);
	find_close(&L);
	return bad;
}

#define POLL_FILE	"/home/.poll"

static const char *poll_disk(void)
{
	const char *bad = 0;
	int fd = creat(POLL_FILE) < 0 ? -1 : open(POLL_FILE, 2);
	JOB_MUST(fd >= 0 && poll_one(fd, POLL_ANY, -1) == POLL_ANY, "a file on the disk is not ready");
	if (fd >= 0) close(fd);
	unlink(POLL_FILE);
	fd = open("/usr/bin/head", 0);
	JOB_MUST(fd >= 0 && poll_one(fd, POLL_ANY, -1) == POLL_ANY, "a file of the kernel is not ready");
	if (fd >= 0) close(fd);
	return bad;
}

/* A stream whose messages go to another one, as a network card's go to IP. */
static const char *poll_linked(void)
{
	const char *bad = 0;
	const int over = open("/dev/udp", 2), under = open("/dev/loop", 2);
	const int link = over < 0 || under < 0 ? -1 : ioctl(over, I_LINK, under);
	JOB_MUST(link > 0, "/dev/loop cannot be linked under /dev/udp");
	JOB_MUST(poll_one(under, POLLIN, 0) == -1 && errno == EINVAL, "a stream linked under another one is not refused");
	JOB_MUST(ioctl(over, I_UNLINK, link) == 0 && poll_one(under, POLL_ANY, 0) == POLLOUT,
	         "a stream that was linked cannot be asked");
	if (over >= 0) close(over);
	if (under >= 0) close(under);
	return bad;
}

static volatile unsigned poll_woken;

static void poll_waiter(long fd)
{
	struct pollfd in = { .fd = (int)fd, .events = POLLIN };
	if (call(53 /* poll */, (long)&in, 1, -1, 0) == 1 && in.revents == POLLIN)
		__atomic_fetch_add(&poll_woken, 1, __ATOMIC_SEQ_CST);
	sys_exit(0);
}

static const char *poll_several(void)
{
	const char *bad = 0;
	int p[2], q[2];
	long tid[3];
	if (pipe(p) < 0 || pipe(q) < 0) return "no pipes";

	/* Two files, and one that is left out between them. */
	struct pollfd f[17] = { { p[0], POLLIN, -1 }, { -5, POLLIN, -1 }, { q[0], POLLIN, -1 } };
	const long other = sys_spawn(poll_later, LATER_WRITE | (long)q[1] << 8);
	JOB_MUST(poll_timed(f, 3, POLL_MOST) == 1 && poll_took < POLL_LATE && !f[0].revents && !f[1].revents
	         && f[2].revents == POLLIN, "of two pipes the one with data was not found");
	if (other > 0) (void)sys_wait((int)other);
	JOB_MUST(write(p[1], "x", 1) == 1 && poll_timed(f, 3, -1) == 2 && f[0].revents == POLLIN
	         && !f[1].revents && f[2].revents == POLLIN, "two pipes with data were not both found");
	f[1].fd = 15;
	JOB_MUST(poll_timed(f, 3, -1) == 3 && f[1].revents == POLLNVAL, "a file that is not open is not POLLNVAL");
	for (int i = 0; i < 17; i++) f[i] = (struct pollfd){ .fd = -1 };
	JOB_MUST(poll(f, 17, 0) == -1 && errno == EINVAL && poll(f, 16, 0) == 0, "17 files are not refused, or 16 are");
	close(p[0]); close(p[1]);

	/* Three threads wait for one file.  One of them is stopped meanwhile and goes on. */
	poll_woken = 0;
	(void)read(q[0], &(char){ 0 }, 1);
	for (int i = 0; i < 3; i++) tid[i] = sys_spawn(poll_waiter, q[0]);
	idle_nap(30);
	if (tid[1] > 0) (void)sys_kill((int)tid[1], SIGSTOP);
	idle_nap(30);
	if (tid[1] > 0) (void)sys_kill((int)tid[1], SIGCONT);
	idle_nap(30);
	JOB_MUST(!poll_woken, "a thread in poll came back without a reason");
	(void)write(q[1], "x", 1);
	for (int i = 0; i < 100 && poll_woken < 3; i++) idle_nap(20);
	JOB_MUST(poll_woken == 3, "three threads wait for one pipe, and its data did not wake them all");
	for (int i = 0; i < 3; i++) {
		if (tid[i] <= 0) continue;
		if (bad) (void)sys_kill((int)tid[i], SIGKILL);
		(void)sys_wait((int)tid[i]);
	}
	close(q[0]); close(q[1]);
	return bad;
}

/* It lasts at least as long as was asked for, and ends with the next interrupt of the clock (poll(2): "rounded up to the
 * nearest legal value available on that system").  They are 10 ms apart, and further where QEMU is late, as on GitHub's
 * Mac.  So they are counted, and a wait that ends two of them after its time is in time (ADR-0077).  The computer under us
 * may be busy, so one of ten tries has to be in time. */
static int poll_best, poll_apart;	/* ms: the best try, and from one interrupt to the next */

static const char *poll_time(void)
{
	static char late[80];
	struct sigaction tell = { .sa_handler = full_tell }, old;
	const char *bad = 0;
	char c;
	int p[2];
	if (pipe(p) < 0) return "no pipe";
	poll_best  = POLL_MOST;
	poll_apart = 10;
	const long came = turn_clock(), began = clock_ns(CLOCK_MONOTONIC);
	for (int i = 0; i < 10 && poll_best > 100 + 2 * poll_apart && !bad; i++) {
		JOB_MUST(poll_timed(NULL, 0, 100) == 0 && poll_took >= 100, "a sleep of 100 ms is too short");
		const int slept = poll_took;
		JOB_MUST(poll_one(p[0], POLLIN, 100) == 0 && poll_took >= 100, "a wait of 100 ms is too short");
		const int took = slept > poll_took ? slept : poll_took;
		if (took < poll_best) poll_best = took;
		const long n = turn_clock() - came, ms = (clock_ns(CLOCK_MONOTONIC) - began) / 1000000;
		JOB_MUST(came >= 0 && n > 0, "the clock is not in /proc/cpuload");
		if (n > 0) poll_apart = (int)((ms + n / 2) / n);
		if (poll_apart < 10) poll_apart = 10;
	}
	snprintf(late, sizeof late, "100 ms last %d, and the clock comes every %d ms", poll_best, poll_apart);
	JOB_MUST(poll_best <= 100 + 2 * poll_apart, late);

	full_told = 0;
	sys_sigaction(SIGHUP, &tell, &old);
	JOB_MUST(poll_until(p[0], POLLIN, LATER_SIGNAL, getpid()) == -1 && errno == EINTR && full_told == 1,
	         "a signal does not end the wait with EINTR");
	/* read and getmsg have no end of their own.  When the signal does not end them, a byte does. */
	const long rescue = sys_spawn(poll_later, LATER_RESCUE | (long)p[1] << 8);
	for (int i = 0; i < 2 && !bad; i++) {
		struct strbuf dat = { .maxlen = 1, .buf = &c };
		const long tid = sys_spawn(poll_later, LATER_SIGNAL | (long)getpid() << 8);
		errno = 0;
		const long got = i ? getmsg(p[0], NULL, &dat, &(int){ 0 }) : read(p[0], &c, 1);
		JOB_MUST(got == -1 && errno == EINTR && full_told == 2 + i,
		         i ? "a signal does not end getmsg with EINTR" : "a signal does not end read with EINTR");
		if (tid > 0) (void)sys_wait((int)tid);
	}
	if (rescue > 0) {
		(void)sys_kill((int)rescue, SIGKILL);
		(void)sys_wait((int)rescue);
	}
	sys_sigaction(SIGHUP, &old, 0);
	close(p[0]); close(p[1]);
	return bad;
}

/* The three sets as one number: a bit in 1, 2 and 4 for each that holds fd. */
static int poll_sets(int fd, const fd_set *set)
{
	return FD_ISSET(fd, &set[0]) | FD_ISSET(fd, &set[1]) << 1 | FD_ISSET(fd, &set[2]) << 2;
}

static const char *poll_select(void)
{
	struct timeval none = { 0, 0 }, some = { 0, 100000 }, odd = { 0, 1000000 }, less = { -1, 0 };
	const char *bad = 0;
	fd_set set[3], had[3];
	int p[2];
	const int file = creat(POLL_FILE) < 0 ? -1 : open(POLL_FILE, 2);
	if (pipe(p) < 0 || file < 0) return "no pipe or no file";

	/* Every file in all three sets. */
#define SELECT_ALL() do { FD_ZERO(&set[0]); FD_SET(p[0], &set[0]); FD_SET(p[1], &set[0]); FD_SET(file, &set[0]); \
	                  set[1] = set[2] = set[0]; } while (0)
#define SELECT(n, t) select(n, &set[0], &set[1], &set[2], t)
	SELECT_ALL();
	JOB_MUST(SELECT(16, NULL) == 5 && poll_sets(p[0], set) == 2 && poll_sets(p[1], set) == 2 && poll_sets(file, set) == 7,
	         "select: an empty pipe or a file on the disk is in the wrong sets");
	SELECT_ALL();
	(void)write(p[1], "x", 1);
	JOB_MUST(SELECT(16, NULL) == 6 && poll_sets(p[0], set) == 3, "select: a pipe with data is in the wrong sets");
	SELECT_ALL();
	JOB_MUST(SELECT(p[0] < file ? p[0] : file, &none) == 0 && !poll_sets(p[0], set) && !poll_sets(file, set),
	         "select looks at files from nfds on");

	FD_ZERO(&set[0]); FD_SET(p[1], &set[0]);
	const long began = clock_ns(CLOCK_MONOTONIC);
	JOB_MUST(select(16, &set[0], NULL, NULL, &some) == 0 && !FD_ISSET(p[1], &set[0])
	         && clock_ns(CLOCK_MONOTONIC) - began >= 100000000, "select does not wait 100 ms, or leaves a file in the set");
	JOB_MUST(select(0, NULL, NULL, NULL, &some) == 0 && clock_ns(CLOCK_MONOTONIC) - began >= 200000000,
	         "select without a file is not a sleep");

	close(p[1]);
	SELECT_ALL();
	memcpy(had, set, sizeof(had));
	JOB_MUST(SELECT(16, NULL) == -1 && errno == EBADF && !memcmp(had, set, sizeof(had)),
	         "select: a file that is not open is not EBADF, or the sets have changed");
	JOB_MUST(SELECT(-1, &none) == -1 && errno == EINVAL && SELECT(FD_SETSIZE + 1, &none) == -1 && errno == EINVAL
	         && SELECT(1, &odd) == -1 && errno == EINVAL && SELECT(1, &less) == -1 && errno == EINVAL,
	         "select: a wrong number or a wrong time is not refused");
	FD_ZERO(&set[0]); FD_SET(p[0], &set[0]);
	set[1] = set[2] = set[0];
	JOB_MUST(read(p[0], &(char){ 0 }, 1) == 1 && SELECT(16, NULL) == 2 && poll_sets(p[0], set) == 3,
	         "select: a pipe whose other end is closed is in the wrong sets");
	close(p[0]);
	close(file);
	unlink(POLL_FILE);
	return bad;
}

static int test_poll(void)
{
	const char *bad = "no memory";
	if ((full_data = malloc(FULL_BYTES))) {
		for (unsigned long i = 0; i < FULL_BYTES; i++) full_data[i] = find_byte(9, i);
		bad = poll_pipe();
		if (!bad) bad = poll_tcp();
		if (!bad) bad = poll_disk();
		if (!bad) bad = poll_linked();
		if (!bad) bad = poll_several();
		if (!bad) bad = poll_time();
		if (!bad) bad = poll_select();
		free(full_data);
	}
	if (bad) printf("poll: FAIL %s\n", bad);
	else     printf("poll: PASS (data, room, a close, a reset and a signal end the wait; 100 ms last %d, and the clock "
	                "comes every %d ms; select with its three sets)\n", poll_best, poll_apart);
	return bad ? 1 : 0;
}

static const struct test_entry tests[] = {
	{ "fork",     test_fork },
	{ "wait",     test_wait },
	{ "sig",      test_sig },
	{ "sigpriv",  test_sigpriv },
	{ "mask",     test_mask },
	{ "segv",     test_segv },
	{ "pipe",     test_pipe },
	{ "pipework", test_pipework },
	{ "malloc",   test_malloc },
	{ "udp",      test_udp },
	{ "pktfilt",  test_pktfilt },
	{ "tcp",      test_tcp },
	{ "tcpmulti", test_tcpmulti },
	{ "tcpbig",   test_tcpbig },
	{ "dl",       test_dl },
	{ "mmap",     test_mmap },
	{ "badptr",   test_badptr },
	{ "fp",       test_fp },
	{ "sve",      test_sve },
	{ "cpus",     test_cpus },
	{ "sigcpu",   test_sigcpu },
	{ "model",    test_model },
	{ "mknod",    test_mknod },
	{ "rename",   test_rename },
	{ "tid",      test_tid },
	{ "push",     test_push },
	{ "munmap",   test_munmap },
	{ "threads",  test_threads },
	{ "tcpfind",  test_tcpfind },
	{ "turn",     test_turn },
	{ "tcpidle",  test_tcpidle },
	{ "jobs",     test_jobs },
	{ "slabs",    test_slabs },
	{ "dispq",    test_dispq },
	{ "queues",   test_queues },
	{ "eevdf",    test_eevdf },
	{ "pipefull", test_pipefull },
	{ "clock",    test_clock },
	{ "poll",     test_poll },
};

#define N_TESTS (sizeof(tests) / sizeof(tests[0]))

static void print_list(void)
{
	puts("usage: test <name>|all|list");
	puts("available:");
	for (unsigned i = 0; i < N_TESTS; i++) {
		printf("  %s\n", tests[i].name);
	}
}

int main(int argc, char **argv, char **envp)
{
	has_sve = (getauxval_from(envp, AT_HWCAP) & HWCAP_SVE) != 0;
	if (argc < 2 || strcmp(argv[1], "list") == 0) {
		print_list();
		return 0;
	}

	if (strcmp(argv[1], "all") == 0) {
		int passed = 0, failed = 0;
		for (unsigned i = 0; i < N_TESTS; i++) {
			printf("=== %s ===\n", tests[i].name);
			if (tests[i].fn() == 0) passed++; else failed++;
		}
		printf("test: %d passed, %d failed (of %u)\n",
		       passed, failed, (unsigned)N_TESTS);
		return failed ? 1 : 0;
	}

	alone = 1;
	for (unsigned i = 0; i < N_TESTS; i++) {
		if (strcmp(argv[1], tests[i].name) == 0)
			return tests[i].fn();
	}

	/* Not a test: a helper of test tid. */
	if (strcmp(argv[1], "fill") == 0 && argc > 2)
		tid_fill(atoi(argv[2]));

	/* Not a test: to try Ctrl-C and kill on a program that only computes. */
	if (strcmp(argv[1], "spin") == 0) {
		puts("computing until a signal comes");
		for (;;) cpu_sum[0] = cpu_work(1, 1000);
	}

	printf("test: unknown '%s'\n", argv[1]);
	print_list();
	return 1;
}
