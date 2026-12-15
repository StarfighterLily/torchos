/* assert.h: a failed assertion says where on standard error and aborts */
#undef assert
#ifdef NDEBUG
#define assert(e)	((void)0)
#else
_Noreturn void	_apeassert(const char*, const char*, int);
#define assert(e)	((e) ? (void)0 : _apeassert(#e, __FILE__, __LINE__))
#endif

#ifndef static_assert
#define static_assert	_Static_assert
#endif
