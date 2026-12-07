/* NSCC unit tests; expected values hand-computed from UE 1.1 Table 3-97
 * for 200 Gb/s (25e9 B/s), base RTT 6 us, MTU 4200, trimming on:
 * BDP=150000, scaling_a=1, target=4.5us, scaling_b=0.375,
 * alpha=4*1*0.375*4200/4.5e-6=1.4e9, fi=21000, fi_scale=0.25, eta=630. */
#include "test.h"
#include "nscc.h"

#define US 1e-6
static struct nscc mk(void)
{
	struct nscc_params p;
	struct nscc n;
	nscc_params_default(&p, 25e9, 6 * US, 4200, true);
	nscc_init(&n, &p, 0);
	return n;
}

TEST(test_nscc_defaults)
{
	struct nscc n = mk();
	CHECK_NEAR(n.p.bdp, 150000, 1e-6);
	CHECK_NEAR(n.max_wnd, 225000, 1e-6);
	CHECK_NEAR(n.cwnd, 225000, 1e-6);
	CHECK_NEAR(n.p.fi, 21000, 1e-6);
	CHECK_NEAR(n.p.fi_scale, 0.25, 1e-12);
	CHECK_NEAR(n.p.eta, 630, 1e-6);
	CHECK_NEAR(n.p.target_qdelay, 4.5 * US, 1e-15);
	CHECK_NEAR(n.p.alpha, 1.4e9, 1);
	CHECK_NEAR(n.p.adjust_bytes_threshold, 8 * 4200, 1e-9);
}

TEST(test_nscc_prop_increase_no_mark)
{
	struct nscc n = mk();
	n.cwnd = 100000;
	nscc_on_ack(&n, 4200, false, 7 * US, 0);	/* delay 1 us < target */
	CHECK_NEAR(n.inc_bytes, 1.4e9 * 4200 * 3.5 * US, 1e-3);
	CHECK_NEAR(n.cwnd, 100000, 1e-9);		/* not yet fulfilled */
}

TEST(test_nscc_fair_increase_high_delay)
{
	struct nscc n = mk();
	n.cwnd = 100000;
	nscc_on_ack(&n, 4200, false, 11 * US, 0);	/* delay 5 us >= target */
	CHECK_NEAR(n.inc_bytes, 21000.0 * 4200, 1e-3);
}

TEST(test_nscc_mark_low_delay_no_change)
{
	struct nscc n = mk();
	n.cwnd = 100000;
	nscc_on_ack(&n, 4200, true, 7 * US, 0);
	CHECK_NEAR(n.inc_bytes, 0, 1e-9);
	CHECK_NEAR(n.cwnd, 100000, 1e-9);
}

TEST(test_nscc_md_factor_floor)
{
	struct nscc n = mk();
	n.cwnd = 100000;
	nscc_on_ack(&n, 4200, true, 6 * US + 0.5, 10 * US);	/* avg delay ~0.0625 s */
	/* factor floored at 0.5, then fulfill_adjustment adds eta (period elapsed) */
	CHECK_NEAR(n.cwnd, 50000 + 630, 1e-6);
}

TEST(test_nscc_md_once_per_base_rtt)
{
	struct nscc n = mk();
	n.cwnd = 100000;
	nscc_on_ack(&n, 4200, true, 6 * US + 0.5, 10 * US);
	nscc_on_ack(&n, 4200, true, 6 * US + 0.5, 12 * US);	/* < base_rtt later: no MD */
	CHECK_NEAR(n.cwnd, 50630, 1e-6);
	nscc_on_ack(&n, 4200, true, 6 * US + 0.5, 17 * US);
	CHECK_NEAR(n.cwnd, 50630 * 0.5 + 630, 1e-6);
}

TEST(test_nscc_quick_adapt_sets_achieved)
{
	struct nscc n = mk();
	nscc_on_send(&n, 3 * 4200);
	nscc_on_ack(&n, 4200, false, 6 * US, 0);	/* arms qa_endtime = 10.5 us */
	nscc_on_ack(&n, 4200, false, 6 * US, 5 * US);	/* achieved = 4200 */
	nscc_on_nack(&n, 4200, true, 6 * US, 11 * US);
	CHECK_NEAR(n.cwnd, 4200, 1e-9);
}

TEST(test_nscc_inc_scale_halves_increase)
{
	struct nscc n = mk();
	n.cwnd = 100000;
	n.inc_scale = 0.5;
	nscc_on_ack(&n, 4200, false, 11 * US, 0);
	CHECK_NEAR(n.inc_bytes, 0.5 * 21000.0 * 4200, 1e-3);
}

TEST(test_nscc_fulfill_applies_increase)
{
	struct nscc n = mk();
	n.cwnd = 100000;
	for (int i = 0; i < 9; i++)	/* received > 8*MTU triggers fulfill */
		nscc_on_ack(&n, 4200, false, 11 * US, 0);
	CHECK(n.cwnd > 100000);
	CHECK_NEAR(n.inc_bytes, 0, 1e-9);
}

TEST(test_nscc_inflight_bookkeeping)
{
	struct nscc n = mk();
	n.cwnd = 8400;
	nscc_on_send(&n, 3 * 4200);
	CHECK_NEAR(n.inflight, 12600, 1e-9);
	CHECK(!nscc_can_send(&n));
	nscc_on_ack(&n, 4200, false, 7 * US, 0);
	nscc_on_inferred_loss(&n, 4200);		/* also cuts cwnd by one packet */
	CHECK_NEAR(n.inflight, 4200, 1e-9);
	CHECK_NEAR(n.cwnd, 4200, 1e-9);
	CHECK(!nscc_can_send(&n));
	nscc_on_ack(&n, 4200, false, 7 * US, 0);
	CHECK_NEAR(n.inflight, 0, 1e-9);
	CHECK(nscc_can_send(&n));
}
