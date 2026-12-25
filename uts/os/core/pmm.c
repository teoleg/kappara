/*
 * uts/os/core/pmm.c -- physical page allocator
 * =======================================
 *
 * What this file is
 * -----------------
 * The lowest layer of the memory manager: a free-list of 4 KB
 * physical pages.  Everyone who needs raw RAM (the slab allocator,
 * the scheduler for thread stacks, future page tables) ultimately
 * calls pmm_alloc() / pmm_free().
 *
 * The "next pointer inside the page" trick
 * ----------------------------------------
 * When a page is on the free list we have, by definition, no other
 * use for its contents.  So we steal its first 8 bytes to hold a
 * pointer to the next free page.  The free list is just a singly
 * linked stack:
 *
 *     freelist  --->  +---------+   +---------+   +---------+
 *                     | next    |-->| next    |-->| next=NUL|
 *                     | (rest   |   | (rest   |   | (rest   |
 *                     |  unused)|   |  unused)|   |  unused)|
 *                     +---------+   +---------+   +---------+
 *                     a 4 KB page   a 4 KB page   a 4 KB page
 *
 * No external bitmap, no per-page metadata, no fragmentation
 * concerns -- every page is interchangeable, and alloc/free are O(1)
 * pops/pushes.  The trade-off is that we can't ask "is this
 * particular page free?" without a linear scan, and we can't do
 * multi-page contiguous allocations.  That's fine for what we need
 * right now.
 *
 * Pages that were never used
 * --------------------------
 * pmm_init and pmm_add_range only note where a range of memory starts and
 * ends.  pmm_alloc takes from the free list first, and when that is
 * empty the next page of a range.  So a page is not touched before somebody
 * needs it.  That matters in a virtual machine: the host gives it a page of
 * real memory at the first write, and on a phone that memory is scarce.
 *
 * __kernel_end comes from the linker script, just past BSS and rounded up to a
 * page.  The caller (uts/os/main.c) picks the end: where the RAM ends,
 * or where the big model starts (uts/os/io/modeldev.c).
 *
 * Threading
 * ---------
 * pmm_lock guards everything here.
 */

#include <stddef.h>
#include <stdint.h>

#include "kappara/core/pmm.h"
#include "kappara/core/printk.h"
#include "kappara/core/spinlock.h"

uintptr_t        ram_bytes;
static uintptr_t freelist;
static size_t    free_count;		/* on the list and in fresh[] */

/* Memory that was never handed out. */
#define FRESH_MAX	4
static struct { uintptr_t next, end; } fresh[FRESH_MAX];
static unsigned  n_fresh;

/* Guards all of the above.  Without this, two CPUs racing in
 * pmm_alloc can both pop the same head and end up handing the SAME
 * physical page out as two different kernel stacks (or slab pages),
 * which then trample each other's contents.  See commit history for
 * the "/proc/ps text in saved callee-saved regs" panic. */
static spinlock_t pmm_lock = SPINLOCK_INIT;

static uintptr_t align_up(uintptr_t v, uintptr_t a) { return (v + a - 1) & ~(a - 1); }
static uintptr_t align_dn(uintptr_t v, uintptr_t a) { return v & ~(a - 1); }

static void zero_page(void *p)
{
	uint64_t *u = (uint64_t *)p;
	for (size_t i = 0; i < PAGE_SIZE / sizeof(*u); i++)
		u[i] = 0;
}

void pmm_free(void *p)
{
	if (!p) return;	/* defensive: never crash on free(NULL) */
	uintptr_t pa = (uintptr_t)p;
	unsigned long f = spin_lock_irq_save(&pmm_lock);
	*(uintptr_t *)pa = freelist;
	freelist = pa;
	free_count++;
	spin_unlock_irq_restore(&pmm_lock, f);
}

void *pmm_alloc(void)
{
	unsigned long f = spin_lock_irq_save(&pmm_lock);
	uintptr_t pa = freelist;
	if (pa) {
		freelist = *(uintptr_t *)pa;
	} else {
		unsigned i = 0;
		while (i < n_fresh && fresh[i].next == fresh[i].end) i++;
		if (i == n_fresh) {
			spin_unlock_irq_restore(&pmm_lock, f);
			return NULL;
		}
		pa = fresh[i].next;
		fresh[i].next += PAGE_SIZE;
	}
	free_count--;
	spin_unlock_irq_restore(&pmm_lock, f);
	zero_page((void *)pa);
	return (void *)pa;
}

void *pmm_alloc_run(size_t pages)
{
	uintptr_t pa = 0;
	unsigned long f = spin_lock_irq_save(&pmm_lock);
	for (unsigned i = 0; i < n_fresh && !pa; i++)
		if ((fresh[i].end - fresh[i].next) / PAGE_SIZE >= pages) {
			pa = fresh[i].next;
			fresh[i].next += pages * PAGE_SIZE;
			free_count -= pages;
		}
	spin_unlock_irq_restore(&pmm_lock, f);
	return (void *)pa;
}

size_t pmm_free_count(void) { return free_count; }

void pmm_add_range(uintptr_t start, uintptr_t end)
{
	start = align_up(start, PAGE_SIZE);
	end   = align_dn(end,   PAGE_SIZE);
	if (end <= start) return;

	unsigned long f = spin_lock_irq_save(&pmm_lock);
	int room = n_fresh < FRESH_MAX;
	if (room) {
		fresh[n_fresh].next  = start;
		fresh[n_fresh++].end = end;
		free_count += (end - start) / PAGE_SIZE;
	}
	spin_unlock_irq_restore(&pmm_lock, f);
	if (!room) {
		kprintf("pmm: too many ranges, one is left out\n");
		return;
	}

	kprintf("pmm: enrolled [0x%lx..0x%lx) (%lu MiB)\n",
		(unsigned long)start, (unsigned long)end,
		(unsigned long)((end - start) >> 20));
}

void pmm_init(uintptr_t start, uintptr_t end)
{
	pmm_add_range(start, end);
	kprintf("pmm: %lu pages free (%lu MiB) total\n",
		(unsigned long)free_count,
		(unsigned long)(free_count * PAGE_SIZE / (1024UL * 1024UL)));
}
