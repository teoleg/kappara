/*
 * ios/app/status.h -- what kappara's files in /proc say, as numbers for the dashboard
 *
 * Plain C, so that `make check-status` can test it on a PC with a real kappara.
 */
#ifndef KAPPARA_STATUS_H
#define KAPPARA_STATUS_H

enum { STATUS_CORES = 4, STATUS_THREADS = 64, STATUS_PORTS = 16, STATUS_PEERS = 16, STATUS_SLABS = 16,
       STATUS_NETS = 4 };

struct status_thread {
	int    tid;
	int    kernel;			/* one of the kernel's own */
	int    idle;			/* stands for a CPU with nothing to do */
	char   state[8], name[32];	/* RUN, READY, BLOCK */
	double seconds;			/* CPU time used */
};

struct status_peer {			/* a connection */
	int  port;			/* kappara's own */
	char peer[24], state[16];	/* 10.0.2.2:49152, ESTABLISHED */
};

struct status_net {			/* an interface: eth0 is the network card, lo0 kappara to itself */
	char   name[16], ip[16], mask[16];		/* "": no address */
	double in, out, packets_in, packets_out;	/* bytes and packets since the start */
};

struct status_slab {			/* objects of one kind in the kernel */
	char name[16];
	long used, all, kb;
};

/* What became of the questions that tellme was asked, since kappara started (/proc/tellme). */
struct status_answers {
	long questions;			/* the next five together */
	long model, learned;		/* the model answered: with kappara's texts; from what it
					 * learned, when the search found nothing near */
	long taught, live, without;	/* taught; a value from /proc; no model answered */
	long alone;			/* tellme -m, not among the questions */
};

struct status {
	int    cores, threads;
	double busy[STATUS_CORES];	/* seconds that each core has worked */
	long   ram_kb, ram_free_kb;
	long   home_kb, home_free_kb;	/* 0: /home is not there */
	long   pages_free, model_kb, objects, objects_free, objects_kb;
	int    nets;
	struct status_net net[STATUS_NETS];		/* in the order of /proc/netif */
	char   gateway[16], dns[16];			/* "": none */
	int    ports, port[STATUS_PORTS];		/* where a program waits for callers */
	int    peers;
	struct status_peer peer[STATUS_PEERS];
	int    slabs;
	struct status_slab slab[STATUS_SLABS];
	struct status_thread thread[STATUS_THREADS];
	struct status_answers answers;
};

/* Each takes the text of one file, and returns 0 if it is not what it should be. */
int status_ps(struct status *s, const char *text);
int status_cpuload(struct status *s, const char *text);
int status_meminfo(struct status *s, const char *text);
int status_mounts(struct status *s, const char *text);
int status_netif(struct status *s, const char *text);
int status_tcp(struct status *s, const char *text);
int status_slabinfo(struct status *s, const char *text);
int status_tellme(struct status *s, const char *text);

/* The part of a time that a core or a thread worked, from two readings of its seconds and the
 * time between them here: 0 to 1.  It is never more than all of the time.  kappara writes its
 * seconds with two decimals, and it is asked a moment before or after this clock is read, so a
 * thread that worked all the time came out as 1.01 or 1.02. */
double status_share(double before, double now, double took);

/* What is behind a port, and who does it: "telnet, a shell", "ftpd". */
const char *status_service(int port, const char **program);

#endif
