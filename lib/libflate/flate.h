/*
 * flate.h: deflate and its inverse (RFC 1951), and the CRC gzip and PNG
 * use (docs/userland.md, "Libraries"). Both return 0, or -1 with the
 * error string saying why.
 */

/* raw deflate from get, a byte a call (-1 at the end, never called for more than is needed), to wr, which returns n or fails */
int	inflate(void *w, int (*wr)(void*, void*, int), void *r, int (*get)(void*));

/* what rd reads (0 at the end, -1 for an error) deflated to wr; level 1 (quick) to 9 (small) */
int	deflate(void *w, int (*wr)(void*, void*, int), int level, void *r, int (*rd)(void*, void*, int));

u32	crc32(u32, void*, usize);	/* of what came before (0 at first), with this */
