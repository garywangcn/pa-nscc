#include "test.h"
#include "link.h"

static struct link mklink(void)
{
	struct link l = { 0 };
	l.ecn = true; l.ecn_mode = ECN_RED;
	l.ecn_min = 30000; l.ecn_max = 120000;
	l.trim_enabled = true; l.trim_thresh = 150000; l.buffer = 750000;
	return l;
}

TEST(test_ecn_thresholds)
{
	struct link l = mklink();
	struct rng r; rng_seed(&r, 5);
	for (int i = 0; i < 1000; i++) {
		CHECK(!link_ecn_mark(&l, 29999, &r));
		CHECK(link_ecn_mark(&l, 120001, &r));
	}
	int m = 0;
	for (int i = 0; i < 4000; i++)
		m += link_ecn_mark(&l, 75000, &r);
	CHECK(m > 1600 && m < 2400);	/* p = 0.5 at midpoint */
	l.ecn_mode = ECN_STEP; l.ecn_step = 75000;
	CHECK(!link_ecn_mark(&l, 74999, &r));
	CHECK(link_ecn_mark(&l, 75001, &r));
}

TEST(test_trim_above_bdp)
{
	struct link l = mklink();
	l.qbytes = 149000;
	CHECK(link_admit(&l, 4200) == ADM_TRIM);
	l.qbytes = 100000;
	CHECK(link_admit(&l, 4200) == ADM_OK);
}

TEST(test_drop_over_limit)
{
	struct link l = mklink();
	l.trim_enabled = false;
	l.qbytes = 748000;
	CHECK(link_admit(&l, 4200) == ADM_DROP);
	l.qbytes = 700000;
	CHECK(link_admit(&l, 4200) == ADM_OK);
}
