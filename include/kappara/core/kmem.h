/*
 * include/kappara/core/kmem.h -- slab allocator + kmalloc/kfree
 *
 * Two layers of API:
 *
 *   kmem_cache_init/alloc/free  for objects of one kind.  STREAMS and
 *                                TCP have a cache for each of theirs:
 *                                messages by size, queue pairs, stream
 *                                heads, connections (ADR-0024).
 *
 *   kmalloc / kfree             generic, backed by power-of-two size
 *                                caches.  Returns NULL above 2048
 *                                bytes; callers should not assume a
 *                                particular alignment beyond 8 bytes.
 *
 * Implementation and slab layout: see uts/os/core/kmem.c.
 */
#ifndef KAPPARA_KMEM_H
#define KAPPARA_KMEM_H

#include <stddef.h>

struct slab;

struct kmem_cache {
	const char  *name;
	size_t       obj_size;
	size_t       objs_per_slab;
	struct slab *first;		/* the slabs in order: the full ones, then those */
	struct slab *last;		/* with room, the wholly free ones last */
	struct slab *room;		/* the first with room, NULL when all are full */
	size_t       nslabs;
	size_t       nslabs_free;	/* how many of them are wholly free */
	size_t       nslabs_spare;	/* the fewest that were, since kmem_reap looked */
	size_t       total_objs;
	size_t       free_objs;
};

void  kmem_init(void);
/* The thread that gives back slabs which nobody needs: its start, after
 * sched_init, and its clock, which the first CPU calls when so many ticks are over. */
void  kmem_reap_start(void);
void  kmem_tick(unsigned over);

void  kmem_cache_init(struct kmem_cache *c, const char *name, size_t obj_size);
void *kmem_cache_alloc(struct kmem_cache *c);
void  kmem_cache_free(struct kmem_cache *c, void *p);

void *kmalloc(size_t size);
void  kfree(void *p);

/* Every cache that kmem_cache_init has made, in that order: kmalloc's
 * sizes first, then those of STREAMS and TCP.  /proc/slabinfo and
 * /proc/meminfo read them.  NULL once `i` runs past the last one. */
unsigned                   kmem_num_caches(void);
const struct kmem_cache   *kmem_get_cache(unsigned i);

#endif
