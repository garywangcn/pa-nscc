#include <stdio.h>
#include <string.h>
#include "test.h"
#include "config.h"
#include "run.h"

static struct sim_cfg small(enum scheme s)
{
	struct sim_cfg c;
	cfg_defaults(&c);
	c.tor_pairs = 2; c.spines = 2; c.hosts_per_pair = 2; c.scheme = s;
	c.duration = 3 * PS_PER_MS;
	c.sample_interval = 0;		/* no ports.csv */
	c.wl_kind = WL_PAIR; c.pair_src = 0; c.pair_dst = 2; c.flow_bytes = 8u << 20;
	snprintf(c.out_dir, sizeof(c.out_dir), "build/test_runs/x");
	return c;
}

static void add_link_fail(struct sim_cfg *c, simtime_t dh, simtime_t dt, simtime_t bgp)
{
	struct fail_ev *f = &c->fails[c->n_fail++];
	memset(f, 0, sizeof(*f));
	f->t = 10 * PS_PER_US; f->restore = SIMTIME_NEVER; f->kind = FAIL_HOST_LINK;
	f->host = 2; f->port = 1;
	f->detect_host = dh; f->detect_tor = dt; f->withdraw = 0; f->bgp = bgp;
	f->mode = FAILMODE_DROP;
}

TEST(test_fail_pdc_completes)
{
	/* PA-MAP (map, one window) is no longer evaluated and not maintained */
	enum scheme ss[] = { SCH_NSCC_OBL, SCH_NSCC_REPS, SCH_PA_NSCC, SCH_ROCELAG };
	for (unsigned i = 0; i < sizeof(ss) / sizeof(ss[0]); i++) {
		struct sim_cfg c = small(ss[i]);
		struct run_result r;
		add_link_fail(&c, PS_PER_US, 2 * PS_PER_US, 20 * PS_PER_US);
		CHECK(mp_run(&c, &r) == 0);
		if (r.pdcs_done != 1) printf("  scheme %s not done\n", scheme_name(ss[i]));
		CHECK(r.pdcs_done == 1);
	}
}

TEST(test_onesided_failure_runs)
{
	enum scheme ss[] = { SCH_NSCC_REPS, SCH_PA_NSCC };
	for (unsigned i = 0; i < 2; i++) {
		struct sim_cfg c = small(ss[i]);
		struct run_result r;
		/* neither the host nor the ToR ever detects the fault */
		add_link_fail(&c, SIMTIME_NEVER, SIMTIME_NEVER, 0);
		CHECK(mp_run(&c, &r) == 0);
		CHECK(r.pdcs_done == 1);
	}
}

TEST(test_incast_runs)
{
	struct sim_cfg c = small(SCH_PA_NSCC);
	struct run_result r;
	c.tor_pairs = 3; c.hosts_per_pair = 4;
	c.wl_kind = WL_INCAST; c.incast_senders = 4; c.incast_dst = 0;
	c.burst_bytes = 1u << 20; c.burst_start = 20 * PS_PER_US; c.bg_flow = true;
	c.flow_bytes = 64u << 20;
	CHECK(mp_run(&c, &r) == 0);
	CHECK(r.pdcs >= 5);
	CHECK(r.bursts_done == 4);
}

TEST(test_cli_writes_csv)
{
	struct sim_cfg c = small(SCH_NSCC_REPS);
	struct run_result r;
	c.sample_interval = 10 * PS_PER_US;
	CHECK(mp_run(&c, &r) == 0);
	FILE *f = fopen("build/test_runs/x/summary.csv", "r");
	CHECK(f != NULL);
	char line[512]; int n = 0;
	while (fgets(line, sizeof(line), f)) n++;
	fclose(f);
	CHECK(n == 2);			/* header + one PDC */
	f = fopen("build/test_runs/x/ports.csv", "r");
	CHECK(f != NULL);
	fclose(f);
	f = fopen("build/test_runs/x/meta.csv", "r");
	CHECK(f != NULL);
	fclose(f);
}

/* Baseline behavior: an undetected tx black hole on port 1 loses every
 * packet whose EV maps to tx port 1; REPS keeps reusing those EVs after one
 * RTT, so the PDC progresses slowly (it does not complete in 3 ms). */
TEST(test_tx_blackhole_drops)
{
	struct sim_cfg c = small(SCH_NSCC_REPS);
	struct run_result r;
	struct fail_ev *f = &c.fails[c.n_fail++];
	memset(f, 0, sizeof(*f));
	f->t = 10 * PS_PER_US; f->restore = SIMTIME_NEVER; f->kind = FAIL_HOST_TX;
	f->host = 0; f->port = 1;
	CHECK(mp_run(&c, &r) == 0);
	CHECK(r.drops > 0);
	CHECK(r.pdcs == 1);
}
