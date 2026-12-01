/* libgfx's own: PNG in memory (png.c), which file.c reads and writes */
Image*	pngdecode(uchar*, long);
int	pngencode(Image*, int (*wr)(void*, void*, int), void*);
