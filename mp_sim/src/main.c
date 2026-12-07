/* mp_sim CLI: mp_sim <config.toml> [--seed N] [--scheme S] [--out DIR] [--set key=value]... */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "run.h"

int main(int argc, char **argv)
{
	struct sim_cfg c;
	struct run_result r;
	char err[256];

	if (argc < 2) {
		fprintf(stderr, "usage: %s <config.toml> [--seed N] [--scheme S] [--out DIR] [--set k=v]...\n", argv[0]);
		return 2;
	}
	if (cfg_load(&c, argv[1], err, sizeof(err))) {
		fprintf(stderr, "%s\n", err);
		return 2;
	}
	for (int i = 2; i < argc; i++) {
		const char *k = NULL, *v = NULL;
		char kv[256];

		if (i + 1 >= argc) {
			fprintf(stderr, "missing value for %s\n", argv[i]);
			return 2;
		}
		if (!strcmp(argv[i], "--seed")) { k = "seed"; v = argv[++i]; }
		else if (!strcmp(argv[i], "--scheme")) { k = "scheme"; v = argv[++i]; }
		else if (!strcmp(argv[i], "--out")) { k = "out_dir"; v = argv[++i]; }
		else if (!strcmp(argv[i], "--set")) {
			char *eq;
			snprintf(kv, sizeof(kv), "%s", argv[++i]);
			eq = strchr(kv, '=');
			if (!eq) { fprintf(stderr, "--set needs key=value\n"); return 2; }
			*eq = 0; k = kv; v = eq + 1;
		} else {
			fprintf(stderr, "unknown option %s\n", argv[i]);
			return 2;
		}
		if (cfg_set(&c, k, v, err, sizeof(err))) {
			fprintf(stderr, "%s\n", err);
			return 2;
		}
	}
	if (mp_run(&c, &r))
		return 1;
	printf("%s seed=%llu pdcs=%d done=%d events=%llu drops=%llu out=%s\n", scheme_name(c.scheme),
	       (unsigned long long)c.seed, r.pdcs, r.pdcs_done, (unsigned long long)r.events,
	       (unsigned long long)r.drops, c.out_dir);
	return 0;
}
