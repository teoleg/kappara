#ifndef KAPPARA_FDT_H
#define KAPPARA_FDT_H

#include <stdint.h>

/* The first address after the memory of this machine. */
uintptr_t fdt_ram_end(void);

/* The address of the first device whose name begins with `node`; 0 when there is none, and under
 * UEFI.  Only while the kernel starts: the tree lies in memory that is used again. */
uintptr_t fdt_reg(const char *node);

#endif
