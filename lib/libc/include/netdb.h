/*
 * netdb.h -- turning host names into IPv4 addresses.
 *
 * Addresses are host byte order, like every kappara network interface.
 * This is not the gethostbyname() API: that returns a static struct
 * built for address families kappara does not have.
 */
#ifndef KAPPARA_LIBC_NETDB_H
#define KAPPARA_LIBC_NETDB_H

#include <stdint.h>

/* Ask the DNS server for `name`'s A records.  Stores up to `max` and
 * returns how many, or -1 with *err pointing at a short reason. */
int dns_lookup(const char *name, uint32_t *ips, int max, const char **err);

/* Accept either "a.b.c.d" or a name to look up.  0, or -1 with *err. */
int host_to_ip(const char *s, uint32_t *ip, const char **err);

#endif
