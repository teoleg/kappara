/*
 * ios/app/status.h -- what kappara's files in /proc say, as numbers for the dashboard
 *
 * Plain C, so that `make check-status` can test it on a PC with a real kappara.
 */
#ifndef KAPPARA_STATUS_H
#define KAPPARA_STATUS_H

/* kappara has at most 256 threads at one time (KSCHED_NTHREAD in uts/os/proc/sched.c) and 64 streams of
 * TCP (cdevsw.h), so all have room.  Should it have more connections one day, `more_peers` says so. */
enum { STATUS_CORES = 4, STATUS_THREADS = 256, STATUS_PORTS = 16, STATUS_PEERS = 64, STATUS_SLABS = 32,
       STATUS_NETS = 4, STATUS_DISKS = 4, STATUS_STREAMS = 32, STATUS_NEIGHBOURS = 8,
       STATUS_MODULES = 64, STATUS_DRIVERS = 64, STATUS_DISK_DRIVERS = 16, STATUS_PIECES = 12,
       STATUS_INTRS = 5, STATUS_WOKES = 6 };

struct status_thread {
	int    tid;
	int    kernel;			/* one of the kernel's own */
	int    idle;			/* stands for a CPU with nothing to do */
	int    priority;		/* higher goes first; an idle one has none */
	char   state[8], name[32];	/* RUN, READY, SLEEP, STOP (Ctrl-Z) */
	double seconds;			/* CPU time used; of an idle one, how long its CPU rested */
};

struct status_woke {			/* a thread that an interrupt woke */
	int    tid;
	double ago;			/* so many seconds ago */
	char   name[32];
};

struct status_intr {			/* the interrupts of one kind since the start */
	char   name[16];		/* clock, network: kappara's own word */
	int    irq;			/* its number, or -1: it has no handler */
	char   handler[24];
	double came[STATUS_CORES];	/* so many on each core */
	double seconds;			/* and so long the kernel worked on them, on all cores */
	int    wokes;
	struct status_woke woke[STATUS_WOKES];	/* the last ones, the newest first */
};

struct status_peer {			/* a connection */
	int  port;			/* kappara's own */
	char peer[24], state[16];	/* 10.0.2.2:49152, ESTABLISHED */
	int  round_ms;			/* how long an answer takes to come back */
	long window, waits;		/* bytes that may be on the way at one time; bytes that
					 * wait to be sent */
};

struct status_net {			/* an interface: eth0 is the network card, lo0 kappara to itself */
	char   name[16], ip[16], mask[16];		/* "": no address */
	int    mtu;					/* the biggest packet, in bytes */
	double in, out, packets_in, packets_out;	/* bytes and packets since the start */
};

struct status_slab {			/* objects of one kind in the kernel */
	char name[16];
	long each;			/* bytes that one of them takes */
	long used, all, kb;
};

struct status_disk {			/* a file system that is mounted */
	char   device[16], where[32], type[8];	/* vioblk0, /home, kfs */
	long   kb, free_kb;
	double read, written;		/* blocks of 4096 bytes since the start */
};

/* One kind of open stream: all that have the same pieces, as /proc/streams lists them. */
struct status_stream {
	char name[16];			/* what they are called: the beginning that their names share,
					 * or the piece under the head when that says too little */
	int  pieces;
	char piece[STATUS_PIECES][16];	/* the stream head first, then the modules, the driver last */
	int  left_out;			/* modules that had no room here, all just above the driver */
	char note[32];			/* what kappara remarks about them: "pipe", "EOF" */
	char under[16];			/* the stream that they are linked under, as kappara names it */
	int  count;			/* how many are open */
	int  group;			/* not 0: a driver has streams linked under it, a multiplexor,
					 * and all kinds with this number meet at it */
	int  below;			/* in its group: linked under that driver, not above it */
};

struct status_driver {			/* a driver, and the number that its files have */
	int  number;
	char name[16];
};

struct status_neighbour {		/* a machine on the same network, as ARP knows it */
	char ip[16], mac[18], net[8];
	int  age;			/* seconds since it was heard */
};

/* What became of the questions that tellme was asked, since kappara started (/proc/tellme). */
struct status_answers {
	long questions;			/* the next three together */
	long model, learned;		/* the model answered: from pieces of kappara's texts; from
					 * what it learned, when it said that no piece helps */
	long without;			/* there is no model */
	long alone;			/* tellme -m, not among the questions */
};

