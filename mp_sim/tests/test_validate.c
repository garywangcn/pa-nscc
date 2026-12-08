/* NSCC validation: 8 senders -> 1 dual-homed receiver. Measured over
 * [1 ms, 5 ms] (NSCC converges to fairness over many RTTs and is not
 * instantaneously fair, UE 1.1 §3.6.13): Jain fairness, receiver
 * utilization, queue delay. */
#include <stdlib.h>
#include "test.h"
#include "config.h"
#include "topo.h"
#include "transport.h"

struct ccc *ref_ccc_new(const struct ccc_env *env);

struct vres { double jain, util, qdelay_ratio, wmin, wmax; };

static double jain8(const double *x)
{
	double sum = 0, sq = 0;
	for (int i = 0; i < 8; i++) { sum += x[i]; sq += x[i] * x[i]; }
	return sq > 0 ? sum * sum / (8 * sq) : 1;
}

struct sampler { struct topo *t; struct sim *s; double sum; int n; simtime_t until; };
static void sample(void *ctx, void *arg, simtime_t now)
{
	struct sampler *sp = ctx;
	(void)arg;
	sp->sum += (double)(topo_rxq_bytes(sp->t, 0, 0) + topo_rxq_bytes(sp->t, 0, 1)) / 2;
	sp->n++;
	if (now + PS_PER_US <= sp->until)
		sim_at(sp->s, now + PS_PER_US, sample, sp, NULL);
}

static struct vres run_incast(enum scheme s, bool use_ref)
{
	struct sim_cfg c;
	cfg_defaults(&c);
	c.tor_pairs = 3; c.spines = 4; c.hosts_per_pair = 4; c.scheme = s;
	struct sim *sm = sim_new();
	struct topo *t = topo_build(&c, sm);
	ccc_test_factory = use_ref ? ref_ccc_new : NULL;
	struct transport *tr = transport_new(&c, sm, t);
	struct pdc *p[8];
	uint64_t a[8];
	for (int i = 0; i < 8; i++)
		p[i] = pdc_open(tr, 4 + i, 0, 4ull << 30, (simtime_t)i * 100 * PS_PER_NS, NULL, NULL);
	sim_run(sm, 1000 * PS_PER_US);
	for (int i = 0; i < 8; i++) a[i] = pdc_rcvd_bytes(p[i]);
	struct sampler sp = { t, sm, 0, 0, 5000 * PS_PER_US };
	sim_at(sm, 1000 * PS_PER_US + 1, sample, &sp, NULL);
	double wmin = 1, wmax = 0;
	uint64_t prev[8];
	for (int i = 0; i < 8; i++) prev[i] = a[i];
	for (int w = 1; w <= 8; w++) {		/* 0.5 ms windows over [1, 5] ms */
		double x[8];
		sim_run(sm, (1000 + (simtime_t)w * 500) * PS_PER_US);
		for (int i = 0; i < 8; i++) {
			x[i] = (double)(pdc_rcvd_bytes(p[i]) - prev[i]);
			prev[i] = pdc_rcvd_bytes(p[i]);
		}
		double j = jain8(x);
		if (j < wmin) wmin = j;
		if (j > wmax) wmax = j;
	}
	double sum = 0, sq = 0;
	for (int i = 0; i < 8; i++) {
		double x = (double)(pdc_rcvd_bytes(p[i]) - a[i]);
		sum += x; sq += x * x;
	}
	struct vres r;
	r.jain = sum * sum / (8 * sq);
	r.util = sum * 8 / 4000e-6 / 400e9;
	double target = 0.75 * PS_TO_S(topo_base_rtt(t));
	r.qdelay_ratio = (sp.sum / sp.n) / 25e9 / target;
	r.wmin = wmin; r.wmax = wmax;
	printf("  [%s%s] jain=%.3f util=%.3f qdelay/target=%.2f jain_0.5ms=%.3f..%.3f\n", scheme_name(s),
	       use_ref ? "+ref" : "", r.jain, r.util, r.qdelay_ratio, r.wmin, r.wmax);
	ccc_test_factory = NULL;
	transport_free(tr); topo_free(t); sim_free(sm);
	return r;
}

static struct vres nscc_res;
static bool nscc_done;
static struct vres nscc_once(void)
{
	if (!nscc_done) { nscc_res = run_incast(SCH_NSCC_REPS, false); nscc_done = true; }
	return nscc_res;
}

TEST(test_validate_fair_share)
{
	struct vres r = nscc_once();
	CHECK(r.jain >= 0.95);
	CHECK(r.qdelay_ratio >= 0.5 && r.qdelay_ratio <= 2.0);
}

TEST(test_validate_link_utilization)
{
	struct vres r = nscc_once();
	CHECK(r.util >= 0.90);
}

TEST(test_ref_crosscheck)
{
	/* Qualitative cross-check against cc/uet_cc_st.c (an earlier SMaRTT
	 * variant with integer-microsecond RTTs): utilization must agree.
	 * Its fairness is printed, not asserted; it is markedly lower here. */
	struct vres r = run_incast(SCH_NSCC_REPS, true);
	CHECK(r.util >= 0.85);
}
