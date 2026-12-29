/*
 * varargs.c -- printf, fprintf, sprintf and snprintf
 *
 * The Makefile compiles this file twice, with whole numbers only and with
 * floating point, and <stdio.h> names the functions accordingly: printf, or
 * __printf_fp.  The second ones save the registers in which a double comes.
 */

#include <stdio.h>
#include <stdarg.h>

int printf(const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vprintf(fmt, ap);
	va_end(ap);
	return n;
}

int fprintf(FILE *f, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vfprintf(f, fmt, ap);
	va_end(ap);
	return n;
}

int snprintf(char *buf, size_t size, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(buf, size, fmt, ap);
	va_end(ap);
	return n;
}

int sprintf(char *buf, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	/* The caller answers for the size of buf. */
	n = vsnprintf(buf, (size_t)0x7fffffff, fmt, ap);
	va_end(ap);
	return n;
}
