#include <string.h>
#include <stdlib.h>
#include "test.h"

#define MAX_TESTS 512
static struct { const char *name; test_fn fn; } tests[MAX_TESTS];
static int n_tests;
int test_failed;

void test_register(const char *name, test_fn fn)
{
	if (n_tests < MAX_TESTS) {
		tests[n_tests].name = name;
		tests[n_tests].fn = fn;
		n_tests++;
	}
}

int main(int argc, char **argv)
{
	int pass = 0, run = 0;

	for (int i = 0; i < n_tests; i++) {
		if (argc > 1 && !strstr(tests[i].name, argv[1]))
			continue;
		test_failed = 0;
		run++;
		tests[i].fn();
		if (test_failed)
			printf("FAIL %s\n", tests[i].name);
		else
			pass++;
	}
	printf("%s %d/%d\n", pass == run ? "PASS" : "FAILED", pass, run);
	return pass == run ? 0 : 1;
}
