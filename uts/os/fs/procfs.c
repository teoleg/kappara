/*
 * uts/os/fs/procfs.c -- procfs STREAMS chrdevs for introspection
 * =========================================================
 *
 * Each /proc entry is a STREAMS driver with a single trick: its
 * read-side qi_qopen formats a snapshot of some kernel data into
 * a buffer and putnext's it upstream as one or more mblks.  After
 * that, sys_read drains the head's queue like any other stream.
 *
 * This is the same pattern /dev/klog uses; the only thing /proc
 * adds is more files and a small text formatter (no kernel
 * vsnprintf -- we don't compile any libc).
 *
 * Layout that lands under /proc:
 *
 *   ps         every thread: tid, state, name (sorted by tid)
 *   meminfo    pmm free pages + kmalloc-slab totals (vmstat-ish)
 *   slabinfo   one row per size-cache: name, obj_size, free/total
 *   streams    one row per registered STREAMS module/driver
 *
 * Adding a new /proc/X entry is three things:
 *   1. claim a major in cdevsw.h
 *   2. write the qi_qopen that fills the queue
 *   3. cdev_register + vfs_mknod_chrdev in proc_init
 */

#include <stddef.h>
#include <stdint.h>

#include "kappara/arch/fpsimd.h"
#include "kappara/arch/acpi.h"
#include "kappara/arch/efi.h"
#include "kappara/arch/gic.h"
#include "kappara/arch/intr.h"
#include "kappara/arch/nvme.h"
#include "kappara/arch/pcie.h"
#include "kappara/fs/kfs.h"
#include "kappara/io/cdevsw.h"
#include "kappara/io/modeldev.h"
#include "kappara/core/clock.h"
#include "kappara/core/ftrace.h"
#include "kappara/core/kallsyms.h"
#include "kappara/core/kmem.h"
#include "kappara/net/arp.h"
#include "kappara/net/ip.h"
#include "kappara/net/netif.h"
#include "kappara/net/slip.h"
#include "kappara/net/tcp.h"
#include "kappara/core/pmm.h"
#include "kappara/core/printk.h"
#include "kappara/fs/proc.h"
#include "kappara/proc/sched.h"
#include "kappara/io/stream_head.h"
#include "kappara/io/streams.h"
#include "kappara/core/string.h"
#include "kappara/fs/bdevsw.h"
#include "kappara/fs/blkdev.h"
#include "kappara/fs/buf.h"
#include "kappara/fs/vfs.h"

/* ---- Tiny text formatter into a fixed buffer ------------------------ */

#define PB_SIZE	4096

struct procbuf {
	char	buf[PB_SIZE];
	size_t	len;
};

static void pb_reset(struct procbuf *b)
{
	b->len = 0;
}

static void pb_putc(struct procbuf *b, char c)
{
	if (b->len < PB_SIZE) b->buf[b->len++] = c;
}

static void pb_str(struct procbuf *b, const char *s)
{
	while (*s) pb_putc(b, *s++);
}

/* Emit a plain-language "what am I looking at?" preamble.  Each
 * source line is prefixed with "# " so the explanation reads as a
 * comment block above the machine data -- these /proc files double
 * as a self-guided tour of how the computer works underneath, aimed
 * at a reader who has never seen an OS internals term before.  The
 * blank line after it separates prose from the table. */
static void pb_about(struct procbuf *b, const char *s)
{
	pb_str(b, "# ");
	for (; *s; s++) {
		pb_putc(b, *s);
		if (*s == '\n' && s[1]) pb_str(b, "# ");
	}
	pb_str(b, "\n\n");
}

static void pb_pad_str(struct procbuf *b, const char *s, int width)
{
	int n = 0;
	while (*s) { pb_putc(b, *s++); n++; }
	while (n++ < width) pb_putc(b, ' ');
}

static void pb_pad_dec(struct procbuf *b, unsigned long v, int width)
{
	/* Right-justify a decimal in `width` columns; ignore overflow. */
	char tmp[24];
	int  i = 0;
	if (v == 0) tmp[i++] = '0';
	while (v) { tmp[i++] = (char)('0' + v % 10); v /= 10; }
	while (i < width) { pb_putc(b, ' '); width--; }
	while (i--) pb_putc(b, tmp[i]);
}

/* A number in a column of a table.  A blank is always in front of it, also when it has more digits than the
 * column has room for: two numbers without one would be read as one. */
static void pb_column(struct procbuf *b, unsigned long v, int width)
{
	pb_putc(b, ' ');
	pb_pad_dec(b, v, width - 1);
}

/* 1234 ms: "1.23" */
static void pb_seconds(struct procbuf *b, unsigned long ms, int width)
{
	pb_pad_dec(b, ms / 1000, width - 3);
	pb_putc(b, '.');
	pb_putc(b, (char)('0' + ms / 100 % 10));
	pb_putc(b, (char)('0' + ms / 10 % 10));
}

/* 123 hundredths: "1.23" */
static void pb_hundredths(struct procbuf *b, unsigned long v)
{
	pb_pad_dec(b, v / 100, 0);
	pb_putc(b, '.');
	pb_putc(b, (char)('0' + v / 10 % 10));
	pb_putc(b, (char)('0' + v % 10));
}

/* -123 hundredths in a column: "   -1.23" */
static void pb_ms(struct procbuf *b, long v, int width)
{
	char s[16];
	int  i = sizeof(s), minus = v < 0;
	unsigned long u = minus ? -(unsigned long)v : (unsigned long)v;
	for (int digits = 0; digits < 3 || u; digits++, u /= 10) {
		if (digits == 2) s[--i] = '.';
		s[--i] = (char)('0' + u % 10);
	}
	if (minus) s[--i] = '-';
	pb_putc(b, ' ');
	for (int n = (int)sizeof(s) - i + 1; n < width; n++) pb_putc(b, ' ');
	while (i < (int)sizeof(s)) pb_putc(b, s[i++]);
}

/* Lowercase hex, zero-padded to `width` digits (use 0 for compact).
 * `width` 0 means "as many digits as needed, minimum 1". */
