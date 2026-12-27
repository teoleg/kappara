/*
 * include/kappara/io/modeldev.h -- the language model in memory, /dev/weights, and the
 * module `model` for asking a machine that computes it
 *
 * See uts/os/io/modeldev.c, ADR-0005 and ADR-0019.
 */
#ifndef KAPPARA_MODELDEV_H
#define KAPPARA_MODELDEV_H

#include <stdint.h>

#define MODEL_BASE	0x60000000UL	/* where the kernel file puts it */
#define MODEL_VA	0x2000000000UL	/* where a program sees it */
#define MODEL_MAX	0x100000000UL	/* 4 GB: four entries of the L1 table */

/* Look for a model.  Returns where the memory that is for everyone ends. */
uintptr_t model_find(uintptr_t ram_end);
uint64_t  model_bytes(void);		/* 0: none */
void      model_init(void);		/* make /dev/weights */
int       model_attach(uint64_t size);	/* the machine has one: virtio_model.c */
void      model_module_init(void);	/* the module `model`, for I_PUSH and /dev/model */

#endif
