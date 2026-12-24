/*
 * include/kappara/core/printk.h -- kernel printf + panic
 *
 * Freestanding implementation lives in uts/os/core/printk.c; see the file
 * header there for the supported format directives.
 */
#ifndef KAPPARA_PRINTK_H
#define KAPPARA_PRINTK_H

#include <stdarg.h>

void kprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void vkprintf(const char *fmt, va_list ap);
void kpanic(const char *msg) __attribute__((noreturn));

#endif
