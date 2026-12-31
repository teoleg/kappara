/*
 * ios/emu/dev/uart.c -- the serial port, a PL011: the keyboard and the terminal
 *
 * The other half is uts/aarch64/uart.c.
 */
#include <string.h>

#include "dev.h"

static struct { uint8_t buf[4096]; unsigned head, tail; } input;
void (*serial_output)(uint8_t c);

size_t serial_input(const uint8_t *p, size_t n)
{
	size_t took = 0;
	lock();
	while (took < n && input.tail - input.head < sizeof input.buf)
		input.buf[input.tail++ % sizeof input.buf] = p[took++];
	unlock();
	return took;
}

uint32_t uart_read(uint64_t at, unsigned size)
{
	(void)size;
	bool empty = input.head == input.tail;
	switch (at) {
	case 0x00: return empty ? 0 : input.buf[input.head++ % sizeof input.buf];
	case 0x18: return 0x80 | (empty ? 0x10 : 0);
	}
	return 0;
}

void uart_write(uint64_t at, uint32_t v)
{
	if (!at && serial_output) serial_output((uint8_t)v);
}

void uart_off(void) { memset(&input, 0, sizeof input); }
