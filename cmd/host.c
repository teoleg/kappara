/*
 * cmd/host.c -- DNS A-record lookup.  Usage:  host <name>
 *
 * Prints every IPv4 address the DNS server returns.  The lookup itself
 * is dns_lookup() in libc (lib/libc/src/resolv.c), shared with ping and
 * tcpconnect.
 */

#include <netdb.h>
#include <stdint.h>
#include <stdio.h>

#define MAX_ADDRS	16

int main(int argc, char **argv)
{
	if (argc < 2) {
		puts("usage: host <name>");
		return 1;
	}
	uint32_t ips[MAX_ADDRS];
	const char *err;
	int n = dns_lookup(argv[1], ips, MAX_ADDRS, &err);
	if (n < 0) {
		printf("host: %s: %s\n", argv[1], err);
		return 1;
	}
	for (int i = 0; i < n; i++)
		printf("%u.%u.%u.%u\n",
		       (ips[i] >> 24) & 0xff, (ips[i] >> 16) & 0xff,
		       (ips[i] >>  8) & 0xff,  ips[i]        & 0xff);
	return 0;
}
