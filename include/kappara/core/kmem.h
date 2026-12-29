/*
 * include/kappara/core/kmem.h -- slab allocator + kmalloc/kfree
 *
 * Two layers of API:
 *
 *   kmem_cache_init/alloc/free  for fixed-size objects.  STREAMS will
 *                                define one cache per object kind
 *                                (mblk, dblk, queue_t, ...).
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
	struct slab *slabs;
	size_t       total_objs;
	size_t       free_objs;
};

void  kmem_init(void);

void  kmem_cache_init(struct kmem_cache *c, const char *name, size_t obj_size);
void *kmem_cache_alloc(struct kmem_cache *c);
void  kmem_cache_free(struct kmem_cache *c, void *p);

void *kmalloc(size_t size);
void  kfree(void *p);

/* Iteration for introspection -- /proc/slabinfo walks the static size-
 * caches via these.  Returns NULL once `i` runs past the last cache. */
unsigned                   kmem_num_size_caches(void);
const struct kmem_cache   *kmem_get_size_cache(unsigned i);

/* Wider iteration that includes any cache created via kmem_cache_init
 * (STREAMS mblk / dblk / queue caches today, plus the size buckets).
 * Same NULL termination shape. */
unsigned                   kmem_num_caches(void);
const struct kmem_cache   *kmem_get_cache(unsigned i);

/* Count of distinct slab pages (one PAGE_SIZE chunk each) that this
 * cache currently has pinned from PMM.  nslabs * PAGE_SIZE is the
 * memory committed to this cache; total_objs * obj_size is what's
 * carved out of it. */
unsigned                   kmem_cache_nslabs(const struct kmem_cache *c);

#endif
