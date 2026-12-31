/*
 * ios/emu/dev/dev.h -- what the devices share
 *
 * Each file in here is the phone's half of a device.  The other half is kappara's driver of the same name,
 * in uts/virt/ (uart.c in uts/aarch64/).  Only registers, interrupts and memory cross from one to the other
 * (ADR-0042; the table is in docs/APP.md).
 */
#ifndef KAPPARA_EMU_DEV_H
#define KAPPARA_EMU_DEV_H

#include "../emu.h"

/* A device and its place among the addresses.  `at` counts from its own first register.  read() is called
 * with the lock held, and write() when `locks` says so: the serial port prints without it, because the
 * terminal may answer at once (serial_input). */
struct device {
	uint64_t base, size;
	uint32_t (*read)(uint64_t at, unsigned size);
	void     (*write)(uint64_t at, uint32_t v);
	bool     locks;
};

static inline void lock(void)   { pthread_mutex_lock(&machine.lock); }
static inline void unlock(void) { pthread_mutex_unlock(&machine.lock); }

/* gic.c, all with the lock held */
#define NO_IRQ		1023
uint32_t gicd_read(uint64_t at, unsigned size);
void     gicd_write(uint64_t at, uint32_t v);
uint32_t gicr_read(uint64_t at, unsigned size);
void     gicr_write(uint64_t at, uint32_t v);
unsigned irq_pending(struct cpu *s);		/* the interrupt to deliver now, or NO_IRQ */
void     set_level(unsigned intid, bool on);	/* a shared interrupt's line */
void     gic_off(void);

/* timer.c */
uint64_t host_ticks(void);			/* 16 ns each */
void     timer_start(void);
void     timer_stop(void);			/* after the CPUs have stopped */

static inline bool timer_rings(uint64_t ctl, uint64_t cval, uint64_t now)
{
	return (ctl & 3) == 1 && now >= cval;
}

/* psci.c */
void     stop_locked(void);

/* uart.c */
uint32_t uart_read(uint64_t at, unsigned size);
void     uart_write(uint64_t at, uint32_t v);
void     uart_off(void);

/* pl031.c */
uint32_t pl031_read(uint64_t at, unsigned size);
void     pl031_write(uint64_t at, uint32_t v);

/* virtio_mmio.c: 32 places for virtio devices, and what those have in common. */
struct queue {
	uint32_t num, ready;
	uint64_t desc, avail, used;
	uint16_t seen;			/* requests taken from `avail` so far */
};

struct virtio {
	uint32_t     id;		/* 0: nothing here */
	uint32_t     status, dev_sel, drv_sel, qsel, interrupt;
	uint64_t     features, taken;	/* offered, and what the driver took */
	uint8_t      config[16];
	struct queue q[2];
	void       (*notify)(struct virtio *d, unsigned q);
	unsigned     intid;
};
extern struct virtio slots[PLAT_VIRTIO_MMIO_MAX];	/* 28 network card, 29 console, 30 model, 31 disk */

struct desc { uint64_t addr; uint32_t len; uint16_t flags, next; };
#define DESC_NEXT	1
#define DESC_WRITE	2

uint32_t virtio_read(uint64_t at, unsigned size);
void     virtio_write(uint64_t at, uint32_t v);
void     virtio_start(void);
void     virtio_off(void);
uint8_t *dma(uint64_t pa, uint64_t len);	/* bytes in RAM, or NULL if they are not all there */
int      next_request(struct queue *q);		/* its first descriptor, or -1 */
bool     get_desc(struct queue *q, unsigned i, struct desc *d);
void     request_done(struct virtio *d, struct queue *q, unsigned first, uint32_t len);

/* The virtio devices, each in the file virtio_NAME.c. */
void     disk_close(void);
void     net_card(void);
void     monitor_start(void);
void     model_start(void);
void     model_stop(void);
extern pthread_cond_t answered, model_work;	/* psci.c wakes who waits for them */

#endif