static void pb_hex(struct procbuf *b, unsigned long v, int width)
{
	char tmp[20];
	int  i = 0;
	if (v == 0) tmp[i++] = '0';
	while (v) {
		unsigned d = v & 0xf;
		tmp[i++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
		v >>= 4;
	}
	while (i < width) { pb_putc(b, '0'); width--; }
	while (i--) pb_putc(b, tmp[i]);
}

/* The text so far goes up to the stream head, and the buffer is empty
 * again.  A file whose text can be longer than PB_SIZE calls this
 * between its rows (/proc/tcp). */
static void pb_send(struct procbuf *b, queue_t *q)
{
	/* allocb chains through kmalloc, whose largest size-cache is
	 * 2 KB.  Chunk the buffer into <=PB_FLUSH_CHUNK mblks so any
	 * caller can use the full PB_SIZE without hitting that cap. */
#define PB_FLUSH_CHUNK 1024
	size_t off = 0;
	while (off < b->len) {
		size_t n = b->len - off;
		if (n > PB_FLUSH_CHUNK) n = PB_FLUSH_CHUNK;
		mblk_t *mp = allocb(n, 0);
		if (!mp) break;
		kmemcpy(mp->b_wptr, b->buf + off, n);
		mp->b_wptr += n;
		putnext(q, mp);
		off += n;
	}
	b->len = 0;
}

/* Hand the formatted buffer up to the stream head, then send M_HANGUP
 * so the next sys_read after the data is drained returns 0 instead of
 * blocking forever -- procfs entries are one-shot snapshots, not
 * streams. */
static void pb_flush_to_q(struct procbuf *b, queue_t *q)
{
	pb_send(b, q);
	/* The hangup is a metadata mblk -- size 1 just because some
	 * older allocb variants reject size 0; the buffer is unused. */
	mblk_t *hup = allocb(1, 0);
	if (hup) {
		hup->b_datap->db_type = M_HANGUP;
		putnext(q, hup);
	}
}

/* ---- /proc/ps -------------------------------------------------------- */

/* The list has as many rows as there are threads, up to 256 (ADR-0020), and
 * the text has PB_SIZE bytes.  So what is there goes up to the reader before
 * a row that may not fit, as /proc/tcp and /proc/streams send it.  A row is
 * shorter than PS_ROW_MAX bytes: its columns, and a name of at most 31.
 * Until this was so, the list ended after about 90 threads. */
#define PS_ROW_MAX	128

static struct procbuf ps_pb;

static int proc_ps_qopen(queue_t *q)
{
	pb_reset(&ps_pb);
	pb_about(&ps_pb,
	    "ps -- the list of programs the computer is running right now.\n"
	    "A running program is called a 'thread'.  The CPU can only do\n"
	    "one thing at a time per core, so the system switches between\n"
	    "threads dozens of times a second -- too fast to see -- giving\n"
	    "the illusion they all run at once.\n"
	    "  TID   = a unique number naming each thread\n"
	    "  STATE = RUN (on a CPU now), READY (waiting its turn),\n"
	    "          SLEEP (until something that it needs happens),\n"
	    "          STOP (stopped with Ctrl-Z; fg or bg lets it go on)\n"
	    "  PRI   = priority: higher numbers get picked first\n"
	    "  CL    = class: SYS = kernel's own threads, TS or EEVDF =\n"
	    "          your programs (dispadmin changes it)\n"
	    "  TIME  = how many seconds a CPU has worked for it; for main\n"
	    "          and idle, how long their CPU had nothing to do");
	pb_str(&ps_pb, "  TID  STATE  PRI  CL       TIME  NAME\n");
	for (struct kthread *t = kthread_next(-1); t; t = kthread_next((long)t->tid)) {
		if (ps_pb.len + PS_ROW_MAX > PB_SIZE)
			pb_send(&ps_pb, q);
		pb_pad_dec(&ps_pb, t->tid, 5);
		pb_str(&ps_pb, "  ");
		pb_pad_str(&ps_pb, kthread_state_name(t), 6);
		/* Priority: idle threads carry KSCHED_PRI_IDLE = -1; show
		 * those as " - " so the column stays 3 wide without leaking
		 * a minus that looks like an unsigned underflow. */
		pb_putc(&ps_pb, ' ');
		if (t->t_pri == KSCHED_PRI_IDLE) {
			pb_str(&ps_pb, "  -");
		} else {
			pb_pad_dec(&ps_pb, (unsigned long)t->t_pri, 3);
		}
		pb_str(&ps_pb, "  ");
		pb_pad_str(&ps_pb, sclass[t->t_cid]->name, 5);
		pb_seconds(&ps_pb, kthread_cpu_ms(t), 8);
		pb_str(&ps_pb, "  ");
		pb_str(&ps_pb, t->name ? t->name : "?");
		pb_putc(&ps_pb, '\n');
	}
	pb_flush_to_q(&ps_pb, q);
	return 0;
}

/* ---- /proc/meminfo --------------------------------------------------- */

static struct procbuf mem_pb;

static int proc_mem_qopen(queue_t *q)
{
	pb_reset(&mem_pb);
	pb_about(&mem_pb,
	    "meminfo -- how the computer's memory (RAM) is being used.\n"
	    "RAM is the fast scratch space where running programs and\n"
	    "their data live; it is handed out in fixed 4096-byte chunks\n"
	    "called 'pages'.  'free' pages are unused and available.\n"
	    "The 'slab' numbers track a finer allocator the kernel uses\n"
	    "for many small objects so it doesn't waste a whole page on\n"
	    "each.  Watch these across a workload to spot memory leaks.\n"
	    "'model' is a language model that all programs share through\n"
	    "/dev/weights; 0 means this version comes without one.");

	pb_str(&mem_pb, "ram_total_KiB:   ");
	pb_pad_dec(&mem_pb, ram_bytes / 1024, 8); pb_putc(&mem_pb, '\n');
	size_t free_pages = pmm_free_count();
	pb_str(&mem_pb, "pmm_free_pages:  ");
	pb_pad_dec(&mem_pb, free_pages, 8); pb_putc(&mem_pb, '\n');
	pb_str(&mem_pb, "pmm_free_KiB:    ");
	pb_pad_dec(&mem_pb, free_pages * 4, 8); pb_putc(&mem_pb, '\n');

	/* A language model is outside of what pmm counts. */
	pb_str(&mem_pb, "model_KiB:       ");
	pb_pad_dec(&mem_pb, model_bytes() / 1024, 8); pb_putc(&mem_pb, '\n');

	unsigned nc = kmem_num_caches();
	unsigned long total_free = 0, total_used = 0, total_bytes = 0;
	for (unsigned i = 0; i < nc; i++) {
		const struct kmem_cache *c = kmem_get_cache(i);
		total_free  += (unsigned long)c->free_objs;
		total_used  += (unsigned long)(c->total_objs - c->free_objs);
		total_bytes += (unsigned long)c->total_objs * c->obj_size;
	}
	pb_str(&mem_pb, "slab_objs_used:  ");
	pb_pad_dec(&mem_pb, total_used, 8); pb_putc(&mem_pb, '\n');
	pb_str(&mem_pb, "slab_objs_free:  ");
	pb_pad_dec(&mem_pb, total_free, 8); pb_putc(&mem_pb, '\n');
	pb_str(&mem_pb, "slab_bytes_tot:  ");
	pb_pad_dec(&mem_pb, total_bytes, 8); pb_putc(&mem_pb, '\n');

	pb_flush_to_q(&mem_pb, q);
	return 0;
}

/* ---- /proc/slabinfo -------------------------------------------------- */

static struct procbuf slab_pb;

static int proc_slab_qopen(queue_t *q)
{
	pb_reset(&slab_pb);
	pb_about(&slab_pb,
	    "slabinfo -- a detailed breakdown of the small-object memory\n"
	    "allocator.  Rather than carve RAM fresh every time, the\n"
	    "kernel keeps pools ('caches') of same-sized slots and reuses\n"
	    "them, which is much faster.  Each row is one pool: how big\n"
	    "its objects are, how many are in use vs free, and how much\n"
	    "total RAM it holds.  This is the plumbing behind 'meminfo'.");
	pb_str(&slab_pb,
	       "NAME          OBJSZ   USED   FREE  TOTAL  SLABS    KB\n");
	unsigned long total_slabs = 0;
	for (unsigned i = 0; i < kmem_num_caches(); i++) {
		const struct kmem_cache *c = kmem_get_cache(i);
		if (!c) break;
		unsigned long used   = c->total_objs - c->free_objs;
		unsigned long nslabs = c->nslabs;
		unsigned long kib    = nslabs * 4;	/* PAGE_SIZE/1024 */
		total_slabs += nslabs;

		pb_pad_str(&slab_pb, c->name, 12);
		pb_pad_dec(&slab_pb, c->obj_size,   7);
		pb_pad_dec(&slab_pb, used,          7);
		pb_pad_dec(&slab_pb, c->free_objs,  7);
		pb_pad_dec(&slab_pb, c->total_objs, 7);
		pb_pad_dec(&slab_pb, nslabs,        7);
		pb_pad_dec(&slab_pb, kib,           6);
		pb_putc(&slab_pb, '\n');
	}
	pb_pad_str(&slab_pb, "", 40);		/* under SLABS and KB */
	pb_pad_dec(&slab_pb, total_slabs,         7);
	pb_pad_dec(&slab_pb, total_slabs * 4, 6);
	pb_str(&slab_pb, "  (totals)\n");
	pb_flush_to_q(&slab_pb, q);
	return 0;
}

/* ---- /proc/streams --------------------------------------------------- */

static struct procbuf stream_pb;

/* The lists of /proc/streams have no fixed length, the one of the open
 * streams least of all, and a row of that one has none either: a stream
 * can have any number of modules.  The text has PB_SIZE bytes.  So what
 * is there goes up to the reader before a piece that may not fit, as
 * /proc/tcp sends it before a row.  A piece is a name with what stands
 * around it, at most STREAM_PIECE_MAX bytes.  Until this was so, the
 * text ended after some 46 open streams, and the oldest were left out. */
#define STREAM_PIECE_MAX	128
static queue_t *stream_rows_q;

static void stream_room(void)
{
	if (stream_pb.len + STREAM_PIECE_MAX > PB_SIZE)
		pb_send(&stream_pb, stream_rows_q);
}

static void stream_one_registered(const char *name, struct streamtab *st,
				   void *arg)
{
	(void)arg; (void)st;
	stream_room();
	pb_str(&stream_pb, "  ");
	pb_str(&stream_pb, name);
	pb_putc(&stream_pb, '\n');
}

/* The tables by number, cdevsw and bdevsw of Research Unix, three drivers to a line.  They say what the first number of a file in /dev means, which
 * `ll` shows.  Digital UNIX printed such a table with `strsetup -c`; Solaris keeps it in
 * /etc/name_to_major.  Only the first CPU runs this, so the place in the line can be
 * static. */
static int stream_col, stream_pad;

static void stream_numbers_end(void)
{
	if (stream_col) pb_putc(&stream_pb, '\n');
	stream_col = 0;
}

static void stream_one_number(unsigned major, const char *name)
{
	if (!stream_col) {
		stream_room();
		pb_str(&stream_pb, "  ");
	} else {
		while (stream_pad-- > 0) pb_putc(&stream_pb, ' ');
	}
	pb_pad_dec(&stream_pb, major, 2);
	pb_putc(&stream_pb, ' ');
	pb_str(&stream_pb, name);
	stream_pad = 13 - (int)kstrlen(name);
	if (stream_pad < 1) stream_pad = 1;
	if (++stream_col == 3) stream_numbers_end();
}

static int stream_one_disk(unsigned major, struct bdev_entry *e, void *arg)
{
	(void)arg;
	stream_one_number(major, e->name);
	return 0;
}

/* Walk one open stream's write-side queue stack from the head down,
 * stopping at the driver pair (which ends the chain for normal
 * streams; for pipes there's no driver, so we stop after the head). */
static void stream_one_open(struct stdata *sd, void *arg)
{
	(void)arg;
	const char *name = sd->sd_name ? sd->sd_name : "?";
	stream_room();
	pb_str(&stream_pb, "  ");
	pb_pad_str(&stream_pb, name, 10);
	pb_str(&stream_pb, " refs=");
	pb_pad_dec(&stream_pb, sd->sd_refs, 2);
	if (sd->sd_major) {
		pb_str(&stream_pb, " dev=");
		pb_pad_dec(&stream_pb, sd->sd_major, 0);
		pb_putc(&stream_pb, ',');
		pb_pad_dec(&stream_pb, sd->sd_minor, 0);
	}
	pb_str(&stream_pb, "  stack:");
	/* Walk wq downward.  Each q's qinfo->minfo gives a module
	 * name.  Pipes (sd_drv_wq == NULL) just show the head; their
	 * sd_wq->q_next points at the peer's rq which isn't ours. */
	for (queue_t *q = sd->sd_wq; q;
	     q = (sd->sd_drv_wq && q == sd->sd_drv_wq) ? NULL : q->q_next) {
		const char *mn = (q->q_qinfo && q->q_qinfo->qi_minfo)
				 ? q->q_qinfo->qi_minfo->mi_idname : "?";
		stream_room();
		pb_str(&stream_pb, " ");
		pb_str(&stream_pb, mn);
		if (q->q_next && (!sd->sd_drv_wq || q != sd->sd_drv_wq))
			pb_str(&stream_pb, " ->");
	}
	stream_room();
	if (sd->sd_flags & SD_EOF) pb_str(&stream_pb, "  [EOF]");
	if (sd->sd_peer)           pb_str(&stream_pb, "  [pipe]");
	if (sd->sd_flags & SD_KERNEL) pb_str(&stream_pb, "  [kernel]");
	/* A stream that is linked under a multiplexor with I_LINK: which
	 * one, by the table of links.  (Until this was so, the read queues
	 * were followed from the driver up for eight steps, and a stream
	 * with more modules than that was called linked.) */
	struct stdata *upper = stream_linked_under(sd);
	if (upper) {
		pb_str(&stream_pb, "  [linked under ");
		pb_str(&stream_pb, upper->sd_name ? upper->sd_name : "mux");
		pb_putc(&stream_pb, ']');
	}
	pb_putc(&stream_pb, '\n');
}

static void pb_layer(struct procbuf *b, const char *name, uintptr_t reads, uintptr_t writes);	/* at /proc/layers */

static int proc_stream_qopen(queue_t *q)
{
	pb_reset(&stream_pb);
	pb_about(&stream_pb,
	    "streams -- how data flows between programs and hardware.\n"
	    "Every keystroke, network packet, or file byte travels through\n"
	    "a 'stream': a stack of small processing stages plugged\n"
	    "together like pipe segments (this is the classic Unix STREAMS\n"
	    "design).  The first list is the stages available to plug in.\n"
	    "Then come the drivers by number: a file in /dev or /proc has\n"
	    "the number of its driver, as ll shows.  Number 30 is the\n"
	    "driver clone: such a file has the real driver as its second\n"
	    "number, and every open gets a stream of its own.\n"
	    "A read and a write of a program come to VFS first, as they do\n"
	    "for every file, and VFS calls the stream head.  The functions\n"
	    "that do it stand beside them: first reading, then writing.\n"
	    "The last list is every stream currently open, shown top\n"
	    "(nearest the program) to bottom (nearest the device).\n"
	    "[kernel]: the kernel built it for itself, and no program has\n"
	    "it open.");
	_Static_assert(CDEV_MAJ_CLONE == 30, "the text above says 30");
	stream_rows_q = q;
	pb_str(&stream_pb, "registered modules/drivers:\n");
	streams_for_each(stream_one_registered, NULL);
	pb_str(&stream_pb, "\ndrivers by number:\n");
	for (unsigned major = 0; major < CDEV_MAX; major++) {
		struct cdev_entry *e = cdev_lookup(major);
		if (e) stream_one_number(major, e->name);
	}
	stream_numbers_end();
	pb_str(&stream_pb, "\ndisk drivers by number:\n");
	bdev_for_each(stream_one_disk, NULL);
	stream_numbers_end();
	stream_room();
	pb_str(&stream_pb, "\na read and a write of a program:\n  ");
	pb_layer(&stream_pb, "VFS", (uintptr_t)sys_read_impl, (uintptr_t)sys_write_impl);
	stream_room();
	pb_str(&stream_pb, "  ");
	pb_layer(&stream_pb, "strhead", (uintptr_t)stream_fops.read, (uintptr_t)stream_fops.write);
	stream_room();
	pb_str(&stream_pb, "\nopen streams:\n");
	streams_for_each_open(stream_one_open, NULL);
	pb_flush_to_q(&stream_pb, q);
	return 0;
}

/* ---- /proc/cpuload -------------------------------------------------- */

/*
 * One row per CPU: id, idle/busy, current dispatch-queue depth, and
 * the name of the thread that CPU is currently running.  Useful for
 * seeing what each CPU does (`sched_get_cpu_info` in
 * uts/os/proc/sched.c) and noticing if one CPU is doing all the work.
 * The reader itself is not in the rows: sched_get_cpu_info says why.
 *
 * Snapshots are unlocked single-word reads -- a sample may be stale
 * by one instruction, which is fine for a diagnostic dump.
 *
 * Under the rows: what all CPUs together have counted since the start, the
 * interrupts by who it was and by CPU, as vmstat -i and intrstat have them, and
 * the load average (sched_get_counts).  System V shows such counts with sar,
 * BSD with vmstat, and the load average with uptime.  Two readings of a
 * count give how many there were between them.  The kernel time is what sar
 * calls %sys, in seconds.
 */
static struct procbuf cpu_pb;

/* The number of the interrupt of this kind, or "-": it has no handler. */
static void pb_irq(struct procbuf *b, enum intr_kind kind)
{
	unsigned irq = 0;
	while (irq < INTR_IRQS && !(intr_handler(irq) && intr_kind_of(irq) == kind)) irq++;
	if (irq < INTR_IRQS) pb_pad_dec(b, irq, 3);
	else                 pb_str(b, "  -");
	pb_putc(b, ' ');
}

static int proc_cpu_qopen(queue_t *q)
{
	pb_reset(&cpu_pb);
	pb_about(&cpu_pb,
	    "cpuload -- what each processor core is doing this instant.\n"
	    "A modern chip has several independent 'cores', each able to\n"
	    "run one thread at a time.  IDLE means a core has no work and\n"
	    "is resting; BUSY means it is running the thread named under\n"
	    "CURRENT.  The first core runs the kernel; the others only run\n"
	    "programs that calculate.  Reading this file is work for the\n"
	    "first core as well: its row leaves the reader out and names\n"
	    "the thread that is next there.  DISPQ is how many ready\n"
	    "threads wait: all wait in the queue of the first core, and a\n"
	    "core that has nothing to do takes one from there.  TIME is how\n"
	    "many seconds the core has worked so far.  The vector width is\n"
	    "how much one instruction can calculate with; wide vectors make\n"
	    "the AI model faster.\n"
	    "Under the table are counts since kappara started: how often a\n"
	    "core went from one thread to another, how many system calls\n"
	    "programs made, how many interrupts came, and how many seconds\n"
	    "of TIME the cores worked in the kernel.  The interrupts have a\n"
	    "table: the number in /proc/intr (IRQ), who it was, how many\n"
	    "each core got, and how many microseconds the kernel worked on\n"
	    "them.  The load average is how many threads ran or waited for\n"
	    "a core, on average over the last 1, 5 and 15 minutes.");
	unsigned online = sched_ncpu();
	pb_str(&cpu_pb, "cores online: ");
	pb_pad_dec(&cpu_pb, online, 0);
	if (acpi_present && acpi_nr_cpus > online) {
		pb_str(&cpu_pb, "  (the hardware has ");
		pb_pad_dec(&cpu_pb, acpi_nr_cpus, 0);
		pb_str(&cpu_pb, ")");
	}
	pb_str(&cpu_pb, "\nvector width: ");
	pb_pad_dec(&cpu_pb, sve_vector_bytes() * 8, 0);
	pb_str(&cpu_pb, " bits\n\n");

	unsigned long kernel_ms = 0;
	pb_str(&cpu_pb, "CPU  STATE  DISPQ     TIME  CURRENT\n");
	for (unsigned i = 0; i < online; i++) {
		struct sched_cpu_info info;
		sched_get_cpu_info(i, &info);
		kernel_ms += info.kernel_ms;
		pb_pad_dec(&cpu_pb, info.cpu_id, 3);
		pb_str(&cpu_pb, "  ");
		pb_pad_str(&cpu_pb, info.idle ? "IDLE" : "BUSY", 5);
		pb_str(&cpu_pb, "  ");
		pb_pad_dec(&cpu_pb, info.dispq_len, 5);
		pb_str(&cpu_pb, "  ");
		pb_seconds(&cpu_pb, info.busy_ms, 7);
		pb_str(&cpu_pb, "  ");
		pb_str(&cpu_pb, info.cur_name);
		pb_putc(&cpu_pb, '\n');
	}

	struct sched_counts n;
	sched_get_counts(&n);
	pb_str(&cpu_pb, "\nthread switches: ");
	pb_pad_dec(&cpu_pb, n.pswitch, 0);
	pb_str(&cpu_pb, "\nsystem calls: ");
	pb_pad_dec(&cpu_pb, n.syscall, 0);
	pb_str(&cpu_pb, "\ninterrupts: ");
	unsigned long intr = 0;
	for (int k = 0; k < INTR_KINDS; k++)
		for (unsigned i = 0; i < online; i++) intr += n.intr[k][i];
	pb_pad_dec(&cpu_pb, intr, 0);
	pb_str(&cpu_pb, "\nIRQ          ");
	for (unsigned i = 0; i < online; i++) {
		pb_str(&cpu_pb, "     CPU ");
		pb_pad_dec(&cpu_pb, i, 0);
	}
	pb_str(&cpu_pb, "     TIME, us");
	for (int k = 0; k < INTR_KINDS; k++) {
		pb_putc(&cpu_pb, '\n');
		pb_irq(&cpu_pb, k);
		pb_pad_str(&cpu_pb, intr_name[k], 9);
		for (unsigned i = 0; i < online; i++) pb_column(&cpu_pb, n.intr[k][i], 10);
		pb_column(&cpu_pb, n.intr_us[k], 13);
	}
	pb_str(&cpu_pb, "\nkernel time: ");
	pb_seconds(&cpu_pb, kernel_ms, 0);
	pb_str(&cpu_pb, "\nload average:");
	for (int i = 0; i < 3; i++) {
		pb_putc(&cpu_pb, ' ');
		pb_hundredths(&cpu_pb, n.loadavg[i]);
	}
	pb_putc(&cpu_pb, '\n');
	pb_flush_to_q(&cpu_pb, q);
	return 0;
}

/* ---- /proc/intr ----------------------------------------------------- */

/*
 * Every interrupt that has a handler (ADR-0048).  The columns are those of ::interrupts in mdb, the
 * debugger of Solaris, without the three that describe PC hardware.
 */
static int proc_intr_qopen(queue_t *q)
{
	struct procbuf *b = &cpu_pb;
	pb_reset(b);
	pb_about(b,
	    "intr -- the interrupts that have a handler, in the columns of\n"
	    "::interrupts in Solaris.  IRQ: its number at the interrupt\n"
	    "controller.  IPL: its priority level; kappara has no levels,\n"
	    "and while it handles one interrupt all others wait.  Trg: Edg,\n"
	    "it counts once when it comes, or Lvl, it counts as long as the\n"
	    "device holds it.  Type: IPI, one core calls another, or Fixed,\n"
	    "a line of its own.  CPU: the core that gets it.  Share: how\n"
	    "many handlers share it.  ISR(s): the function that is called.\n"
	    "cat /proc/cpuload says how often each one came.\n"
	    "The second list has the threads that each interrupt woke, the\n"
	    "last six, the newest first.  TID is the number in ps, and AGO\n"
	    "says how many seconds ago it was.");
	pb_str(b, "IRQ IPL Trg Type  CPU Share ISR(s)\n");
	for (unsigned irq = 0; irq < INTR_IRQS; irq++) {
		const intr_fn isr = intr_handler(irq);
		uint64_t offset;
		int edge, core;
		if (!isr) continue;
		const int seen = gic_look(irq, &edge, &core) == 0;
		const char *name = ksym_lookup((uint64_t)(uintptr_t)isr, &offset);
		pb_pad_dec(b, irq, 3);
		pb_str(b, "   - ");
		pb_str(b, !seen ? "-  " : edge ? "Edg" : "Lvl");
		pb_str(b, irq < 16 ? " IPI   " : " Fixed ");
		if (irq < 32) pb_str(b, "all");		/* each core has its own */
		else if (seen) pb_pad_dec(b, (unsigned)core, 3);
		else pb_str(b, "  -");
		pb_str(b, "     1 ");
		pb_str(b, name ? name : "?");
		pb_putc(b, '\n');
	}
	unsigned long hz;
	__asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(hz));
	pb_str(b, "\nIRQ   TID      AGO WOKE\n");
	for (unsigned irq = 0; irq < INTR_IRQS; irq++) {
		struct intr_woke woke[INTR_WOKE];
		if (!intr_handler(irq)) continue;
		intr_get_woke(intr_kind_of(irq), woke);
		for (unsigned i = 0; i < INTR_WOKE && woke[i].tid; i++) {
			pb_pad_dec(b, irq, 3);
			pb_pad_dec(b, woke[i].tid, 6);
			pb_seconds(b, (cntpct() - woke[i].since) / (hz / 1000), 9);
			pb_putc(b, ' ');
			pb_str(b, woke[i].name);
			pb_putc(b, '\n');
		}
	}
	pb_flush_to_q(b, q);
	return 0;
}

