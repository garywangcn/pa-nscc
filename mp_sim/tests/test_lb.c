#include "test.h"
#include "lb.h"

static bool all_ok(void *a, uint16_t ev) { (void)a; (void)ev; return true; }
static bool even_ok(void *a, uint16_t ev) { (void)a; return ev % 2 == 0; }

static void mkpool(struct evpool *p, int n)
{
	uint16_t evs[256];
	struct rng r;
	for (int i = 0; i < n; i++) evs[i] = (uint16_t)i;
	rng_seed(&r, 9);
	evpool_init(p, evs, (uint16_t)n, &r);
}

TEST(test_obl_cycles_all_once)
{
	struct evpool p; int seen[16] = { 0 };
	mkpool(&p, 16);
	for (int i = 0; i < 16; i++) seen[evpool_next_oblivious(&p, all_ok, NULL)]++;
	for (int i = 0; i < 16; i++) CHECK(seen[i] == 1);
}

TEST(test_reps_recycles_unmarked)
{
	struct evpool p;
	mkpool(&p, 16);
	evpool_feedback(&p, 5, false, 0, 1000);
	evpool_feedback(&p, 9, false, 0, 1000);
	CHECK(evpool_next_reps(&p, 0, all_ok, NULL) == 5);
	CHECK(evpool_next_reps(&p, 0, all_ok, NULL) == 9);
}

TEST(test_reps_skips_marked_one_rtt)
{
	struct evpool p;
	mkpool(&p, 16);
	evpool_feedback(&p, 3, true, 0, 1000);
	for (int i = 0; i < 32; i++) CHECK(evpool_next_reps(&p, 500, all_ok, NULL) != 3);
	int got = 0;
	for (int i = 0; i < 16; i++) got |= evpool_next_reps(&p, 1500, all_ok, NULL) == 3;
	CHECK(got);
}

TEST(test_reps_saturation_stops_skipping)
{
	struct evpool p;
	mkpool(&p, 16);
	for (int ev = 0; ev < 8; ev++) evpool_feedback(&p, (uint16_t)ev, true, 0, 1000);
	CHECK_NEAR(evpool_marked_frac(&p, 10), 0.5, 1e-9);
	int marked_used = 0;
	for (int i = 0; i < 16; i++) marked_used += evpool_next_reps(&p, 10, all_ok, NULL) < 8;
	CHECK(marked_used > 0);		/* >= 50% marked: skipping stops (UE 1.1 3.6.16.4) */
}

TEST(test_pool_respects_ok_filter)
{
	struct evpool p;
	mkpool(&p, 16);
	for (int i = 0; i < 20; i++) {
		CHECK(evpool_next_oblivious(&p, even_ok, NULL) % 2 == 0);
		CHECK(evpool_next_reps(&p, 0, even_ok, NULL) % 2 == 0);
	}
}

TEST(test_evpool_retire_skips_until_expiry)
{
	struct evpool p;
	mkpool(&p, 16);
	evpool_retire(&p, 3, 1000000);
	evpool_feedback(&p, 3, false, 0, 1000);		/* recycling must not revive it */
	for (int ev = 4; ev < 12; ev++) evpool_feedback(&p, (uint16_t)ev, true, 0, 1000);
	/* 50% marked: saturation stops ECN skipping, but not retirement */
	for (int i = 0; i < 64; i++) CHECK(evpool_next_reps(&p, 10, all_ok, NULL) != 3);
	int got = 0;
	for (int i = 0; i < 32; i++) got |= evpool_next_reps(&p, 1000001, all_ok, NULL) == 3;
	CHECK(got);
}

TEST(test_retired_evs_never_chosen_by_fallback)
{
	struct evpool p;
	mkpool(&p, 16);
	for (int ev = 0; ev < 16; ev += 2) evpool_retire(&p, (uint16_t)ev, 1000000);	/* all even EVs */
	for (int i = 0; i < 32; i++) CHECK(evpool_next_reps(&p, 10, even_ok, NULL) < 0);
}

TEST(test_marked_frac_excludes_retired)
{
	struct evpool p;
	mkpool(&p, 16);
	for (int ev = 0; ev < 8; ev++) evpool_retire(&p, (uint16_t)ev, 1000000);
	for (int ev = 8; ev < 12; ev++) evpool_feedback(&p, (uint16_t)ev, true, 0, 1000);
	/* 4 of the 8 usable EVs are marked: saturated, although only 4/16 overall */
	CHECK_NEAR(evpool_marked_frac(&p, 10), 0.5, 1e-9);
	/* a retired EV that is also marked counts in neither term */
	evpool_feedback(&p, 0, true, 0, 1000);
	CHECK_NEAR(evpool_marked_frac(&p, 10), 0.5, 1e-9);
}
