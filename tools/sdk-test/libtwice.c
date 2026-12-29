/*
 * tools/sdk-test/libtwice.c -- a shared library made outside the tree.
 *
 *   kappara-cc -shared libtwice.c -o libtwice.so
 *
 * usetwice.c loads it.  docs/DEVELOP.md shows both, and smoke-sdk runs them.
 */

int twice(int x)
{
	return 2 * x;
}

int four_times(int x)
{
	return twice(twice(x));
}