/* ---- /proc/dispq ---------------------------------------------------- */

/*
 * What the scheduler did since the last look, and the run queues now
 * (ADR-0032; disp_end and disp_begin in uts/os/proc/sched.c).  A snapshot on
 * the app's screen Scheduler is the first part.  The text is written where
 * /proc/cpuload has its own: only the first CPU runs the kernel, and it
 * writes one text at a time.
 */
static void pb_steps(struct procbuf *b, queue_t *q, const struct disp_step *s, unsigned n)
{
	const int eevdf = defaultcid == SCLASS_EEVDF;
	static const char *const what[] = { "queue", "run", "sleep", "end", "intr" };
	static const char *const mode[] = { "user", "call", "kernel", "new" };
	pb_str(b, "       US  STEP     TID  PRI  CPU  USED  MODE");
	pb_str(b, eevdf ? "      OWED     DUE      SHARE\n" : "\n");
	for (; n--; s++) {
		if (b->len > PB_SIZE - 96) pb_send(b, q);
		pb_pad_dec(b, s->ds_when, 9);
		pb_str(b, "  ");
		pb_pad_str(b, what[s->ds_what], 5);
		pb_pad_dec(b, s->ds_tid, 7);
		if (s->ds_what == DISP_INTR) {
			/* Who it is, and what came of it. */
			pb_str(b, "    -");
			pb_pad_dec(b, s->ds_cpu, 5);
			pb_column(b, (unsigned)s->ds_share / 10, 6);
			pb_str(b, "  ");
			pb_pad_str(b, intr_name[s->ds_pri], 8);
			pb_pad_dec(b, (unsigned)s->ds_owed, 4);
			if (s->ds_due) pb_str(b, "  switch");
			if (s->ds_used) {		/* the core that called this one (ADR-0053) */
				pb_str(b, "  from ");
				pb_pad_dec(b, s->ds_used - 1u, 0);
			}
			pb_putc(b, '\n');
			continue;
		}
		/* The interrupt that put it into that queue (ADR-0052), at the end of the line. */
		const char *by = s->ds_what == DISP_QUEUE && s->ds_cpu ? intr_name[s->ds_cpu - 1] : NULL;
		pb_pad_dec(b, s->ds_pri, 5);
		if (s->ds_what == DISP_QUEUE) pb_str(b, "    -");
		else pb_pad_dec(b, s->ds_cpu, 5);
		pb_pad_dec(b, s->ds_used * 10u, 6);
		pb_str(b, "  ");
		pb_pad_str(b, mode[s->ds_mode], eevdf || by ? 6 : 0);
		if (eevdf) {
			pb_ms(b, s->ds_owed, 8);
			pb_ms(b, s->ds_due, 8);
			pb_ms(b, s->ds_share, 11);
		}
		if (by) {
			pb_str(b, "  ");
			pb_str(b, by);
		}
		pb_putc(b, '\n');
	}
}

static int proc_dispq_qopen(queue_t *q)
{
	struct procbuf *b = &cpu_pb;
	const struct disp_step *s;
	uint32_t us;
	unsigned threads, n = disp_end(&s, &us, &threads);
	pb_reset(b);
	pb_about(b,
	    "dispq -- what the scheduler did since the last look, and the\n"
	    "run queues now.  A thread that could run but has no core waits\n"
	    "in the queue of its priority.  A core that is free takes the\n"
	    "first thread of the highest queue.  USED is how many of the\n"
	    "50 ms of its turn a program's thread has used; after them it\n"
	    "goes to the end of a lower queue.\n"
	    "Each look starts a record: who runs and who waits, then every\n"
	    "step.  queue: a thread goes to the end of a queue.  run: a core\n"
	    "takes it.  sleep: it waits for something.  end: it is over.  US\n"
	    "counts microseconds.  MODE is where the thread is: in its\n"
	    "program (user), in a system call, a thread of the kernel, or\n"
	    "just made (new).  After 2048 steps the record is full, and\n"
	    "nothing is written down until the next look.\n"
	    "intr: an interrupt stopped this thread, or a core at rest when\n"
	    "TID is 0.  USED is then how many microseconds the kernel worked\n"
	    "on it.  Behind that is who it was, how many threads got ready,\n"
	    "and switch when the core went to another thread.  The line queue\n"
	    "of each thread that it made ready ends with the same word.\n"
	    "cores: another core called this one, from says which.\n"
	    "With the scheduler EEVDF all programs wait in one queue, and\n"
	    "who is next depends on three times in milliseconds.  OWED: what\n"
	    "the thread should have got and did not, below 0 when it had\n"
	    "more.  DUE: how far away its deadline is.  SHARE: what each\n"
	    "should have got since the record began.  man scheduler.");
	if (n) {
		pb_str(b, "record, begun ");
		pb_pad_dec(b, us / 1000, 0);
		pb_str(b, " ms ago, with ");
		pb_pad_dec(b, threads, 0);
		pb_str(b, " threads\n");
		pb_steps(b, q, s, n);
		pb_putc(b, '\n');
	}
	n = disp_begin(&s);
	pb_str(b, "now\n");
	pb_steps(b, q, s, n);
	pb_flush_to_q(b, q);
	return 0;
}

/* ---- /proc/runq ----------------------------------------------------- */

/*
 * The run queues now, as at the end of /proc/dispq, but no record begins.  The
 * app looks once a second while its screen Scheduler is open.
 */
static int proc_runq_qopen(queue_t *q)
{
	struct procbuf *b = &cpu_pb;
	const struct disp_step *s;
	const unsigned n = disp_now(&s);
	pb_reset(b);
	pb_about(b,
	    "runq -- who runs and who waits for a core at this moment.\n"
	    "run: the thread has the core of the column CPU.  queue: it\n"
	    "waits in the queue of its priority.  The highest queue comes\n"
	    "first, and in each queue the thread that is next.  Who is not\n"
	    "here sleeps.  The columns are those of /proc/dispq, which also\n"
	    "writes down what happens next.  A look at this file does not.");
	pb_steps(b, q, s, n);
	pb_flush_to_q(b, q);
	return 0;
}

/* ---- /proc/netif --------------------------------------------------- */
/*
 * One row per registered netif.  Columns:
 *   NAME    interface name (lo0, slip0, ...)
 *   FLAGS   text flags (UP for now; netifs that exist are always up)
 *   MTU     IP datagram cap in bytes
 *   IP      dotted-quad host address
 *   MASK    dotted-quad netmask
 *
 * The columns match what `ifconfig -a` would print on SVR4.  Real
 * Solaris shows per-zone state, multicast, broadcast, oerrors / ierrors;
 * we have none of that infrastructure yet.
 */

