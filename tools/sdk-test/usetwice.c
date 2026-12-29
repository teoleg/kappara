/*
 * tools/sdk-test/usetwice.c -- load a shared library of one's own and call it.
 *
 * Built with kappara-cc as hello.c is.  The library is looked for where FTP
 * puts files.
 */

#include <dlfcn.h>
#include <stdio.h>

int main(void)
{
	void *lib = dlopen("/home/libtwice.so", 0);
	if (!lib) {
		printf("usetwice: %s\n", dlerror());
		return 1;
	}

	int (*twice)(int) = (int (*)(int))dlsym(lib, "twice");
	int (*four_times)(int) = (int (*)(int))dlsym(lib, "four_times");
	if (!twice || !four_times) {
		printf("usetwice: %s\n", dlerror());
		return 1;
	}

	printf("twice 21 is %d\n", twice(21));
	printf("four times 21 is %d\n", four_times(21));
	return dlclose(lib);
}
