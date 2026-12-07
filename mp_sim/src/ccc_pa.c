/* Placeholder until Task 8: port-aware schemes fall back to NSCC-REPS. */
#include <stdlib.h>
#include "ccc.h"

struct ccc *ccc_pa_new(enum scheme s, const struct ccc_env *env)
{
	(void)s;
	return ccc_base_new(SCH_NSCC_REPS, env);
}

void *pa_dst_state_new(int ev_space) { (void)ev_space; return calloc(1, 1); }
void pa_dst_state_free(void *st) { free(st); }