static struct procbuf netif_pb;

static void pb_dotted_quad(struct procbuf *b, uint32_t ip)
{
	pb_pad_dec(b, (ip >> 24) & 0xff, 0); pb_putc(b, '.');
	pb_pad_dec(b, (ip >> 16) & 0xff, 0); pb_putc(b, '.');
	pb_pad_dec(b, (ip >>  8) & 0xff, 0); pb_putc(b, '.');
	pb_pad_dec(b,  ip        & 0xff, 0);
}

static int netif_one_row(struct netif *nif, void *arg)
{
	struct procbuf *b = arg;
	pb_pad_str(b, nif->name, 8);
	pb_str(b, "UP    ");
	pb_pad_dec(b, nif->mtu, 6);
	pb_str(b, "  ");
	/* IP + mask in fixed-width slots so columns line up regardless
	 * of octet width. */
	size_t before = b->len;
	pb_dotted_quad(b, nif->ip);
	while ((b->len - before) < 16) pb_putc(b, ' ');
	pb_dotted_quad(b, nif->netmask);
	pb_putc(b, '\n');
	return 0;
}

static int netif_traffic(struct netif *nif, void *arg)
{
	struct procbuf *b = arg;
	pb_pad_str(b, nif->name, 8);
	pb_pad_dec(b, nif->ipackets, 10);
	pb_pad_dec(b, nif->rbytes,   12);
	pb_pad_dec(b, nif->opackets, 13);
	pb_pad_dec(b, nif->obytes,   12);
	pb_putc(b, '\n');
	return 0;
}

static int netif_beyond(struct netif *nif, void *arg)
{
	struct procbuf *b = arg;
	if (nif->gateway) {
		pb_str(b, "\ngateway:  ");
		pb_dotted_quad(b, nif->gateway);
		pb_putc(b, '\n');
	}
	if (nif->dns) {
		pb_str(b, "dns:      ");
		pb_dotted_quad(b, nif->dns);
		pb_putc(b, '\n');
	}
	return 0;
}

static int proc_netif_qopen(queue_t *q)
{
	pb_reset(&netif_pb);
	pb_about(&netif_pb,
	    "netif -- the network connections this computer has.\n"
	    "Each row is a 'network interface': a doorway for data to\n"
	    "leave and enter the machine.  'lo0' is the loopback -- a\n"
	    "fake internal one the computer uses to talk to itself.\n"
	    "'eth0' is the real network card.  The IP address is this\n"
	    "machine's identity on the network; the netmask says which\n"
	    "other addresses count as 'local' neighbours; MTU is the\n"
	    "biggest chunk of data it will send in one piece.\n"
	    "The second table counts the traffic since the start: packets\n"
	    "and bytes that came in and went out.  The gateway (router)\n"
	    "passes on what is for the rest of the world, and dns is the\n"
	    "machine that knows the addresses of names.");
	pb_str(&netif_pb,
	       "NAME    FLAGS  MTU     IP              NETMASK\n");
	netif_for_each(netif_one_row, &netif_pb);
	pb_str(&netif_pb,
	       "\nNAME    PACKETS IN    BYTES IN  PACKETS OUT   BYTES OUT\n");
	netif_for_each(netif_traffic, &netif_pb);
	netif_for_each(netif_beyond, &netif_pb);
	pb_flush_to_q(&netif_pb, q);
	return 0;
}

/* ---- /proc/arp ----------------------------------------------------- */
/*
 * One row per live ARP cache entry.  Columns:
 *   IP       dotted-quad of the resolved host
 *   MAC      station address learned from the last REQUEST/REPLY
 *   IF       interface the entry was learned on
 *   AGE      seconds since learned/refreshed (arp.c serves entries
 *            older than 300 s but re-requests in the background)
 *
 * Solaris equivalent: `arp -a` / `netstat -p`.
 */

static struct procbuf arp_pb;

static int arp_one_row(const struct arp_view *v, void *arg)
{
	struct procbuf *b = arg;
	size_t before = b->len;
	pb_dotted_quad(b, v->ip);
	while ((b->len - before) < 17) pb_putc(b, ' ');
	for (int i = 0; i < 6; i++) {
		static const char hex[] = "0123456789abcdef";
		if (i) pb_putc(b, ':');
		pb_putc(b, hex[v->mac[i] >> 4]);
		pb_putc(b, hex[v->mac[i] & 0xf]);
	}
	pb_str(b, "  ");
	pb_pad_str(b, v->ifname, 6);
	pb_pad_dec(b, v->age_s, 5);
	pb_str(b, "s\n");
	return 0;
}

static int proc_arp_qopen(queue_t *q)
{
	pb_reset(&arp_pb);
	pb_about(&arp_pb,
	    "arp -- the local network address book.\n"
	    "On the internet, machines are named by IP address, but the\n"
	    "actual cable/wifi hardware delivers to a different, permanent\n"
	    "number burned into each network card: the MAC address.  ARP\n"
	    "is the lookup that maps 'the IP I want to reach' to 'the MAC\n"
	    "to hand the data to'.  Each row is one learned mapping; AGE\n"
	    "is how many seconds ago we confirmed it.");
	pb_str(&arp_pb, "IP               MAC                IF     AGE\n");
	arp_for_each(arp_one_row, &arp_pb);
	pb_flush_to_q(&arp_pb, q);
	return 0;
}

/* ---- /proc/tcp ---------------------------------------------------- */
/*
 * One row per registered TCB.  Columns: state, local port, peer
 * addr:port, send-buf length, srtt and current RTO (both ms).
 */

static struct procbuf tcp_pb;

/* TCP's list has no fixed length (ADR-0022) and the text has PB_SIZE
 * bytes: what is there goes up to the reader before a row that may not
 * fit.  A row has at most TCP_ROW_MAX bytes. */
#define TCP_ROW_MAX	256
static queue_t *tcp_rows_q;

static void tcp_one_row(const struct tcp_tcb_view *v, void *arg)
{
	struct procbuf *b = arg;
	if (b->len + TCP_ROW_MAX > PB_SIZE)
		pb_send(b, tcp_rows_q);
	pb_pad_str(b, v->state_name, 14);
	pb_pad_dec(b, v->local_port, 6);
	pb_str(b, "  ");
	if (v->remote_ip) {
		pb_pad_dec(b, (v->remote_ip >> 24) & 0xff, 0); pb_putc(b, '.');
		pb_pad_dec(b, (v->remote_ip >> 16) & 0xff, 0); pb_putc(b, '.');
		pb_pad_dec(b, (v->remote_ip >>  8) & 0xff, 0); pb_putc(b, '.');
		pb_pad_dec(b,  v->remote_ip        & 0xff, 0); pb_putc(b, ':');
		pb_pad_dec(b, v->remote_port, 0);
	} else {
		pb_str(b, "-");
	}
	pb_str(b, "  sbuf=");
	pb_pad_dec(b, v->snd_buf_len, 0);
	pb_str(b, "  swnd=");
	pb_pad_dec(b, v->snd_wnd, 0);
	pb_str(b, " rwnd=");
	pb_pad_dec(b, v->rcv_wnd, 0);
	pb_str(b, "  cwnd=");
	pb_pad_dec(b, v->cwnd, 0);
	pb_str(b, " ssthresh=");
	pb_pad_dec(b, v->ssthresh, 0);
	pb_str(b, "  srtt=");
	pb_pad_dec(b, v->srtt_ms, 0);
	pb_str(b, "ms rto=");
	pb_pad_dec(b, v->rto_ms, 0);
	pb_str(b, "ms");
	/* Listener backlog -- only shown when non-zero (any TCB whose
	 * state isn't LISTEN has backlog_depth == 0). */
	if (v->backlog_depth) {
		pb_str(b, " backlog=");
		pb_pad_dec(b, v->backlog_depth, 0);
	}
	/* Dup-ACK counter -- non-zero only when we're partway through a
	 * fast-recovery cycle. */
	if (v->dup_acks) {
		pb_str(b, " dupacks=");
		pb_pad_dec(b, v->dup_acks, 0);
	}
	/* Window scaling: only show when negotiated.  Format
	 * "wscale=N" means peer's scaling factor (we always
	 * advertise 0 in TCP_LOCAL_WSCALE). */
	if (v->ws_active) {
		pb_str(b, " wscale=");
		pb_pad_dec(b, v->snd_wnd_shift, 0);
	}
	pb_putc(b, '\n');
}

static int proc_tcp_qopen(queue_t *q)
{
	pb_reset(&tcp_pb);
	pb_about(&tcp_pb,
	    "tcp -- the active network conversations.\n"
	    "TCP is the rulebook that turns the network's unreliable\n"
	    "stream of packets into a dependable two-way pipe (it powers\n"
	    "web pages, telnet, file transfers).  Each row is one\n"
	    "conversation.  LISTEN means a program is waiting for callers\n"
	    "on that port number (a port is like a numbered mailbox);\n"
	    "ESTABLISHED is a live connection.  The other states are steps\n"
	    "in politely opening or closing a connection.\n"
	    "Under the rows, 'segments' counts TCP's packets since kappara\n"
	    "started: those that came in, those that went out, and those\n"
	    "that had to be sent again because no answer came.");
	pb_str(&tcp_pb, "STATE         LPORT  PEER             EXTRAS\n");
	tcp_rows_q = q;
	tcp_for_each_tcb(tcp_one_row, &tcp_pb);
	if (tcp_pb.len + TCP_ROW_MAX > PB_SIZE)
		pb_send(&tcp_pb, q);	/* room for what follows */

	/* Segments of all connections together, since the start. */
	pb_str(&tcp_pb, "\nsegments:  in=");
	pb_pad_dec(&tcp_pb, tcp_seg_counts.in, 0);
	pb_str(&tcp_pb, " out=");
	pb_pad_dec(&tcp_pb, tcp_seg_counts.out, 0);
	pb_str(&tcp_pb, " again=");
	pb_pad_dec(&tcp_pb, tcp_seg_counts.again, 0);
	pb_putc(&tcp_pb, '\n');
	if (tcp_pb.len + TCP_ROW_MAX > PB_SIZE)
		pb_send(&tcp_pb, q);

	/* RX drop tallies.  A public interface is scanned constantly, so
	 * a steady trickle here is normal internet background noise, not
	 * a bug -- these packets are silently dropped (the kernel counts
	 * rather than logging each one, which would flood the console). */
	pb_str(&tcp_pb, "rx drops:  ip_runt=");
	pb_pad_dec(&tcp_pb, net_drop_counts.ip_runt, 0);
	pb_str(&tcp_pb, " ip_badver=");
	pb_pad_dec(&tcp_pb, net_drop_counts.ip_badver, 0);
	pb_str(&tcp_pb, " ip_badihl=");
	pb_pad_dec(&tcp_pb, net_drop_counts.ip_badihl, 0);
	pb_str(&tcp_pb, " ip_badlen=");
	pb_pad_dec(&tcp_pb, net_drop_counts.ip_badlen, 0);
	pb_str(&tcp_pb, "\n           ip_badcsum=");
	pb_pad_dec(&tcp_pb, net_drop_counts.ip_badcsum, 0);
	pb_str(&tcp_pb, " tcp_badcsum=");
	pb_pad_dec(&tcp_pb, net_drop_counts.tcp_badcsum, 0);
	pb_putc(&tcp_pb, '\n');

	pb_flush_to_q(&tcp_pb, q);
	return 0;
}

/* ---- /proc/slip ---------------------------------------------------- */
/*
 * Per-line counters for the slip0 stream.  rx_bytes is what the mini-
 * UART rx kthread has pulled off the wire (regardless of framing);
 * frame counters come from the slip module's own state.
 */

static struct procbuf slip_pb;

static int proc_slip_qopen(queue_t *q)
{
	pb_reset(&slip_pb);
	pb_about(&slip_pb,
	    "slip -- a network link that runs over a plain serial cable.\n"
	    "SLIP (Serial Line IP) is one of the oldest ways to carry\n"
	    "internet traffic: it squeezes network packets down a simple\n"
	    "two-wire serial port, the kind older computers used for\n"
	    "modems and terminals.  These counters tally how many bytes\n"
	    "and frames have crossed it.  On this machine it is usually\n"
	    "idle -- the fast network card (eth0) carries real traffic.");
	pb_str(&slip_pb, "iface:  slip0  (mini-UART at 0x3F215040)\n");
	pb_str(&slip_pb, "rx_bytes_total:  ");
	pb_pad_dec(&slip_pb, slip_rx_byte_count(), 8); pb_putc(&slip_pb, '\n');
	struct slip_state_view sv;
	if (slip_get_stats(&sv) == 0) {
		pb_str(&slip_pb, "rx_frames:       ");
		pb_pad_dec(&slip_pb, sv.rx_frames,   8); pb_putc(&slip_pb, '\n');
		pb_str(&slip_pb, "rx_runts:        ");
		pb_pad_dec(&slip_pb, sv.rx_runts,    8); pb_putc(&slip_pb, '\n');
		pb_str(&slip_pb, "rx_overflow:     ");
		pb_pad_dec(&slip_pb, sv.rx_overflow, 8); pb_putc(&slip_pb, '\n');
		pb_str(&slip_pb, "tx_frames:       ");
		pb_pad_dec(&slip_pb, sv.tx_frames,   8); pb_putc(&slip_pb, '\n');
	} else {
		pb_str(&slip_pb, "(slip not initialised)\n");
	}
	pb_flush_to_q(&slip_pb, q);
	return 0;
}

