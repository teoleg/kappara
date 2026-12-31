/*
 * ios/emu/dev/virtio_blk.c -- the disk: a file of the phone or the PC
 *
 * The other half is uts/virt/virtio_blk.c.
 */
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "dev.h"

static int disk = -1;	/* also -1 after disk_close */

#define DISK_FLUSH	(1UL << 9)	/* the feature: the driver says when the order matters */

/* What the disk got so far reaches it before what comes later, also when the phone stops.  That
 * takes milliseconds there, so the other devices do not wait for it.  With fsync alone the phone may
 * still take the writes in any order. */
static bool disk_flush(void)
{
	bool ok = false;
	unlock();
#ifdef F_BARRIERFSYNC
	ok = fcntl(disk, F_BARRIERFSYNC) == 0;
#endif
	ok = ok || fsync(disk) == 0;
	lock();
	return ok;
}

static bool disk_transfer(bool write, uint8_t *p, uint64_t len, uint64_t at)
{
	while (len) {
		ssize_t n = write ? pwrite(disk, p, len, (off_t)at) : pread(disk, p, len, (off_t)at);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) return false;
		p += n;
		at += (uint64_t)n;
		len -= (uint64_t)n;
	}
	return true;
}

static void disk_notify(struct virtio *d, unsigned which)
{
	struct queue *q = &d->q[which];
	int first;
	while ((first = next_request(q)) >= 0) {
		struct { uint32_t type, reserved; uint64_t sector; } head;
		struct desc e;
		uint8_t *status = NULL, *p;
		uint32_t written = 1;
		if (!get_desc(q, (unsigned)first, &e) || e.len < sizeof head
		 || !(p = dma(e.addr, e.len))) return;
		memcpy(&head, p, sizeof head);
		bool ok = head.type <= 1 || head.type == 4;
		uint64_t at = head.sector * 512;
		for (unsigned n = 0; e.flags & DESC_NEXT && n < 256; n++) {
			if (!get_desc(q, e.next, &e) || !(p = dma(e.addr, e.len))) return;
			if (!(e.flags & DESC_NEXT)) { status = p; break; }
			if (head.type <= 1) ok = ok && disk_transfer(head.type, p, e.len, at);
			if (head.type == 0) written += e.len;
			at += e.len;
		}
		/* A driver that does not take DISK_FLUSH counts on each write. */
		if (head.type == 4 || (ok && head.type == 1 && !(d->taken & DISK_FLUSH)))
			ok = disk_flush();
		if (status) *status = ok ? 0 : 1;
		request_done(d, q, (unsigned)first, written);
	}
}

int disk_open(const char *path)
{
	struct stat st;
	disk = open(path, O_RDWR);
	if (disk < 0 || fstat(disk, &st) < 0) return -1;
	struct virtio *d = &slots[31];
	uint64_t sectors = (uint64_t)st.st_size / 512;
	d->id       = 2;
	d->features = 1UL << 32 | DISK_FLUSH;	/* bit 32: VERSION_1 */
	d->notify   = disk_notify;
	memcpy(d->config, &sectors, 8);
	return 0;
}

void disk_close(void)
{
	if (disk >= 0) close(disk);
	disk = -1;
}
