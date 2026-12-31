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

/* Let others connect to kappara's telnet and FTP, on this address of the host, with the ports 2323 and
 * 2121 (doors[] in net.c); 0 for no longer, which ends their connections.  Can be called at any time,
 * and holds until the next call, also for the next net_start().  0, or -1 when it is not possible. */
int  net_let_in(uint32_t ip);

/* To kappara; dev/virtio_net.c has it, and tools/test-net.c its own.  False: the packet is lost.  Called
 * from several threads. */
bool net_receive(const uint8_t *frame, size_t n);

#endif