/* ---- /proc/acpi, /proc/pci, /proc/efi -- AWS.md stage A-D ---------- */
/*
 * Snapshots of the firmware discovery state populated during early
 * boot (efi_main, acpi_init, pcie_init).  Under the `-kernel` boot
 * path /proc/acpi and /proc/pci report "not present"; /proc/efi is
 * only meaningful under UEFI.  Cheap to query and useful for
 * confirming what we found on AWS Graviton (or AAVMF in QEMU).
 *
 * The backing globals live in <kappara/arch/{acpi,efi,pcie}.h>.
 */

static struct procbuf acpi_pb;

static int proc_acpi_qopen(queue_t *q)
{
	pb_reset(&acpi_pb);
	pb_about(&acpi_pb,
	    "acpi -- the hardware description the firmware handed us.\n"
	    "When a computer powers on, its built-in firmware inventories\n"
	    "the hardware -- how many CPUs, where the interrupt controller\n"
	    "lives, where the PCI slots are -- and leaves the answers in\n"
	    "memory as ACPI tables.  The operating system reads them to\n"
	    "learn the shape of the machine it woke up on, instead of\n"
	    "guessing.  These lines are the summary of what we found.");
	if (!acpi_present) {
		pb_str(&acpi_pb, "acpi: not present (booted via -kernel)\n");
		pb_flush_to_q(&acpi_pb, q);
		return 0;
	}
	pb_str(&acpi_pb, "rsdp:        0x");
	pb_hex(&acpi_pb, (unsigned long)(uintptr_t)efi_acpi_rsdp, 0);
	pb_putc(&acpi_pb, '\n');

	pb_str(&acpi_pb, "gic_version: ");
	pb_pad_dec(&acpi_pb, acpi_gic_version, 0);
	pb_putc(&acpi_pb, '\n');
	pb_str(&acpi_pb, "gicd_base:   0x");
	pb_hex(&acpi_pb, acpi_gicd_base, 0);
	pb_putc(&acpi_pb, '\n');
	pb_str(&acpi_pb, "gicr_base:   0x");
	pb_hex(&acpi_pb, acpi_gicr_base, 0);
	pb_str(&acpi_pb, "  len 0x");
	pb_hex(&acpi_pb, acpi_gicr_length, 0);
	pb_putc(&acpi_pb, '\n');

	pb_str(&acpi_pb, "cpus:        ");
	pb_pad_dec(&acpi_pb, acpi_nr_cpus, 0);
	pb_putc(&acpi_pb, '\n');
	for (uint32_t i = 0; i < acpi_nr_cpus; i++) {
		pb_str(&acpi_pb, "  cpu");
		pb_pad_dec(&acpi_pb, i, 0);
		pb_str(&acpi_pb, " mpidr 0x");
		pb_hex(&acpi_pb, acpi_cpu_mpidr[i], 0);
		pb_putc(&acpi_pb, '\n');
	}

	pb_str(&acpi_pb, "pcie_ecam:   0x");
	pb_hex(&acpi_pb, acpi_pcie_ecam_base, 0);
	pb_str(&acpi_pb, "  bus ");
	pb_pad_dec(&acpi_pb, acpi_pcie_bus_start, 0);
	pb_str(&acpi_pb, "..");
	pb_pad_dec(&acpi_pb, acpi_pcie_bus_end, 0);
	pb_putc(&acpi_pb, '\n');

	pb_str(&acpi_pb, "timer_ns_el1_gsiv:   ");
	pb_pad_dec(&acpi_pb, acpi_timer_ns_el1_gsiv, 0);
	pb_putc(&acpi_pb, '\n');
	pb_str(&acpi_pb, "timer_virt_el1_gsiv: ");
	pb_pad_dec(&acpi_pb, acpi_timer_virt_el1_gsiv, 0);
	pb_putc(&acpi_pb, '\n');

	pb_str(&acpi_pb, "fadt_flags:  0x");
	pb_hex(&acpi_pb, acpi_fadt_flags, 0);
	pb_putc(&acpi_pb, '\n');

	pb_flush_to_q(&acpi_pb, q);
	return 0;
}

static struct procbuf pci_pb;

static int proc_pci_qopen(queue_t *q)
{
	pb_reset(&pci_pb);
	pb_about(&pci_pb,
	    "pci -- the expansion devices plugged into the machine.\n"
	    "PCIe is the high-speed bus that connects add-on hardware --\n"
	    "network cards, disk controllers, graphics -- to the CPU.\n"
	    "Every device announces itself with a vendor number, a device\n"
	    "number, and a 'class' saying what kind of thing it is.  Each\n"
	    "row here is one device the system discovered while scanning\n"
	    "that bus at startup.");
	if (pci_nr_devs == 0) {
		pb_str(&pci_pb,
		       "pcie: no devices enumerated "
		       "(no ACPI MCFG -- booted via -kernel?)\n");
		pb_flush_to_q(&pci_pb, q);
		return 0;
	}
	pb_str(&pci_pb,
	       "BDF      VID:DID    CLASS  HDR  MSI-X  BARs\n");
	for (uint32_t i = 0; i < pci_nr_devs; i++) {
		struct pci_device *p = &pci_devs[i];
		pb_hex(&pci_pb, p->bus, 2); pb_putc(&pci_pb, ':');
		pb_hex(&pci_pb, p->dev, 2); pb_putc(&pci_pb, '.');
		pb_pad_dec(&pci_pb, p->fn, 0);
		pb_str(&pci_pb, "   ");
		pb_hex(&pci_pb, p->vendor_id, 4); pb_putc(&pci_pb, ':');
		pb_hex(&pci_pb, p->device_id, 4);
		pb_str(&pci_pb, "  ");
		pb_hex(&pci_pb, p->class_subclass, 4);
		pb_str(&pci_pb, "  ");
		pb_hex(&pci_pb, p->header_type, 2);
		pb_str(&pci_pb, "   ");
		if (p->msix_cap) {
			pb_str(&pci_pb, "0x");
			pb_hex(&pci_pb, p->msix_cap, 2);
		} else {
			pb_str(&pci_pb, "-   ");
		}
		pb_str(&pci_pb, "   ");
		for (int j = 0; j < 6; j++) {
			if (p->bar[j]) {
				pb_hex(&pci_pb, p->bar[j], 8);
				if (j < 5) pb_putc(&pci_pb, ' ');
			}
		}
		pb_putc(&pci_pb, '\n');
	}
	pb_flush_to_q(&pci_pb, q);
	return 0;
}

/* EFI memory descriptor `type` field decode -- only the ones that
 * actually show up under AAVMF + Graviton are named; others print
 * as a number. */
static const char *efi_mem_type_name(uint32_t t)
{
	switch (t) {
	case 0:  return "Reserved";
	case 1:  return "LoaderCode";
	case 2:  return "LoaderData";
	case 3:  return "BootCode";
	case 4:  return "BootData";
	case 5:  return "RuntimeCode";
	case 6:  return "RuntimeData";
	case 7:  return "Conventional";
	case 8:  return "Unusable";
	case 9:  return "ACPIReclaim";
	case 10: return "ACPINVS";
	case 11: return "MMIO";
	case 12: return "MMIOPort";
	case 13: return "PalCode";
	case 14: return "Persistent";
	default: return "?";
	}
}

static struct procbuf efi_pb;

static int proc_efi_qopen(queue_t *q)
{
	pb_reset(&efi_pb);
	pb_about(&efi_pb,
	    "efi -- the map of physical memory the firmware gave us.\n"
	    "Before the operating system starts, the firmware (UEFI) has\n"
	    "already claimed some regions of RAM for itself and marks\n"
	    "which are free, which are reserved, and which hold boot data.\n"
	    "This memory map is the OS's ground truth for which RAM it is\n"
	    "allowed to use.  Each row is one region: where it starts, how\n"
	    "big it is, and what it is reserved for.");
	if (!efi_memmap_buf || !efi_memmap_size ||
	    !efi_memmap_descriptor_size) {
		pb_str(&efi_pb,
		       "efi: no memory map (booted via -kernel)\n");
		pb_flush_to_q(&efi_pb, q);
		return 0;
	}
	pb_str(&efi_pb, "TYPE          START              PAGES     END\n");

	const uint8_t *p   = (const uint8_t *)efi_memmap_buf;
	const uint8_t *end = p + efi_memmap_size;
	uint64_t       step = efi_memmap_descriptor_size;
	while (p + step <= end) {
		const struct efi_memory_descriptor *d =
			(const struct efi_memory_descriptor *)p;
		uint64_t bytes = d->number_of_pages * 4096;
		pb_pad_str(&efi_pb, efi_mem_type_name(d->type), 13);
		pb_putc(&efi_pb, ' ');
		pb_str(&efi_pb, "0x");
		pb_hex(&efi_pb, d->physical_start, 16);
		pb_str(&efi_pb, " ");
		pb_pad_dec(&efi_pb, d->number_of_pages, 8);
		pb_str(&efi_pb, "  0x");
		pb_hex(&efi_pb, d->physical_start + bytes, 16);
		pb_putc(&efi_pb, '\n');
		p += step;
	}

	pb_flush_to_q(&efi_pb, q);
	return 0;
}

/* ---- /proc/nvme -- AWS.md stage F: NVMe controller summary ---------- */

static struct procbuf nvme_pb;

static int proc_nvme_qopen(queue_t *q)
{
	struct nvme_info info;
	nvme_get_info(&info);

	pb_reset(&nvme_pb);
	pb_about(&nvme_pb,
	    "nvme -- the solid-state disk and how it is organised.\n"
	    "NVMe is the modern, fast way CPUs talk to flash storage (SSDs).\n"
	    "Unlike RAM, a disk keeps its contents after the power is off,\n"
	    "so it is where files are stored permanently.  A disk is\n"
	    "addressed as a long row of equal-sized blocks (usually 512\n"
	    "bytes each); these lines report the model, total block count,\n"
	    "and where this machine's persistent /home folder lives on it.");
	if (!info.present) {
		pb_str(&nvme_pb,
		       "nvme: no controller (no PCI class 0x0108 found)\n");
		pb_flush_to_q(&nvme_pb, q);
		return 0;
	}
	pb_str(&nvme_pb, "version:     ");
	pb_pad_dec(&nvme_pb, info.major, 0); pb_putc(&nvme_pb, '.');
	pb_pad_dec(&nvme_pb, info.minor, 0); pb_putc(&nvme_pb, '.');
	pb_pad_dec(&nvme_pb, info.tertiary, 0);
	pb_putc(&nvme_pb, '\n');

	pb_str(&nvme_pb, "bar0:        0x");
	pb_hex(&nvme_pb, info.bar0, 0);
	pb_putc(&nvme_pb, '\n');

	pb_str(&nvme_pb, "vid:         0x");
	pb_hex(&nvme_pb, info.vid, 4);
	pb_putc(&nvme_pb, '\n');

	pb_str(&nvme_pb, "model:       "); pb_str(&nvme_pb, info.model);
	pb_putc(&nvme_pb, '\n');
	pb_str(&nvme_pb, "serial:      "); pb_str(&nvme_pb, info.serial);
	pb_putc(&nvme_pb, '\n');
	pb_str(&nvme_pb, "firmware:    "); pb_str(&nvme_pb, info.firmware);
	pb_putc(&nvme_pb, '\n');

	pb_str(&nvme_pb, "ns1_blocks:  ");
	pb_pad_dec(&nvme_pb, info.ns1_blocks, 0);
	pb_putc(&nvme_pb, '\n');
	pb_str(&nvme_pb, "ns1_lba:     ");
	pb_pad_dec(&nvme_pb, info.ns1_lba_bytes, 0);
	pb_str(&nvme_pb, " bytes\n");
	pb_str(&nvme_pb, "ns1_size:    ");
	pb_pad_dec(&nvme_pb,
		   (info.ns1_blocks * info.ns1_lba_bytes) >> 20, 0);
	pb_str(&nvme_pb, " MB\n");

	pb_flush_to_q(&nvme_pb, q);
	return 0;
}

