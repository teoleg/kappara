/*
 * uts/os/core/kmem.c -- slab-flavoured kernel heap
 * ===========================================
 *
 * What this file is
 * -----------------
 * The kernel's general-purpose object allocator, on top of pmm.  Two
 * APIs:
 *   - kmem_cache_*  for objects of one kind (STREAMS and TCP have a
 *                   cache for each of theirs, ADR-0024)
 *   - kmalloc/kfree generic, backed by power-of-two size caches
 *                   (16, 32, 64, 128, 256, 512, 1024, 2048 bytes)
 *
 * The slab idea
 * -------------
 * A "slab" is one 4 KB page divided into N equal-sized objects.
 * Each cache keeps a list of slabs.  When the cache runs out of free
 * objects, pmm_alloc() hands us a new page and we format it as a
 * fresh slab.  Big wins:
 *
 *   * Allocation is just popping a freelist (O(1), no scanning: see
 *     "The list of slabs" below).
 *   * Objects within one slab are spatially clustered (better cache
 *     behaviour than a global pool).
 *   * No external fragmentation: a slab's space is either occupied
 *     or on its own freelist, never wasted between objects.
 *   * Free of an arbitrary pointer needs no size argument -- see
 *     the "header at the top of the page" trick below.
 *
 * Slab layout (one 4 KB page)
 * ---------------------------
 *
 *     +-----------------------+ <-- page-aligned, also = struct slab*
 *     | struct slab header    |    [40 bytes]
 *     |   magic  free_count   |
 *     |   next  prev  cache   |
 *     |   freelist            |
 *     +-----------------------+
 *     | obj 0 (obj_size bytes)| <-- when free, the first word of
 *     +-----------------------+     the obj is the next-free-obj
 *     | obj 1                 |     pointer (a Knuth freelist)
 *     +-----------------------+
 *     | ...                   |
 *     +-----------------------+
 *     | obj N-1               |
 *     +-----------------------+
 *     | padding (< obj_size)  |
 *     +-----------------------+ <-- page end (+0x1000)
 *
 * Given any pointer p that came from this allocator:
 *
 *     slab  = (struct slab *)((uintptr_t)p & ~(PAGE_SIZE - 1))
 *     cache = slab->cache
 *
 * That's how kfree(p) does its job with no size argument and no
 * external lookup tables.  The slab header carries a magic number
 * (SLAB_MAGIC) so kfree of a random pointer triggers a diagnostic
 * instead of corrupting the freelist.
 *
 * The list of slabs (ADR-0024)
 * ----------------------------
 * A cache keeps its slabs in order, as SunOS 5.4 did: the full ones, then
 * those with room, the wholly free ones last.
 *
 *     first                        room                      last
 *       |                           |                          |
 *       v                           v                          v
 *     [full] <-> [full] <-> [has room] <-> [has room] <-> [wholly free]
 *
 * An object comes from the slab at `room`, so no allocation looks at a
 * full slab.  When that slab is full too, `room` goes one further.  A free
 * moves a slab only when it changes its kind: one that was full goes in
 * front of `room`, one that is wholly free goes to the end.
 *
 * Objects are taken from the slabs that others already use, and so the
 * slabs at the end stay free.  Every 15 seconds the thread kmem_reap gives
 * pages back to pmm: from each cache as many as were wholly free all the
 * time since it looked last.  What a burst of traffic took comes back after
 * 15 to 30 seconds, and a cache that is in use keeps what it needs.
 *
 * kmalloc(size) routing
 * ---------------------
 * Walk the static size_caches[] table in ascending order, pick the
 * first cache whose obj_size >= size, and kmem_cache_alloc() it.
 * Returns NULL above 2048 bytes -- callers that need huge buffers
 * (none yet) should call pmm_alloc() for whole pages directly.
 *
 * Sample objs-per-slab counts (slab_header_size = 40 bytes,
 * available = 4056):
 *
 *     16 B objs  -> 253 per slab
 *     32 B       -> 126
 *     64 B       ->  63
 *    128 B       ->  31
 *    256 B       ->  15
 *    512 B       ->   7
 *   1024 B       ->   3
 *   2048 B       ->   1   (wasteful but still a valid cache)
 */

#include <stddef.h>
#include <stdint.h>

#include "kappara/core/kmem.h"
#include "kappara/core/pmm.h"
#include "kappara/core/printk.h"
#include "kappara/core/spinlock.h"
#include "kappara/core/string.h"
#include "kappara/proc/sched.h"

/* One lock for all caches: their lists, freelists and counts.  Interrupt
 * routines allocate and free too, so it turns interrupts off.  Only the
 * first CPU runs kernel code, so nobody waits for it.  pmm's lock may be
 * taken while it is held, never the other way round. */
static spinlock_t kmem_lock = SPINLOCK_INIT;

#define SLAB_MAGIC	0x5BAB10C0u
#define OBJ_ALIGN	8u
#define KMEM_REAP_TICKS	1500u	/* 15 s */

