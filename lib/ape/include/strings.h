/* strings.h: comparing without case, ASCII's */
#ifndef _APE_STRINGS_H
#define _APE_STRINGS_H

#include <stddef.h>

int	strcasecmp(const char*, const char*);
int	strncasecmp(const char*, const char*, size_t);

#endif