/* ---- /proc/mounts -- what is mounted ------------------------------- */

static struct procbuf mounts_pb;

/* Render an absolute path by walking d_parent up to the root, then
 * writing the names back out forward.  Root prints as "/".
 * Mountpoints are siblings of /, /usr/bin etc. so the depth is
 * bounded -- a 16-deep stack is wildly safe. */
static void pb_dentry_path(struct procbuf *b, struct dentry *d)
{
	if (!d) { pb_str(b, "?"); return; }
	if (d == vfs_root()) { pb_putc(b, '/'); return; }

	struct dentry *stack[16];
	int n = 0;
	struct dentry *p = d;
	while (p && p != vfs_root() && n < 16) {
		stack[n++] = p;
		p = p->d_parent;
	}
	for (int i = n - 1; i >= 0; i--) {
		pb_putc(b, '/');
		const char *name = stack[i]->d_name;
		if (!name) { pb_str(b, "?"); continue; }
		while (*name) pb_putc(b, *name++);
	}
}

static void mount_row(struct procbuf *b, struct vfs *v)
{
	struct statvfs st;
	pb_str(b, v->vfs_bdev->bd_name ? v->vfs_bdev->bd_name : "?");
	pb_str(b, "  on  ");
	pb_dentry_path(b, v->vfs_vnodecovered);
	pb_str(b, "  type ");
	pb_str(b, vfssw[v->vfs_fstype].vsw_name);
	pb_str(b, "  ");
	if (v->vfs_op->vfs_statvfs(v, &st) == 0) {
		pb_pad_dec(b, st.f_blocks * st.f_frsize / 1024, 0);
		pb_str(b, " KB, ");
		pb_pad_dec(b, st.f_bfree * st.f_frsize / 1024, 0);
		pb_str(b, " KB free");
	}
	pb_putc(b, '\n');
}

/* What the disk under a mount has read and written (buf_io_counts). */
static void mount_io_row(struct procbuf *b, struct vfs *v)
{
	const struct block_device *bd = v->vfs_bdev;
	unsigned long reads, writes;
	buf_io_counts(bd->bd_dev, &reads, &writes);
	pb_pad_str(b, bd->bd_name ? bd->bd_name : "?", 9);
	pb_pad_dec(b, reads, 13);
	pb_pad_dec(b, writes, 9);
	pb_putc(b, '\n');
}

static int proc_mounts_qopen(queue_t *q)
{
	pb_reset(&mounts_pb);
	pb_about(&mounts_pb,
	    "mounts -- where each storage area appears in the file tree.\n"
	    "Unix presents all storage as one big tree of folders starting\n"
	    "at '/'.  A physical disk or in-memory area is 'mounted' onto\n"
	    "a folder, so its files appear there.  Each row says which\n"
	    "device is attached at which folder, and what format\n"
	    "(filesystem) its data is stored in, and how much space it\n"
	    "has: disk space in all, and what is still free.\n"
	    "The second table counts, for each of these disks, the blocks\n"
	    "of 4096 bytes that were read from it and written to it since\n"
	    "kappara started.  A block that the kernel still had in memory\n"
	    "is not read again, and so not counted.");
	pb_str(&mounts_pb, "DEVICE     MOUNTPOINT     FSTYPE  SPACE\n");
	for (struct vfs *v = rootvfs; v; v = v->vfs_next) mount_row(&mounts_pb, v);
	pb_str(&mounts_pb, "\nDISK       BLOCKS READ  WRITTEN\n");
	for (struct vfs *v = rootvfs; v; v = v->vfs_next) mount_io_row(&mounts_pb, v);
	pb_flush_to_q(&mounts_pb, q);
	return 0;
}

/* ---- /proc/vfssw -- the types of file systems (ADR-0055) ------------ */

/* The function at this address, in a column, by its name in the kernel's own symbol table. */
static void pb_function(struct procbuf *b, uintptr_t fn, int width)
{
	uint64_t offset;
	const char *name = fn ? ksym_lookup(fn, &offset) : "-";
	pb_pad_str(b, name ? name : "?", width);
}

/* The text is written where /proc/mounts has its own: only the first CPU runs the kernel, and it
 * writes one text at a time. */
static int proc_vfssw_qopen(queue_t *q)
{
	struct procbuf *b = &mounts_pb;
	pb_reset(b);
	pb_about(b,
	    "vfssw -- the types of file systems that this kernel has, and the\n"
	    "functions of each.  The table is that of System V.\n"
	    "MOUNTED: how many disks are mounted as this type now.\n"
	    "INIT: called once, when kappara starts.  MOUNT: checks a disk\n"
	    "and puts its files into the tree of names.  STATVFS: says how\n"
	    "big a mounted disk is, and how much of it is free.\n"
	    "cat /proc/mounts says which disk is mounted where.");
	pb_str(b, "TYPE  MOUNTED  INIT      MOUNT      STATVFS\n");
	for (int i = 0; i < nfstype; i++) {
		const struct vfssw *t = &vfssw[i];
		unsigned mounted = 0;
		for (struct vfs *v = rootvfs; v; v = v->vfs_next) mounted += v->vfs_fstype == i;
		pb_pad_str(b, t->vsw_name, 5);
		pb_column(b, mounted, 8);
		pb_str(b, "  ");
		pb_function(b, (uintptr_t)t->vsw_init, 8);
		pb_str(b, "  ");
		pb_function(b, (uintptr_t)t->vsw_vfsops->vfs_mount, 9);
		pb_str(b, "  ");
		pb_function(b, (uintptr_t)t->vsw_vfsops->vfs_statvfs, 0);
		pb_putc(b, '\n');
	}
	pb_flush_to_q(b, q);
	return 0;
}

/* ---- /proc/layers -- what a read goes through (ADR-0056) ------------- */

/* Files of one kind have the same functions and are in the same file system, or in none.  For those in none
 * there are three tables of functions, and kfs mounts four disks at most: seven kinds.  A kind can be in
 * every directory that stands right under "/"; for more than KIND_DIRS of them the line ends in "...". */
#define FILE_KINDS	16
#define KIND_DIRS	8
static struct file_kind {
	const struct file_ops *fops;
	const struct vfs      *vfsp;
	int                    disks;		/* the files are disks themselves, in /dev */
	unsigned               files, dirs;
	struct dentry         *dir[KIND_DIRS];
	int                    more;		/* directories that had no room here */
} file_kinds[FILE_KINDS];

/* Where a file in the directory `d` is, in short: the directory right under "/", or the one that its disk
 * is mounted on. */
static struct dentry *place_of(struct dentry *d)
{
	while (d->d_parent && d->d_parent != vfs_root()
	       && d->d_parent->d_inode->i_vfsp == d->d_inode->i_vfsp)
		d = d->d_parent;
	return d;
}

/* Walk over the whole tree of names and count.  Nothing else runs in the kernel meanwhile. */
static unsigned count_kinds(void)
{
	unsigned n = 0;
	for (struct dentry *d = vfs_root(); d; d = vfs_next(d)) {
		const struct inode *i = d->d_inode;
		if (!i || i->i_type == INODE_DIR) continue;
		struct file_kind *k = file_kinds;
		while (k < file_kinds + n && (k->fops != i->i_fops || k->vfsp != i->i_vfsp)) k++;
		if (k == file_kinds + n) {
			if (n == FILE_KINDS) continue;
			n++;
			kmemset(k, 0, sizeof(*k));
			k->fops  = i->i_fops;
			k->vfsp  = i->i_vfsp;
			k->disks = i->i_type == INODE_BLOCKDEV;
		}
		k->files++;
		struct dentry *at = place_of(d->d_parent);
		unsigned w = 0;
		while (w < k->dirs && k->dir[w] != at) w++;
		if (w < k->dirs) continue;
		if (w < KIND_DIRS) k->dir[k->dirs++] = at;
		else k->more = 1;
	}
	return n;
}

static void pb_layer(struct procbuf *b, const char *name, uintptr_t reads, uintptr_t writes)
{
	pb_pad_str(b, name ? name : "?", 8);
	pb_str(b, "  ");
	pb_function(b, reads, 16);
	pb_str(b, "  ");
	pb_function(b, writes, 0);
	pb_putc(b, '\n');
}

static int proc_layers_qopen(queue_t *q)
{
	struct procbuf *b = &mounts_pb;		/* as /proc/vfssw */
	const unsigned n = count_kinds();
	pb_reset(b);
	pb_about(b,
	    "layers -- what a read and a write go through.  There is one part\n"
	    "for each kind of file: files of one kind have the same functions\n"
	    "and are on the same disk.\n"
	    "Each line is a layer: its name, the function of the kernel that\n"
	    "reads there, and the one that writes.  '-': nothing can write.\n"
	    "A program calls the layer at the top, and each layer calls the\n"
	    "one under it.  The last line is the disk, and how big it is.\n"
	    "The disks in /dev have different drivers, so what they have in\n"
	    "common ends at the buffers.\n"
	    "cat /proc/vfssw shows the types of file systems.");
	for (const struct file_kind *k = file_kinds; k < file_kinds + n; k++) {
		const struct file_ops *ops = k->fops;
		const struct vfs *v = k->vfsp;
		if (k > file_kinds) pb_putc(b, '\n');
		pb_pad_dec(b, k->files, 0);
		pb_str(b, k->files == 1 ? " file in" : " files in");
		for (unsigned i = 0; i < k->dirs; i++) {
			pb_putc(b, ' ');
			pb_dentry_path(b, k->dir[i]);
		}
		pb_str(b, k->more ? " ...\n" : "\n");
		pb_layer(b, "VFS", (uintptr_t)sys_read_impl, (uintptr_t)sys_write_impl);
		pb_layer(b, v ? vfssw[v->vfs_fstype].vsw_name : ops->name, (uintptr_t)ops->read,
			 (uintptr_t)ops->write);
		if (v || k->disks)		/* every disk is behind the buffers */
			pb_layer(b, "buffers", (uintptr_t)bread, (uintptr_t)bwrite);
		if (v) {
			const struct block_device *bd = v->vfs_bdev;
			const struct bdev_entry *e = bdev_lookup(MAJOR(bd->bd_dev));
			pb_layer(b, e->name, (uintptr_t)e->d_strategy, (uintptr_t)e->d_strategy);
			pb_pad_str(b, bd->bd_name, 8);
			pb_str(b, "  ");
			pb_pad_dec(b, (unsigned long)bd->bd_nblocks * BLK_SIZE / 1024, 0);
			pb_str(b, " KB\n");
		}
		pb_send(b, q);
	}
	pb_flush_to_q(b, q);
	return 0;
}

/* ---- /proc/buf -- what is in the buffers (ADR-0057) ------------------ */

static struct held {			/* a block, and what the kernel can say about it */
	dev_t          dev;
	uint64_t       blkno;
	const char    *disk, *kind;
	struct dentry *file;
} held[BUF_POOL_SIZE];

/* What are the first n of these blocks for?  Nothing was noted while kappara worked.  Each mounted file system is
 * asked now, and it answers from memory. */
static void ask_blocks(unsigned n)
{
	for (struct held *h = held; h < held + n; h++) {
		const struct bdev_entry *e = bdev_lookup(MAJOR(h->dev));
		h->disk = e ? e->name : "-";	/* of a disk that is not mounted, the driver */
		h->kind = "-";
		h->file = NULL;
		for (struct vfs *v = rootvfs; v; v = v->vfs_next) {
			if (v->vfs_bdev->bd_dev != h->dev) continue;
			const char *kind = v->vfs_op->vfs_area(v, h->blkno, NULL);
			h->disk = v->vfs_bdev->bd_name;
			if (kind) h->kind = kind;
		}
	}
	for (struct dentry *d = vfs_root(); d; d = vfs_next(d)) {
		struct inode *ino = d->d_inode;
		uint64_t bn, run;
		if (!ino || !ino->i_vfsp || !ino->i_fops->bmap) continue;
		const dev_t dev = ino->i_vfsp->vfs_bdev->bd_dev;
		for (uint64_t lbn = 0; ino->i_fops->bmap(ino, lbn, &bn, &run) == 0; lbn += run + 1)
			for (struct held *h = held; h < held + n; h++) {
				if (h->dev != dev || h->blkno < bn || h->blkno > bn + run) continue;
				h->kind = ino->i_type == INODE_DIR ? "directory" : "file";
				h->file = d;
			}
	}
}

/* The end of a line: what the block is for. */
static void pb_held(struct procbuf *b, const struct held *h)
{
	pb_str(b, "  ");
	pb_str(b, h->kind);
	if (h->file) {
		pb_putc(b, ' ');
		pb_dentry_path(b, h->file);
	}
	pb_putc(b, '\n');
}