/*
 * One slab == one 4 KB page.  Header sits at the start of the page so that
 * given any object pointer we can recover the slab (and therefore the cache)
 * by masking to the page boundary.  kfree(p) needs no size argument.
 */
struct slab {
	uint32_t            magic;
	uint32_t            free_count;
	struct slab        *next;
	struct slab        *prev;
	struct kmem_cache  *cache;
	void               *freelist;
};

static size_t slab_header_size(void)
{
	return (sizeof(struct slab) + OBJ_ALIGN - 1) & ~(OBJ_ALIGN - 1);
}

static size_t objs_per_slab_for(size_t obj_size)
{
	size_t available = PAGE_SIZE - slab_header_size();
	return available / obj_size;
}

static struct slab *slab_of(void *p)
{
	return (struct slab *)((uintptr_t)p & ~PAGE_MASK);
}

/* The two ways in which the list changes.  With kmem_lock held.  Both keep
 * `room` at the first slab with room: a slab that leaves hands it to the
 * next one, and one that comes in front of it takes it over. */
static void slab_unlink(struct kmem_cache *c, struct slab *s)
{
	if (c->room == s)
		c->room = s->next;
	*(s->prev ? &s->prev->next : &c->first) = s->next;
	*(s->next ? &s->next->prev : &c->last)  = s->prev;
}

/* In front of `next`, or at the end when that is NULL. */
static void slab_link(struct kmem_cache *c, struct slab *s, struct slab *next)
{
	if (c->room == next)
		c->room = s;
	s->next = next;
	s->prev = next ? next->prev : c->last;
	*(s->prev ? &s->prev->next : &c->first) = s;
	*(next    ? &next->prev    : &c->last)  = s;
}

/* A new slab, wholly free.  Only when no other has room: it goes to the end,
 * and that is where `room` points then. */
static struct slab *grow_cache(struct kmem_cache *c)
{
	struct slab *s = pmm_alloc();
	if (!s)
		return NULL;

	s->magic      = SLAB_MAGIC;
	s->cache      = c;
	s->free_count = c->objs_per_slab;
	s->freelist   = NULL;

	uintptr_t obj_base = (uintptr_t)s + slab_header_size();
	for (size_t i = c->objs_per_slab; i-- > 0; ) {
		void *obj = (void *)(obj_base + i * c->obj_size);
		*(void **)obj = s->freelist;
		s->freelist = obj;
	}

	slab_link(c, s, NULL);
	c->nslabs++;
	c->nslabs_free++;
	c->total_objs += c->objs_per_slab;
	c->free_objs  += c->objs_per_slab;
	return s;
}

/* Every cache that kmem_cache_init has made: 18 today.  /proc/slabinfo
 * shows them all, and kmem_reap looks through them. */
#define KMEM_MAX_REGISTERED	32

static struct kmem_cache *kmem_registered[KMEM_MAX_REGISTERED];
static unsigned           kmem_n_registered;

static void kmem_register(struct kmem_cache *c)
{
	for (unsigned i = 0; i < kmem_n_registered; i++)
		if (kmem_registered[i] == c) return;
	if (kmem_n_registered < KMEM_MAX_REGISTERED)
		kmem_registered[kmem_n_registered++] = c;
	else
		kprintf("kmem: no room in /proc/slabinfo for %s\n", c->name);
}

void kmem_cache_init(struct kmem_cache *c, const char *name, size_t obj_size)
{
	if (obj_size < sizeof(void *))
		obj_size = sizeof(void *);
	obj_size = (obj_size + OBJ_ALIGN - 1) & ~(OBJ_ALIGN - 1);

	kmemset(c, 0, sizeof(*c));
	c->name          = name;
	c->obj_size      = obj_size;
	c->objs_per_slab = objs_per_slab_for(obj_size);

	kmem_register(c);
}

unsigned kmem_num_caches(void)
{
	return kmem_n_registered;
}

const struct kmem_cache *kmem_get_cache(unsigned i)
{
	if (i >= kmem_n_registered) return NULL;
	return kmem_registered[i];
}

void *kmem_cache_alloc(struct kmem_cache *c)
{
	/* Held across the optional grow_cache.  grow_cache calls
	 * pmm_alloc which takes pmm_lock -- a different lock, so the
	 * nesting kmem -> pmm is consistent and deadlock-free. */
	unsigned long f = spin_lock_irq_save(&kmem_lock);
	struct slab *s = c->room ? c->room : grow_cache(c);
	if (!s) {
		spin_unlock_irq_restore(&kmem_lock, f);
		return NULL;
	}

	/* No slab with room comes before a wholly free one, so when this one
	 * is wholly free, it is the first of them and stays where it is. */
	if (s->free_count == c->objs_per_slab && --c->nslabs_free < c->nslabs_spare)
		c->nslabs_spare = c->nslabs_free;

	void *p = s->freelist;
	s->freelist = *(void **)p;
	if (--s->free_count == 0)
		c->room = s->next;
	c->free_objs--;
	spin_unlock_irq_restore(&kmem_lock, f);
	return p;
}

