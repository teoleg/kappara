/*
 * ios/emu/net.h -- the network behind kappara's card, see net.c
 */
#ifndef KAPPARA_EMU_NET_H
#define KAPPARA_EMU_NET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

int  net_start(void);				/* 0, or -1 */
void net_stop(void);
void net_send(const uint8_t *frame, size_t n);	/* from kappara; never waits */

/* To kappara; devices.c has it, and tools/test-net.c its own.  False: the packet is lost.  Called
 * from several threads. */
bool net_receive(const uint8_t *frame, size_t n);

#endif