static void pb_count(struct procbuf *b, const char *name, unsigned long v, const char *what)
{
	pb_pad_str(b, name, 6);
	pb_column(b, v, 10);
	pb_str(b, what);
}

static void pb_kind(struct procbuf *b, const char *kind)
{
	unsigned n = 0;
	for (unsigned i = 0; i < BUF_POOL_SIZE; i++) n += !kstrcmp(held[i].kind, kind);
	pb_pad_str(b, kind, 12);
	pb_column(b, n, 7);
	pb_putc(b, '\n');
}

static int proc_buf_qopen(queue_t *q)
{
	struct procbuf *b = &mounts_pb;		/* as /proc/vfssw */
	unsigned long asked, reads, writes;
	buf_counts(&asked, &reads, &writes);
	for (unsigned i = 0; i < BUF_POOL_SIZE; i++) {
		held[i].dev   = buf_nth(i)->b_dev;
		held[i].blkno = buf_nth(i)->b_blkno;
	}
	ask_blocks(BUF_POOL_SIZE);
	pb_reset(b);
	pb_about(b,
	    "buf -- what is in the buffers.  A disk is slow, so the kernel keeps\n"
	    "the blocks that were used last in memory, one in each buffer.  A\n"
	    "block has 4096 bytes.  The first three lines count since the start.\n"
	    "BLOCK: its number on the disk.  USES: how often it was asked for\n"
	    "since it is here.  KIND: what it is for.  'file' and 'directory'\n"
	    "are followed by the name, the other words are those of the file\n"
	    "system.  free: the file is gone, its block is still in memory.\n"
	    "'-': the disk is not mounted, or the buffer is still empty.\n"
	    "cat /proc/mounts counts for each disk.");
	pb_count(b, "LREAD",  asked,  "   blocks asked for\n");
	pb_count(b, "BREAD",  reads,  "   of them came from a disk\n");
	pb_count(b, "BWRITE", writes, "   blocks written to a disk\n");

	pb_str(b, "\nKIND        BUFFERS\n");
	pb_kind(b, "file");
	pb_kind(b, "directory");
	for (int i = 0; i < nfstype; i++)
		for (const char *const *w = vfssw[i].vsw_vfsops->vfs_areas; *w; w++) pb_kind(b, *w);
	pb_kind(b, "-");

	pb_str(b, "\nBUF  DISK      BLOCK  USES  KIND\n");
	for (unsigned i = 0; i < BUF_POOL_SIZE; i++) {
		pb_pad_dec(b, i, 3);
		pb_str(b, "  ");
		pb_pad_str(b, held[i].disk, 8);
		pb_column(b, held[i].blkno, 7);
		pb_column(b, buf_nth(i)->b_uses, 6);
		pb_held(b, &held[i]);
		if (b->len > PB_SIZE / 2) pb_send(b, q);
	}
	pb_flush_to_q(b, q);
	return 0;
}

/* ---- /proc/bio -- what read() and write() did with files (ADR-0062) --- */

/* The name of a disk, or of its driver when the disk is not mounted. */
static const char *disk_name(dev_t dev)
{
	const struct bdev_entry *e = bdev_lookup(MAJOR(dev));
	const char *name = e ? e->name : "-";
	for (struct vfs *v = rootvfs; v; v = v->vfs_next)
		if (v->vfs_bdev->bd_dev == dev) name = v->vfs_bdev->bd_name;
	return name;
}

static void pb_named(struct procbuf *b, const char *what, unsigned long v)
{
	pb_str(b, what);
	pb_pad_dec(b, v, 0);
}

/* The beginning of a line: `deep` calls down, into a function of this layer or back from it.  The signs are those of
 * Solaris's dtrace -F.  After it comes what the function is asked for, or what it gives back. */
static void pb_way(struct procbuf *b, int deep, int back, uintptr_t fn, const char *layer)
{
	for (int i = 0; i < deep; i++) pb_putc(b, ' ');
	pb_str(b, back ? deep ? "<- " : "<= " : deep ? "-> " : "=> ");
	pb_function(b, fn, 19 - deep);
	pb_putc(b, ' ');
	pb_pad_str(b, layer, 8);
	pb_putc(b, ' ');
}

/* Down to the buffers and back, and on to the driver if they called it. */
static void pb_trip(struct procbuf *b, const struct bio_block *k)
{
	const int reads = k->fn == BIO_BREAD, flushes = k->fn == BIO_BFLUSH;
	const uintptr_t fn = reads ? (uintptr_t)bread : flushes ? (uintptr_t)bflush : (uintptr_t)bwrite;
	pb_way(b, 2, 0, fn, "buffers");
	if (flushes) {
		pb_str(b, disk_name(k->dev));
	} else {
		pb_named(b, "block ", k->blkno);
		if (k->kind) pb_putc(b, ' ');
		if (k->kind) pb_str(b, k->kind);
	}
	pb_putc(b, '\n');
	if (k->driver) {
		const struct bdev_entry *e = bdev_lookup(MAJOR(k->dev));
		const uintptr_t of = flushes ? (uintptr_t)e->d_flush : (uintptr_t)e->d_strategy;
		pb_way(b, 3, 0, of, e->name);
		pb_str(b, disk_name(k->dev));
		pb_putc(b, '\n');
		pb_way(b, 3, 1, of, "");
		pb_pad_dec(b, k->took, 0);
		pb_str(b, " us\n");
	}
	pb_way(b, 2, 1, fn, "");
	pb_str(b, reads ? "" : flushes ? "0" : "0, ");		/* bread gives a buffer, the other two 0 */
	if (!flushes) pb_named(b, "buffer ", k->buf);
	pb_putc(b, '\n');
}

static void pb_result(struct procbuf *b, uintptr_t fn, int deep, long n)
{
	pb_way(b, deep, 1, fn, "");
	pb_named(b, n < 0 ? "-" : "", n < 0 ? -(unsigned long)n : (unsigned long)n);
	pb_putc(b, '\n');
}

static void pb_call(struct procbuf *b, const struct bio_call *c, queue_t *q)
{
	const uintptr_t vfs = c->writes ? (uintptr_t)sys_write_impl : (uintptr_t)sys_read_impl;
	const uintptr_t fs  = c->writes ? (uintptr_t)c->ops->write : (uintptr_t)c->ops->read;
	pb_putc(b, '\n');
	pb_str(b, c->who);
	pb_named(b, " ", (unsigned long)c->tid);
	pb_str(b, "  ");
	pb_str(b, c->path);
	pb_putc(b, '\n');
	pb_way(b, 0, 0, vfs, "VFS");
	pb_named(b, "", (unsigned long)c->fd);
	pb_named(b, ", ", c->len);
	pb_putc(b, '\n');
	pb_way(b, 1, 0, fs, c->vfsp ? vfssw[c->vfsp->vfs_fstype].vsw_name : c->ops->name);
	pb_named(b, "byte ", c->pos);
	pb_putc(b, '\n');
	for (const struct bio_block *k = bio.block; k < bio.block + bio.blocks; k++) {
		if (k->call != c - bio.call) continue;
		pb_trip(b, k);
		if (b->len > PB_SIZE / 2) pb_send(b, q);
	}
	if (c->more) {
		pb_named(b, "  ... ", c->more);
		pb_str(b, " more\n");
	}
	pb_result(b, fs, 1, c->result);
	pb_result(b, vfs, 0, c->result);
	if (b->len > PB_SIZE / 2) pb_send(b, q);
}

/* As /proc/dispq: a look ends the record, and begins a new one when its text is complete. */
static int proc_bio_qopen(queue_t *q)
{
	struct procbuf *b = &mounts_pb;		/* as /proc/vfssw */
	unsigned shown = 0;
	bio.on = 0;
	pb_reset(b);
	pb_about(b,
	    "bio -- each read() and write() of a file since the last look, from\n"
	    "top to bottom and back.  A look ends the record and begins a new\n"
	    "one.  So look once, run a command, and look again.\n"
	    "First comes the program, its number and the file.  '=>' and '->':\n"
	    "a function of the kernel is called.  '<-' and '<=': it returns.\n"
	    "Beside it stands its layer, as in /proc/layers, and what it is\n"
	    "asked for or gives back.  '3, 1024': the program has the file open\n"
	    "as number 3, and has room for, or sends, 1024 bytes.  us: how many\n"
	    "microseconds the driver took.  When a block is in memory already,\n"
	    "no driver is called.\n"
	    "After 32 calls or 64 blocks the record is full, and nothing is\n"
	    "written down until the next look.");
	if (bio.since) {
		pb_named(b, "record of ", (unsigned long)(clock_up() - bio.since) / 1000000);
		pb_named(b, " ms, ", BUF_POOL_SIZE);
		pb_named(b, " buffers of ", BUF_BLOCK_SIZE);
		pb_str(b, " bytes\n");
		for (const struct bio_call *c = bio.call; c < bio.call + bio.calls; c++) {
			if (c->open) continue;		/* it has not returned yet */
			pb_call(b, c, q);
			shown++;
		}
		if (!shown) pb_str(b, "\nno read() and no write() of a file\n");
		if (bio.calls == BIO_CALLS || bio.blocks == BIO_BLOCKS) pb_str(b, "\nfull\n");
	} else {
		pb_str(b, "no record yet.  This look has begun one.\n");
	}
	pb_flush_to_q(b, q);
	bio_begin();
	return 0;
}

/* ---- /proc/extents -- whose the blocks of the disks are (ADR-0059) --- */

static void pb_extent(struct procbuf *b, const struct vfs *v, uint64_t bn, uint64_t run, const char *kind)
{
	pb_pad_str(b, v->vfs_bdev->bd_name, 8);
	pb_column(b, bn, 9);
	pb_column(b, run + 1, 7);
	pb_str(b, "  ");
	pb_str(b, kind);
}

/* As with /proc/buf, nothing was noted while kappara worked.  The file systems are asked now, and they answer from
 * memory.  The text has a line for each file, so what is there goes up to the reader between the lines. */
static int proc_extents_qopen(queue_t *q)
{
	struct procbuf *b = &mounts_pb;		/* as /proc/vfssw */
	uint64_t bn, run;
	pb_reset(b);
	pb_about(b,
	    "extents -- which blocks of a disk are whose.  A disk is a row of\n"
	    "blocks of 4096 bytes, and an extent is a run of them side by side.\n"
	    "The first list has the disks that are mounted, and for each the\n"
	    "number and the name of its driver.\n"
	    "The second list has every block of each disk, in order.  COUNT: how\n"
	    "many there are side by side.  KIND: what they are for.  'file' are\n"
	    "those of files and directories.  The other words are those of the\n"
	    "file system.  '-': it does not use them.\n"
	    "The third list says which file or directory has them.  One that\n"
	    "has two lines lies in two pieces.\n"
	    "The fourth list has the inode of each file and directory: its\n"
	    "number, the block that has it, and how many bytes the file has.\n"
	    "cat /proc/buf shows which blocks are in memory too.");
	pb_str(b, "DISK       BLOCKS  DRIVER\n");
	for (const struct vfs *v = rootvfs; v; v = v->vfs_next) {
		const unsigned major = MAJOR(v->vfs_bdev->bd_dev);
		pb_pad_str(b, v->vfs_bdev->bd_name, 8);
		pb_column(b, v->vfs_bdev->bd_nblocks, 9);
		pb_str(b, "  ");
		pb_pad_dec(b, major, 0);
		pb_putc(b, ' ');
		pb_str(b, bdev_lookup(major)->name);
		pb_putc(b, '\n');
	}

	pb_str(b, "\nDISK        BLOCK  COUNT  KIND\n");
	for (struct vfs *v = rootvfs; v; v = v->vfs_next)
		for (bn = 0; bn < v->vfs_bdev->bd_nblocks; bn += run + 1) {
			const char *kind = v->vfs_op->vfs_area(v, bn, &run);
			pb_extent(b, v, bn, run, kind ? kind : "-");
			pb_putc(b, '\n');
			if (b->len > PB_SIZE / 2) pb_send(b, q);
		}

	pb_str(b, "\nDISK        BLOCK  COUNT  KIND\n");
	for (struct dentry *d = vfs_root(); d; d = vfs_next(d)) {
		struct inode *ino = d->d_inode;
		if (!ino || !ino->i_vfsp || !ino->i_fops->bmap) continue;
		for (uint64_t lbn = 0; ino->i_fops->bmap(ino, lbn, &bn, &run) == 0; lbn += run + 1) {
			pb_extent(b, ino->i_vfsp, bn, run, ino->i_type == INODE_DIR ? "directory " : "file ");
			pb_dentry_path(b, d);
			pb_putc(b, '\n');
			if (b->len > PB_SIZE / 2) pb_send(b, q);
		}
	}

	pb_str(b, "\nDISK     INODE  BLOCK    BYTES  FILE\n");
	for (struct dentry *d = vfs_root(); d; d = vfs_next(d)) {
		struct inode *ino = d->d_inode;
		struct vattr va;
		if (!ino || !ino->i_vfsp || !ino->i_fops->bmap) continue;	/* as above: it is on a disk */
		if (ino->i_fops->getattr(ino, &va) < 0) continue;
		struct vfs *v = ino->i_vfsp;
		pb_pad_str(b, v->vfs_bdev->bd_name, 8);
		pb_column(b, va.va_nodeid, 6);
		pb_column(b, v->vfs_op->vfs_itod(v, va.va_nodeid), 7);
		pb_column(b, va.va_size, 9);
		pb_str(b, "  ");
		pb_dentry_path(b, d);
		pb_putc(b, '\n');
		if (b->len > PB_SIZE / 2) pb_send(b, q);
	}
	pb_flush_to_q(b, q);
	return 0;
}

