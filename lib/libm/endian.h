/* endian.h: both of Torch's architectures are little-endian, as musl's math is told here */
#define __LITTLE_ENDIAN	1234
#define __BIG_ENDIAN	4321
#define __BYTE_ORDER	__LITTLE_ENDIAN
