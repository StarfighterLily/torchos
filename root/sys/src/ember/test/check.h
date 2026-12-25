// check.h: for ec's tests: CHECK(c) counts c's failure and says where; DONE says how it went.
int fails;
#define CHECK(c) (fails += !(c) ? (print("%s:%d: failed: %s\n", __FILE__, __LINE__, #c), 1) : 0)
#define DONE(name) print(fails ? "%s: %d failed\n" : "%s ok\n", name, fails)