struct status {
	int    cores, threads;
	int    eevdf;			/* the programs have the scheduler EEVDF, and not that of System V */
	double busy[STATUS_CORES];	/* seconds that each core has worked, */
	double kernel;			/* and how many of those of all cores it was in the kernel */
	int    waiting[STATUS_CORES];	/* ready threads in its queue */
	char   runs[STATUS_CORES][32];	/* the thread it runs now */
	double switches, calls, interrupts;	/* of all cores, since the start */
	int    intrs;
	struct status_intr intr[STATUS_INTRS];	/* in the order of /proc/cpuload */
	int    irqs, irq[STATUS_INTRS];	/* those of them that have a handler, in the order of /proc/intr */
	double loadavg[3];		/* threads that ran or waited, over 1, 5 and 15 minutes */
	long   ram_kb, ram_free_kb;
	long   home_kb, home_free_kb;	/* 0: /home is not there */
	int    home_in_ram;		/* it has no disk: it is gone when kappara stops */
	long   pages_free, model_kb, objects, objects_free, objects_kb;
	int    disks;
	struct status_disk disk[STATUS_DISKS];		/* in the order of /proc/mounts */
	int    nets;
	struct status_net net[STATUS_NETS];		/* in the order of /proc/netif */
	char   gateway[16], dns[16];			/* "": none */
	int    ports, port[STATUS_PORTS];		/* where a program waits for callers, */
	int    connected[STATUS_PORTS];			/* and how many are connected at each */
	int    peers;
	struct status_peer peer[STATUS_PEERS];
	int    more_peers;		/* connections that had no room here; `connected` has them too */
	double segments_in, segments_out, segments_again;	/* TCP's packets since the start */
	double bad_sum, damaged;	/* packets dropped: wrong checksum; too short or malformed */
	int    slabs;
	struct status_slab slab[STATUS_SLABS];
	int    modules;				/* what kappara has of STREAMS: */
	char   module[STATUS_MODULES][16];	/* the modules and drivers that it knows by name, */
	int    drivers, disk_drivers;		/* and the drivers by number */
	struct status_driver driver[STATUS_DRIVERS], disk_driver[STATUS_DISK_DRIVERS];
	int    open_streams;			/* all that are open, */
	int    streams_cut;			/* or, if not 0, those that kappara's list had room for */
	int    streams;
	struct status_stream stream[STATUS_STREAMS];	/* the same, alike ones together */
	int    more_streams;			/* streams of kinds that had no room here: counted in
						 * `open_streams`, and in no kind */
	int    neighbours;
	struct status_neighbour neighbour[STATUS_NEIGHBOURS];
	struct status_thread thread[STATUS_THREADS];
	struct status_answers answers;
};

/* What a read of each kind of file goes through (/proc/layers).  The app asks for it only while somebody
 * looks at the screen Files, so it is not a part of `struct status`. */
enum { LAYERS_KINDS = 7, LAYERS_DEEP = 8 };

struct status_layer {
	char name[16];			/* VFS, kfs, vioblk0 */
	char reads[32], writes[32];	/* the kernel's functions that do it there; "": none */
	long kb;			/* not 0: this is the disk, and it is so big */
};

struct status_kind {			/* files that have the same functions and the same disk */
	long files;
	int  places;			/* in how many directories they are, */
	char place[2][24];		/* and the first two of them */
	int  layers;
	struct status_layer layer[LAYERS_DEEP];	/* the one that programs call comes first */
};

struct status_layers {
	int kinds, more;		/* `more` kinds had no room here */
	struct status_kind kind[LAYERS_KINDS];	/* those with more layers first, else by their names: so
						 * they keep their places, whichever file is made */
};

/* What is in the kernel's buffers (/proc/buf).  This is asked for only while somebody looks at it, too. */
enum { BUF_KINDS = 12, BUF_BLOCKS = 256 };

struct status_block {			/* a buffer, and the block of a disk that is in it */
	char   disk[16], kind[16];
	char   file[128];		/* the file or directory that has the block; "": none.  A longer name has
					 * lost its beginning */
	double block, uses;		/* its number on the disk; so often it was asked for since it is here */
	int    of;			/* its kind is kind[of], or BUF_KINDS */
};

struct status_buf {
	double lread, bread, bwrite;	/* since the start: blocks asked for, read from a disk, written to one */
	int    kinds, buffers;
	struct { char name[16]; int buffers; } kind[BUF_KINDS];		/* in kappara's order */
	struct status_block block[BUF_BLOCKS];
};

/* Was this buffer used between two answers?  Then its block was asked for again, or it has another one. */
int status_used(const struct status_buf *before, const struct status_buf *now, int buffer);

/* What the blocks of each disk are for (/proc/extents), counted for a map: the disk in parts of the same size.
 * This is asked for only while somebody looks at it, too. */
enum { MAP_PARTS = 128 };

struct status_map {			/* a disk that is mounted */
	char disk[16], driver[24];	/* vioblk0, and the number of its driver with the name: 5 vioblk */
	long blocks;
	int  parts;			/* MAP_PARTS, or as many as it has blocks when those are fewer */
	int  of[MAP_PARTS][BUF_KINDS + 1];	/* so many blocks of a part are of each kind, numbered as in struct
					 * status_block */
};