/* ---- Read-side put: the head queues data; we never see reverse traffic. */

static int proc_rq_putp(queue_t *q, mblk_t *mp)
{
	return putnext(q, mp);
}

/* Write side rejects: /proc is read-only. */
static int proc_wq_putp(queue_t *q, mblk_t *mp)
{
	(void)q;
	freemsg(mp);
	return -1;
}

static struct module_info proc_minfo = {
	.mi_idnum  = 300,
	.mi_idname = "proc",
	.mi_minpsz = 0,
	.mi_maxpsz = 4096,
	.mi_hiwat  = 16384,
	.mi_lowat  = 8192,
};

#define PROC_DRIVER(symbase, qopen_fn)					\
	static struct qinit symbase##_rinit = {				\
		.qi_putp  = proc_rq_putp,				\
		.qi_qopen = (qopen_fn),					\
		.qi_minfo = &proc_minfo,				\
	};								\
	static struct qinit symbase##_winit = {				\
		.qi_putp = proc_wq_putp, .qi_minfo = &proc_minfo,	\
	};								\
	static struct streamtab symbase##_streamtab = {			\
		.st_rdinit = &symbase##_rinit,				\
		.st_wrinit = &symbase##_winit,				\
	}

PROC_DRIVER(ps,     proc_ps_qopen);
PROC_DRIVER(mem,    proc_mem_qopen);
PROC_DRIVER(slab,   proc_slab_qopen);
PROC_DRIVER(stream, proc_stream_qopen);
PROC_DRIVER(cpu,    proc_cpu_qopen);
PROC_DRIVER(dispq,  proc_dispq_qopen);
PROC_DRIVER(runq,   proc_runq_qopen);
PROC_DRIVER(intr,   proc_intr_qopen);
PROC_DRIVER(netif,  proc_netif_qopen);
PROC_DRIVER(procslip, proc_slip_qopen);
PROC_DRIVER(proctcp,  proc_tcp_qopen);
PROC_DRIVER(procacpi, proc_acpi_qopen);
PROC_DRIVER(procpci,  proc_pci_qopen);
PROC_DRIVER(procefi,  proc_efi_qopen);
PROC_DRIVER(procnvme,   proc_nvme_qopen);
PROC_DRIVER(procmounts, proc_mounts_qopen);
PROC_DRIVER(procvfssw, proc_vfssw_qopen);
PROC_DRIVER(proclayers, proc_layers_qopen);
PROC_DRIVER(procbuf, proc_buf_qopen);
PROC_DRIVER(procextents, proc_extents_qopen);
PROC_DRIVER(procbio, proc_bio_qopen);
PROC_DRIVER(procarp,    proc_arp_qopen);

/* ---- /proc/ftrace --------------------------------------------------- */

/*
 * Unlike the other /proc entries we don't go through procbuf -- a full
 * trace dump is many KB, and ftrace_dump_to_q already streams its own
 * 1 KB mblks + an M_HANGUP at the end.  Just hand the read queue
 * straight to the tracer.
 */
static int proc_ftrace_qopen(queue_t *q)
{
	ftrace_dump_to_q(q, 0);
	return 0;
}

/*
 * Write side: ASCII control messages.  Recognised verbs:
 *
 *   off    disable recording (ring is preserved -- next cat shows it)
 *   on     re-enable recording
 *   reset  drop all events, head/total counters back to zero
 *
 * Match is on the first few non-whitespace characters so a trailing
 * newline from `echo "off"` is fine.  Anything else is silently
 * dropped (no error -- this is a debug tool, keep the noise floor
 * low).
 */
static int ftrace_match(const char *buf, size_t n, const char *verb)
{
	size_t i = 0;
	while (i < n && (buf[i] == ' ' || buf[i] == '\t')) i++;
	size_t j = 0;
	while (verb[j] && i + j < n && buf[i + j] == verb[j]) j++;
	if (verb[j] != '\0') return 0;
	/* Verb matched; next byte (if any) must be a separator. */
	size_t k = i + j;
	if (k >= n) return 1;
	char c = buf[k];
	return c == '\0' || c == '\n' || c == '\r' || c == ' ' || c == '\t';
}

static int proc_ftrace_wq_putp(queue_t *q, mblk_t *mp)
{
	(void)q;
	if (mp && mp->b_datap && mp->b_datap->db_type == M_DATA) {
		const char *buf = (const char *)mp->b_rptr;
		size_t      n   = (size_t)(mp->b_wptr - mp->b_rptr);
		if      (ftrace_match(buf, n, "off"))   ftrace_disable();
		else if (ftrace_match(buf, n, "on"))    ftrace_enable();
		else if (ftrace_match(buf, n, "reset")) ftrace_reset();
	}
	freemsg(mp);
	return 0;
}

static struct qinit ftrace_rinit = {
	.qi_putp  = proc_rq_putp,
	.qi_qopen = proc_ftrace_qopen,
	.qi_minfo = &proc_minfo,
};
static struct qinit ftrace_winit = {
	.qi_putp  = proc_ftrace_wq_putp,
	.qi_minfo = &proc_minfo,
};
static struct streamtab ftrace_streamtab = {
	.st_rdinit = &ftrace_rinit,
	.st_wrinit = &ftrace_winit,
};

/* ---- /proc/tellme --------------------------------------------------- */

/*
 * What became of the questions that tellme was asked, since the start.  Only tellme knows
 * that, so it writes one word here for each question, as the shell writes "off" to
 * /proc/ftrace.  The kernel only counts.  The dashboard of the iPhone app reads this file
 * (ios/app/status.c), so the names before the colons are not to be changed lightly.
 *
 * Plain counters: only the first CPU runs kernel code (uts/os/proc/sched.c).
 */
enum { TOLD_MODEL, TOLD_LEARNED, TOLD_WITHOUT, TOLD_ALONE, TOLD_KINDS };
static const char *const told_word[TOLD_KINDS] = { "model", "learned", "without", "alone" };
static unsigned long told[TOLD_KINDS];

static struct procbuf tellme_pb;

static void told_row(const char *name, unsigned long n)
{
	pb_pad_str(&tellme_pb, name, 26);
	pb_pad_dec(&tellme_pb, n, 8);
	pb_putc(&tellme_pb, '\n');
}

static int proc_tellme_qopen(queue_t *q)
{
	pb_reset(&tellme_pb);
	pb_about(&tellme_pb,
	    "tellme -- what became of the questions that tellme was asked\n"
	    "since kappara started.  The language model answers every\n"
	    "question (ADR-0028).  'by the model, with texts' means that it\n"
	    "found pieces of kappara's texts that help, and answered from\n"
	    "them.  'by the model, learned' means that it said that none of\n"
	    "the pieces helps, and answered from what it learned when it\n"
	    "was trained.  'without a model' means that this kappara has\n"
	    "no language model, and tellme said so.  'model alone' counts\n"
	    "tellme -m, which is not among the questions above it.");

	told_row("questions:", told[TOLD_MODEL] + told[TOLD_LEARNED] + told[TOLD_WITHOUT]);
	told_row("by the model, with texts:", told[TOLD_MODEL]);
	told_row("by the model, learned:", told[TOLD_LEARNED]);
	told_row("without a model:", told[TOLD_WITHOUT]);
	pb_putc(&tellme_pb, '\n');
	told_row("model alone:", told[TOLD_ALONE]);

	pb_flush_to_q(&tellme_pb, q);
	return 0;
}

/* One word for one question.  Anything else is dropped without an error, as in /proc/ftrace. */
static int proc_tellme_wq_putp(queue_t *q, mblk_t *mp)
{
	(void)q;
	if (mp && mp->b_datap && mp->b_datap->db_type == M_DATA) {
		const char *buf = (const char *)mp->b_rptr;
		size_t      n   = (size_t)(mp->b_wptr - mp->b_rptr);
		for (int i = 0; i < TOLD_KINDS; i++)
			if (ftrace_match(buf, n, told_word[i])) {
				told[i]++;
				break;
			}
	}
	freemsg(mp);
	return 0;
}

static struct qinit tellme_rinit = {
	.qi_putp  = proc_rq_putp,
	.qi_qopen = proc_tellme_qopen,
	.qi_minfo = &proc_minfo,
};
static struct qinit tellme_winit = {
	.qi_putp  = proc_tellme_wq_putp,
	.qi_minfo = &proc_minfo,
};
static struct streamtab tellme_streamtab = {
	.st_rdinit = &tellme_rinit,
	.st_wrinit = &tellme_winit,
};

void proc_init(void)
{
	cdev_register(CDEV_MAJ_PROC_PS,     "proc-ps",     &ps_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_MEM,    "proc-mem",    &mem_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_SLAB,   "proc-slab",   &slab_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_STREAM, "proc-stream", &stream_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_FTRACE, "proc-ftrace", &ftrace_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_CPU,    "proc-cpu",    &cpu_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_DISPQ,  "proc-dispq",  &dispq_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_RUNQ,   "proc-runq",   &runq_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_INTR,   "proc-intr",   &intr_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_NETIF,  "proc-netif",  &netif_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_SLIP,   "proc-slip",   &procslip_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_TCP,    "proc-tcp",    &proctcp_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_ACPI,   "proc-acpi",   &procacpi_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_PCI,    "proc-pci",    &procpci_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_EFI,    "proc-efi",    &procefi_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_NVME,   "proc-nvme",   &procnvme_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_MOUNTS, "proc-mounts", &procmounts_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_VFSSW,  "proc-vfssw",  &procvfssw_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_LAYERS, "proc-layers", &proclayers_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_BUF,    "proc-buf",    &procbuf_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_EXTENTS, "proc-extents", &procextents_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_BIO,    "proc-bio",    &procbio_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_ARP,    "proc-arp",    &procarp_streamtab, CDEV_CLONE);
	cdev_register(CDEV_MAJ_PROC_TELLME, "proc-tellme", &tellme_streamtab, CDEV_CLONE);

	struct dentry *proc = vfs_mkdir(vfs_root(), "proc");
	vfs_mknod_chrdev(proc, "ps",        MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_PS));
	vfs_mknod_chrdev(proc, "meminfo",   MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_MEM));
	vfs_mknod_chrdev(proc, "slabinfo",  MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_SLAB));
	vfs_mknod_chrdev(proc, "streams",   MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_STREAM));
	vfs_mknod_chrdev(proc, "ftrace",    MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_FTRACE));
	vfs_mknod_chrdev(proc, "cpuload",   MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_CPU));
	vfs_mknod_chrdev(proc, "dispq",     MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_DISPQ));
	vfs_mknod_chrdev(proc, "runq",      MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_RUNQ));
	vfs_mknod_chrdev(proc, "intr",      MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_INTR));
	vfs_mknod_chrdev(proc, "netif",     MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_NETIF));
	vfs_mknod_chrdev(proc, "slip",      MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_SLIP));
	vfs_mknod_chrdev(proc, "tcp",       MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_TCP));
	vfs_mknod_chrdev(proc, "acpi",      MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_ACPI));
	vfs_mknod_chrdev(proc, "pci",       MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_PCI));
	vfs_mknod_chrdev(proc, "efi",       MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_EFI));
	vfs_mknod_chrdev(proc, "nvme",      MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_NVME));
	vfs_mknod_chrdev(proc, "mounts",    MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_MOUNTS));
	vfs_mknod_chrdev(proc, "vfssw",     MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_VFSSW));
	vfs_mknod_chrdev(proc, "layers",    MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_LAYERS));
	vfs_mknod_chrdev(proc, "buf",       MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_BUF));
	vfs_mknod_chrdev(proc, "extents",   MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_EXTENTS));
	vfs_mknod_chrdev(proc, "bio",       MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_BIO));
	vfs_mknod_chrdev(proc, "arp",       MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_ARP));
	vfs_mknod_chrdev(proc, "tellme",    MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_TELLME));
}
