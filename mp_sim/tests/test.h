/* Minimal test harness: TEST(name) registers a test; CHECK fails it. */
#ifndef MP_TEST_H
#define MP_TEST_H
#include <stdio.h>
#include <math.h>

typedef void (*test_fn)(void);
void test_register(const char *name, test_fn fn);
extern int test_failed;

#define TEST(name)                                                      \
	static void name(void);                                         \
	__attribute__((constructor)) static void reg_##name(void)       \
	{ test_register(#name, name); }                                 \
	static void name(void)

#define CHECK(cond)                                                     \
	do {                                                            \
		if (!(cond)) {                                          \
			printf("  CHECK failed: %s (%s:%d)\n", #cond,   \
			       __FILE__, __LINE__);                     \
			test_failed = 1;                                \
			return;                                         \
		}                                                       \
	} while (0)

#define CHECK_NEAR(a, b, tol) CHECK(fabs((double)(a) - (double)(b)) <= (tol))
#endif
