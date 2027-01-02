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
       STATUS_MODULES = 64, STATUS_DRIVERS = 64, STATUS_DISK_DRIVERS = 16, STATUS_PIECES = 12, STATUS_ENTRIES = 4,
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

/* One of the layers that a read goes through, as /proc/layers and /proc/streams have them. */
struct status_layer {
	char name[16];			/* VFS, kfs, vioblk0 */
	char reads[32], writes[32];	/* the kernel's functions that do it there; "": none */
	long kb;			/* not 0: this is the disk, and it is so big */
};

/* One kind of open stream: all that have the same pieces, as /proc/streams lists them. */
struct status_stream {
	char name[16];			/* what they are called: the beginning that their names share,
					 * or the piece under the head when that says too little */
	int  pieces;
	char piece[STATUS_PIECES][16];	/* the stream head first, then the modules, the driver last */
	int  left_out;			/* modules that had no room here, all just above the driver */
	char note[32];			/* what kappara remarks about them: "pipe", "EOF" */
	int  kernel;			/* the kernel built them for itself, and no program has them open */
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
	int    entries;				/* what a read of a program goes through before the modules: */
	struct status_layer entry[STATUS_ENTRIES];	/* VFS first, then the stream head */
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
enum { LAYERS_KINDS = 7, LAYERS_DEEP = 8, LAYERS_PLACES = 8 };

struct status_kind {			/* files that have the same functions and the same disk */
	long files;
	int  places;			/* in how many directories they are, */
	char place[LAYERS_PLACES][24];	/* and the first of them */
	int  layers;
	struct status_layer layer[LAYERS_DEEP];	/* the one that programs call comes first */
};

struct status_layers {
	int kinds, more;		/* `more` kinds had no room here */
	struct status_kind kind[LAYERS_KINDS];	/* those with more layers first, else by their names: so
						 * they keep their places, whichever file is made */
};

/* What read() and write() did with files, one call after the other, each from top to bottom and back (/proc/bio).  A look
 * ends the record and begins a new one, so this is asked for only when somebody wants to record.  The kernel has room for
 * 32 calls and 64 blocks: 32 times two ways down and back, and 64 times two more. */
enum { CALLS_MOST = 32, CALLS_STEPS = 384, CALLS_DEEP = 4 };

struct status_step {			/* a function of the kernel calls the next one, or that one returns */
	int  deep, back;		/* so many calls down from the program; it returns */
	char fn[32], layer[16];
	char what[48];			/* what it is asked for, or what it gives back */
};

struct status_call {			/* one read() or write() */
	char   who[32], path[64];	/* the program, and the file; "-": that was removed meanwhile */
	char   name[16];		/* read */
	char   title[128];		/* cat reads /home/notes.txt */
	char   asks[72], gives[48];	/* read(3, buf, 1024); 11 bytes, disk */
	int    tid, fd, writes;
	long   from, len, got;		/* from this byte of the file on; so many are asked for; the result */
	int    first, steps;		/* step[first] is its first step */
	int    more;			/* so many blocks had no room in the record */
	int    kind;			/* the kind of file in `layers`, or -1 */
};

struct status_calls {
	double lasts;			/* milliseconds */
	int    buffers, block;		/* how many buffers the kernel has, and the bytes in each */
	int    full;			/* there was no room for more */
	int    calls;
	struct status_call call[CALLS_MOST];
	struct status_step step[CALLS_STEPS];
	struct status_layers layers;
};

/* One step of a call as a picture: the program, under it the layers, and the disk.  Between two boxes an arrow goes down
 * and another one comes back.  When a call needs several blocks, the lower arrows are those of the block at hand. */
struct status_sight {
	int  boxes, at;			/* the program is the first one; the one that is at work now */
	struct {
		char name[32], fn[32];	/* the function there; for the program the number of its thread */
		int  dark;		/* this way does not come there */
		char does[2][64];	/* what it does when it is called, and when the one under it has answered, */
		int  when[2];		/* and in which steps.  A line ends with '\n' */
	} box[CALLS_DEEP + 1];
	struct {
		int  step;		/* 0: this way is not taken */
		char says[80];		/* what is handed over */
	} arrow[CALLS_DEEP][2];		/* between a box and the one under it: down, and back up */
	char disk[16];			/* "": there is none, or its name is not known */
	long kb;			/* how big it is; 0: not known */
	char words[320];		/* what happens in this step */
};

/* `call` begins with 0, `step` with 1. */
void status_sight(struct status_sight *v, const struct status_calls *r, int call, int step);

/* The disks and the buffers at one moment: /proc/buf, /proc/extents and /proc/layers, for the picture of one file and its
 * blocks (ADR-0063).  It is one piece of memory, so one free() is enough. */
enum { SNAP_KINDS = 12, SNAP_BUFFERS = 256, SNAP_FILES = 128,
       SNAP_WIDE = 16, SNAP_ROWS = 8 };	/* the picture has so many squares in a row, and at most so many rows of a disk */

struct status_block {			/* a block of a disk */
	short kind;			/* what it is for: kind[], or -1 */
	short file;			/* whose it is: file[], or -1: no file's */
	short buffer;			/* the buffer with a copy of it, or -1: it is not in memory */
};

struct status_file {			/* a file or a directory on a disk */
	char path[200];
	int  disk, kind;
	int  dir;			/* the directory that has its name: file[], or -1: VFS shows it at this place */
	long inode, home, bytes;	/* its inode: the number, the block that has it, and the size that it says */
	long first, last, blocks;	/* its first and its last block, and how many it has; */
	int  pieces;			/* they lie in so many runs */
	long held;			/* so many of them are in memory */
};

struct status_snap {
	int  kinds, buffers, disks, files;
	int  more;			/* files that had no room here */
	char kind[SNAP_KINDS][16];	/* in kappara's order; the last one is "-", nobody knows */
	struct {
		char name[16];		/* of its disk, or of the driver when that is not mounted; "-": it is still empty */
		int  disk, kind;	/* disk[], or -1: that is not mounted */
		long block;
	} buffer[SNAP_BUFFERS];
	struct {
		char above[4][16];	/* the layers that a read goes through, from the top to the driver */
		char name[16];
		long kb, blocks;
		struct status_block *block;
	} disk[STATUS_DISKS];
	struct status_file file[SNAP_FILES];
};

/* NULL: the texts are not what they should be. */
struct status_snap *status_snap(const char *buf, const char *extents, const char *layers);
int status_file_named(const struct status_snap *s, const char *path);	/* -1: it is not there any more */
int status_first_file(const struct status_snap *s);	/* one that has all three parts, and one of its blocks in memory */

/* A square of the picture is one block: number `at` on the disk `disk`, or, when that is -1, what buffer `at` has.
 * status_mark says what it is for this file: 1 the directory that has its name, 2 its inode, 3 its data, 0 nothing.
 * status_rows says which rows are drawn: the numbers that they begin with, and -1 where rows are left out. */
int  status_mark(const struct status_snap *s, int file, int disk, long at);
int  status_rows(const struct status_snap *s, int file, int disk, long row[2 * SNAP_ROWS + 1]);
int  status_owner(const struct status_snap *s, int disk, long at);	/* file[], or -1 */
void status_tell(char *to, unsigned long room, const struct status_snap *s, int disk, long at);	/* one without a file */

/* The three parts of a file: what stands in its box, and the sentence under the picture. */
struct status_part {
	char head[24];			/* directory; inode 6; data */
	char has[40], leads[16];	/* notes.txt, 6; 11 bytes, 263: where one finds the next part, or "" */
	char place[48];			/* block 258; blocks 15 to 17; no block */
	char says[320];			/* or "" */
	int  kind;			/* of its block, or -1: there is none */
	int  held;			/* a block of it is in memory */
};
void status_parts(struct status_part part[3], const struct status_snap *s, int file);

/* Each takes the text of one file, and returns 0 if it is not what it should be. */
int status_layers(struct status_layers *l, const char *text);
int status_bio(struct status_calls *r, const struct status_layers *l, const char *text);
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
