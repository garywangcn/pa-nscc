#include "test.h"
#include "sim.h"

static int order[8];
static int n_order;
static void rec(void *ctx, void *arg, simtime_t now)
{
	(void)ctx; (void)now;
	order[n_order++] = (int)(long)arg;
}

TEST(test_engine_orders_by_time)
{
	struct sim *s = sim_new();
	n_order = 0;
	sim_at(s, 300, rec, NULL, (void *)3L);
	sim_at(s, 100, rec, NULL, (void *)1L);
	sim_at(s, 200, rec, NULL, (void *)2L);
	sim_run(s, 0);
	CHECK(n_order == 3);
	CHECK(order[0] == 1 && order[1] == 2 && order[2] == 3);
	CHECK(sim_now(s) == 300);
	sim_free(s);
}

TEST(test_engine_fifo_ties)
{
	struct sim *s = sim_new();
	n_order = 0;
	sim_at(s, 50, rec, NULL, (void *)1L);
	sim_at(s, 50, rec, NULL, (void *)2L);
	sim_at(s, 50, rec, NULL, (void *)3L);
	sim_run(s, 0);
	CHECK(order[0] == 1 && order[1] == 2 && order[2] == 3);
	sim_free(s);
}

TEST(test_engine_run_until)
{
	struct sim *s = sim_new();
	n_order = 0;
	sim_at(s, 10, rec, NULL, (void *)1L);
	sim_at(s, 1000, rec, NULL, (void *)2L);
	sim_run(s, 500);
	CHECK(n_order == 1);
	CHECK(sim_now(s) == 500);
	sim_run(s, 0);
	CHECK(n_order == 2);
	sim_free(s);
}

TEST(test_rng_deterministic)
{
	struct rng a, b, c;
	rng_seed(&a, 42); rng_seed(&b, 42); rng_seed(&c, 43);
	int same_c = 1;
	for (int i = 0; i < 4; i++) {
		uint64_t x = rng_next(&a), y = rng_next(&b), z = rng_next(&c);
		CHECK(x == y);
		if (x != z) same_c = 0;
	}
	CHECK(!same_c);
}

TEST(test_rng_unif_range)
{
	struct rng r;
	rng_seed(&r, 1);
	double sum = 0;
	for (int i = 0; i < 10000; i++) {
		double u = rng_unif(&r);
		CHECK(u >= 0.0 && u < 1.0);
		sum += u;
	}
	CHECK_NEAR(sum / 10000, 0.5, 0.02);
}
