#include "ccc.h"

bool ccc_port_aware(enum scheme s)
{
	return s == SCH_PA_MAP || s == SCH_PA_NSCC || s == SCH_ORACLE;
}

struct ccc *(*ccc_test_factory)(const struct ccc_env *env);

struct ccc *ccc_new(enum scheme s, const struct ccc_env *env)
{
	if (ccc_test_factory)
		return ccc_test_factory(env);
	return ccc_port_aware(s) ? ccc_pa_new(s, env) : ccc_base_new(s, env);
}