struct status_extents {
	int    disks;
	struct status_map map[STATUS_DISKS];		/* in the order of /proc/mounts */
};

int status_part(const struct status_map *m, long block);	/* in which part is this block? */

/* A record of what programs did with blocks (/proc/bio).  A look ends it and begins a new one, so this is asked for only
 * when somebody wants to record. */
enum { STATUS_STEPS = 64 };

struct status_step {
	enum { STEP_FOUND, STEP_READ, STEP_WRITE } does;	/* the block was in memory, came from the disk, went to it */
	double when, took;		/* microseconds: since the record began, and how long the driver needed */
	char   who[32];			/* the program, and the number of its thread */
	int    tid, buffer;
	struct status_block block;	/* `uses` of these blocks says only whether there is one: 1 or 0 */
};

struct status_bio {
	double lasts;			/* milliseconds */
	int    buffers, steps;
	struct status_block held[BUF_BLOCKS];	/* what was in the buffers when it began */
	struct status_step step[STATUS_STEPS];
};

/* What was in the buffers after so many steps?  `b` has the kinds already, and gets their numbers too. */
void status_after(struct status_buf *b, const struct status_bio *r, int steps);

/* The layer that is so far above a disk: 1 is its driver, 2 the buffers, 3 the file system.  NULL: this disk is not
 * mounted. */
const struct status_layer *status_above(const struct status_layers *l, const char *disk, int far);

/* Each takes the text of one file, and returns 0 if it is not what it should be. */
int status_layers(struct status_layers *l, const char *text);
int status_buf(struct status_buf *b, const char *text);
int status_extents(struct status_extents *e, const struct status_buf *b, const char *text);	/* `b` has the kinds */
int status_bio(struct status_bio *r, const struct status_buf *b, const char *text);		/* likewise */
int status_ps(struct status *s, const char *text);
int status_cpuload(struct status *s, const char *text);
int status_intr(struct status *s, const char *text);	/* after status_cpuload, which has the interrupts */
int status_meminfo(struct status *s, const char *text);
int status_mounts(struct status *s, const char *text);
int status_netif(struct status *s, const char *text);
int status_tcp(struct status *s, const char *text);
int status_slabinfo(struct status *s, const char *text);
int status_streams(struct status *s, const char *text);
int status_arp(struct status *s, const char *text);
int status_tellme(struct status *s, const char *text);

/* The kernel's objects of all kinds whose names begin with `name`, added up: how many are in
 * use, how many there is room for, and their memory.  "mblk" counts the messages.  The bytes of
 * longer ones are of the kinds "databuf_128" to "databuf_2048", so "databuf_" is all of them. */
struct status_slab status_objects(const struct status *s, const char *name);

/* The driver that the kinds with this number meet at, a multiplexor, and how many streams are
 * linked under it.  NULL: no stream that ends in it is open, so nothing names it. */
const char *status_multiplexor(const struct status *s, int group, int *linked);

/* The part of a time that a core or a thread worked, from two readings of its seconds and the
 * time between them here: 0 to 1.  It is never more than all of the time.  kappara writes its
 * seconds with two decimals, and it is asked a moment before or after this clock is read, so a
 * thread that worked all the time came out as 1.01 or 1.02. */
double status_share(double before, double now, double took);

/* How much a count grew in a second, from two readings and the time between them here; 0 when
 * it went back, as after a restart. */
double status_rate(double before, double now, double took);

/* What happened between two looks at kappara, about a second apart. */
struct status_change {
	double share[STATUS_CORES];	/* the part of that time that each core worked, 0 to 1 */
	double busy;			/* the same of all cores together */
	double programs, in_calls, kernel, in_intr;	/* `busy` in four parts: programs, what the kernel
						 * did for them, the kernel's own threads, and interrupts */
	double thread[STATUS_THREADS];	/* the share of each thread of the later look */
	double switches, calls, interrupts;			/* in a second */
	double came[STATUS_INTRS][STATUS_CORES];		/* the interrupts of each kind, likewise, */
	double intr[STATUS_INTRS];	/* and the share of one core that the kernel worked on them */
	double in[STATUS_NETS], out[STATUS_NETS];		/* bytes a second, on each interface */
	double packets_in[STATUS_NETS], packets_out[STATUS_NETS];	/* of the later look */
	double read[STATUS_DISKS], written[STATUS_DISKS];	/* blocks a second, likewise */
};

/* `took` is the time between the two looks on this side's clock, in seconds. */
void status_changed(struct status_change *c, const struct status *before, const struct status *now,
                    double took);

/* What is behind a port, and who does it: "telnet, a shell", "ftpd". */
const char *status_service(int port, const char **program);

#endif
