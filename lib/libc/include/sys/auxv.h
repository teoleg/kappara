/*
 * <sys/auxv.h> -- the auxiliary vector the kernel leaves after envp
 *
 * main(argc, argv, envp) is all a program needs to reach it.
 */
#ifndef _SYS_AUXV_H
#define _SYS_AUXV_H

#define AT_NULL		0
#define AT_HWCAP	16
#define AT_HWCAP2	26

/* AT_HWCAP bits.  Same values as Linux; only features the kernel supports
 * for user programs are reported. */
#define HWCAP_FP	(1UL << 0)
#define HWCAP_ASIMD	(1UL << 1)
#define HWCAP_ASIMDDP	(1UL << 20)	/* SDOT / UDOT */
#define HWCAP_SVE	(1UL << 22)

/* AT_HWCAP2 bits */
#define HWCAP2_SVE2	(1UL << 1)
#define HWCAP2_SVEI8MM	(1UL << 9)	/* USDOT, USMMLA */

/* Value of entry `type`, or 0. */
static inline unsigned long getauxval_from(char **envp, unsigned long type)
{
	while (*envp) envp++;
	const unsigned long *a = (const unsigned long *)(envp + 1);
	for (; a[0] != AT_NULL; a += 2)
		if (a[0] == type) return a[1];
	return 0;
}

#endif /* _SYS_AUXV_H */
