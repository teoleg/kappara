/*
 * ios/app/status.h -- what kappara's files in /proc say, as numbers for the dashboard
 *
 * Plain C, so that `make check-status` can test it on a PC with a real kappara.
 */
#ifndef KAPPARA_STATUS_H
#define KAPPARA_STATUS_H

enum { STATUS_CORES = 4, STATUS_THREADS = 64, STATUS_PORTS = 16, STATUS_PEERS = 16, STATUS_SLABS = 16 };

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

struct status_slab {			/* objects of one kind in the kernel */
	char name[16];
	long used, all, kb;
};

struct status {
	int    cores, threads;
	double busy[STATUS_CORES];	/* seconds that each core has worked */
	long   ram_kb, ram_free_kb;
	long   home_kb, home_free_kb;	/* 0: /home is not there */
	long   pages_free, model_kb, objects, objects_free, objects_kb;
	char   ip[16], mask[16], gateway[16], dns[16];		/* "": none */
	double in, out, packets_in, packets_out;	/* bytes and packets since the start */
	int    ports, port[STATUS_PORTS];		/* where a program waits for callers */
	int    peers;
	struct status_peer peer[STATUS_PEERS];
	int    slabs;
	struct status_slab slab[STATUS_SLABS];
	struct status_thread thread[STATUS_THREADS];
};

/* Each takes the text of one file, and returns 0 if it is not what it should be. */
int status_ps(struct status *s, const char *text);
int status_cpuload(struct status *s, const char *text);
int status_meminfo(struct status *s, const char *text);
int status_mounts(struct status *s, const char *text);
int status_netif(struct status *s, const char *text);
int status_tcp(struct status *s, const char *text);
int status_slabinfo(struct status *s, const char *text);

/* What is behind a port, and who does it: "telnet, a shell", "ftpd". */
const char *status_service(int port, const char **program);

#endif