static void slab_free(struct slab *s, void *p)
{
	struct kmem_cache *c = s->cache;

	*(void **)p = s->freelist;
	s->freelist = p;
	c->free_objs++;
	if (++s->free_count == c->objs_per_slab) {	/* wholly free: to the end */
		c->nslabs_free++;
		slab_unlink(c, s);
		slab_link(c, s, NULL);
	} else if (s->free_count == 1) {		/* it was full */
		slab_unlink(c, s);
		slab_link(c, s, c->room);
	}
}

void kmem_cache_free(struct kmem_cache *c, void *p)
{
	if (!p)
		return;
	struct slab *s = slab_of(p);
	if (s->magic != SLAB_MAGIC || s->cache != c) {
		kprintf("kmem_cache_free(%s, %p): bad slab (magic=0x%x cache=%p)\n",
			c->name, p, s->magic, (void *)s->cache);
		return;
	}
	unsigned long f = spin_lock_irq_save(&kmem_lock);
	slab_free(s, p);
	spin_unlock_irq_restore(&kmem_lock, f);
}

void kfree(void *p)
{
	if (!p)
		return;
	struct slab *s = slab_of(p);
	if (s->magic != SLAB_MAGIC) {
		kprintf("kfree(%p): not a slab page (magic=0x%x)\n",
			p, s->magic);
		return;
	}
	unsigned long f = spin_lock_irq_save(&kmem_lock);
	slab_free(s, p);
	spin_unlock_irq_restore(&kmem_lock, f);
}

/* ---- Slabs that nobody needs go back to pmm ------------------------------ */

/*
 * The name is that of SunOS 5.4 and Solaris.  There it runs when the system
 * is low on memory; here the clock starts it (ADR-0024).
 *
 * Interrupts are off for one slab at a time.  One that comes in between may
 * take an object from a wholly free slab, so each time the last slab is
 * looked at anew.
 */
static void kmem_reap(void)
{
	for (unsigned i = 0; i < kmem_n_registered; i++) {
		struct kmem_cache *c = kmem_registered[i];
		unsigned long f = spin_lock_irq_save(&kmem_lock);
		size_t spare = c->nslabs_spare;

		while (spare-- > 0 && c->nslabs_free > 0) {
			struct slab *s = c->last;

			slab_unlink(c, s);
			c->nslabs--;
			c->nslabs_free--;
			c->total_objs -= c->objs_per_slab;
			c->free_objs  -= c->objs_per_slab;
			s->magic = 0;
			spin_unlock_irq_restore(&kmem_lock, f);
			pmm_free(s);
			f = spin_lock_irq_save(&kmem_lock);
		}
		c->nslabs_spare = c->nslabs_free;
		spin_unlock_irq_restore(&kmem_lock, f);
	}
}

static struct wait_queue reap_wq = WAIT_QUEUE_INIT;

static void kmem_reap_main(void *unused)
{
	(void)unused;
	for (;;) {
		kthread_sleep_on(&reap_wq);
		kmem_reap();
	}
}

void kmem_reap_start(void)
{
	kthread_create("kmem_reap", kmem_reap_main, NULL);
}

void kmem_tick(unsigned over)
{
	static unsigned ticks;

	if ((ticks += over) < KMEM_REAP_TICKS)
		return;
	ticks = 0;
	kthread_wake_all(&reap_wq);
}

/* ---- kmalloc: power-of-two size caches ----------------------------------- */

static struct {
	const char        *name;
	size_t             size;
	struct kmem_cache  cache;
} size_caches[] = {
	{ .name = "size-16",   .size = 16   },
	{ .name = "size-32",   .size = 32   },
	{ .name = "size-64",   .size = 64   },
	{ .name = "size-128",  .size = 128  },
	{ .name = "size-256",  .size = 256  },
	{ .name = "size-512",  .size = 512  },
	{ .name = "size-1024", .size = 1024 },
	{ .name = "size-2048", .size = 2048 },
};

#define N_SIZE_CACHES (sizeof(size_caches) / sizeof(size_caches[0]))

void kmem_init(void)
{
	for (size_t i = 0; i < N_SIZE_CACHES; i++)
		kmem_cache_init(&size_caches[i].cache,
				size_caches[i].name,
				size_caches[i].size);

	kprintf("kmem: %lu size caches, slab_header=%lu bytes\n",
		(unsigned long)N_SIZE_CACHES,
		(unsigned long)slab_header_size());
}

void *kmalloc(size_t size)
{
	if (size == 0)
		return NULL;
	for (size_t i = 0; i < N_SIZE_CACHES; i++) {
		if (size_caches[i].size >= size)
			return kmem_cache_alloc(&size_caches[i].cache);
	}
	kprintf("kmalloc(%lu): too large\n", (unsigned long)size);
	return NULL;
}
