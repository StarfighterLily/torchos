#include <u.h>
#include <libc.h>

/*
 * qsort: a heapsort, so no input makes it slow and it needs no memory
 * of its own. Not stable; a caller that needs ties kept in order breaks
 * them in its comparison.
 */

static void
swap(char *a, char *b, usize n)
{
	char t;

	while(n-- > 0){
		t = *a;
		*a++ = *b;
		*b++ = t;
	}
}

static void
sift(char *base, usize root, usize n, usize size, int (*cmp)(const void*, const void*))
{
	usize child;

	for(; (child = 2*root + 1) < n; root = child){
		if(child + 1 < n && cmp(base + child*size, base + (child+1)*size) < 0)
			child++;
		if(cmp(base + root*size, base + child*size) >= 0)
			return;
		swap(base + root*size, base + child*size, size);
	}
}

void
qsort(void *va, usize n, usize size, int (*cmp)(const void*, const void*))
{
	char *base;
	usize i;

	base = va;
	if(n < 2)
		return;
	for(i = n/2; i-- > 0;)
		sift(base, i, n, size, cmp);
	for(i = n - 1; i > 0; i--){
		swap(base, base + i*size, size);
		sift(base, 0, i, size, cmp);
	}
}
