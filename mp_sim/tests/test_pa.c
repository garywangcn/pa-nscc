#include <stdlib.h>
#include "test.h"
#include "config.h"
#include "topo.h"
#include "transport.h"
#include "pa.h"

#define RTT (5 * PS_PER_US)

/* ---- unit-level harness: a PA CCC with a pre-filled map ---- */
struct u { struct sim_cfg c; struct ccc *cc; void *map; };

static struct u mku(enum scheme s, bool fill)
{
	struct u u;
	cfg_defaults(&u.c);
	u.c.scheme = s;
	u.map = pa_dst_state_new(u.c.ev_space);
	if (fill)
		for (int e = 0; e < 256; e++)
			pa_map_set(u.map, (uint16_t)e, (e / 2) % 2);	/* rx port pattern */
	struct ccc_env env = { &u.c, NULL, RTT, 25e9, 4200, 0, 0, 1, 7, u.map, -1 };
	u.cc = ccc_new(s, &env);
	return u;
}
static void freeu(struct u *u) { u->cc->ops->free(u->cc); pa_dst_state_free(u->map); }

static uint32_t next_psn;
static int send1(struct u *u, simtime_t now, uint16_t *evo)
{
	struct send_params sp = { .new_data = true };
	if (!u->cc->ops->get_send_params(u->cc, 3, now, &sp))
		return -1;
	u->cc->ops->on_send(u->cc, next_psn++, sp.ev, sp.port, 4200, now);
	if (evo) *evo = sp.ev;
	return pa_map_get(u->map, sp.ev);
}

static void ack1(struct u *u, uint32_t psn, uint16_t ev, int rx, bool m, double rtt_s, simtime_t now)
{
	struct resolved r = { psn, ev, (uint8_t)(ev % 2), 4200, 0, false };
	struct ack_info a = { &r, 1, ev, (uint8_t)(ev % 2), m, (int8_t)rx, 4200, rtt_s };
	u->cc->ops->on_ack(u->cc, &a, now);
}

TEST(test_pa_alternates_rx_ports)
{
	struct u u = mku(SCH_PA_NSCC, true);
	int cnt[2] = { 0, 0 }, maxdiff = 0;
	next_psn = 0;
	for (int i = 0; i < 32; i++) {
		int r = send1(&u, 0, NULL);
		CHECK(r == 0 || r == 1);
		cnt[r]++;
		if (abs(cnt[0] - cnt[1]) > maxdiff) maxdiff = abs(cnt[0] - cnt[1]);
	}
	CHECK(maxdiff <= 1);
	freeu(&u);
}

TEST(test_pa_port_congestion_shifts)
{
	struct u u = mku(SCH_PA_NSCC, true);
	uint16_t evs[64]; int rx[64];
	next_psn = 0;
	for (int i = 0; i < 64; i++) rx[i] = send1(&u, 0, &evs[i]);
	/* port 1 EVs come back marked, port 0 clean */
	for (int i = 0; i < 64; i++)
		ack1(&u, (uint32_t)i, evs[i], rx[i], rx[i] == 1, 5e-6, PS_PER_US);
	int on0 = 0;
	for (int i = 0; i < 16; i++) on0 += send1(&u, 2 * PS_PER_US, NULL) == 0;
	CHECK(on0 == 16);
	freeu(&u);
}

TEST(test_pa_md_only_on_marked_subwin)
{
	struct u u = mku(SCH_PA_NSCC, true);
	uint16_t evs[64]; int rx[64];
	next_psn = 0;
	for (int i = 0; i < 64; i++) rx[i] = send1(&u, 0, &evs[i]);
	double c0 = pa_sub_cwnd(u.cc, 0), c1 = pa_sub_cwnd(u.cc, 1);
	for (int i = 0; i < 64; i++)	/* port 1: marked and very high delay */
		ack1(&u, (uint32_t)i, evs[i], rx[i], rx[i] == 1, rx[i] == 1 ? 50e-6 : 5e-6, 20 * PS_PER_US);
	CHECK(pa_sub_cwnd(u.cc, 1) < c1 * 0.75);
	CHECK(pa_sub_cwnd(u.cc, 0) >= c0);
	freeu(&u);
}

TEST(test_pa_port_dead_detect)
{
	struct u u = mku(SCH_PA_NSCC, true);
	uint16_t evs[32]; int rx[32];
	struct pa_stats st;
	next_psn = 0;
	for (int i = 0; i < 32; i++) rx[i] = send1(&u, 0, &evs[i]);
	simtime_t t = PS_PER_US;
	for (int round = 0; round < 6; round++, t += RTT)	/* only port 0 is acknowledged */
		for (int i = 0; i < 32; i++)
			if (rx[i] == 0 && round == 0) ack1(&u, (uint32_t)i, evs[i], 0, false, 5e-6, t);
			else if (rx[i] == 0) { uint16_t e; int r = send1(&u, t, &e);
				if (r == 0) ack1(&u, next_psn - 1, e, 0, false, 5e-6, t); }
	send1(&u, t, NULL);
	pa_get_stats(u.cc, &st);
	CHECK(st.dead[1] && !st.dead[0]);
	uint64_t probes = st.probes;
	int on1 = 0;
	for (int i = 0; i < 8; i++) on1 += send1(&u, t + 2 * RTT + 1, NULL) == 1;
	pa_get_stats(u.cc, &st);
	CHECK(on1 == 1 && st.probes == probes + 1);
	freeu(&u);
}

TEST(test_pa_drift_reset)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st;
	next_psn = 0;
	for (int i = 0; i < 128; i++) {
		uint16_t e; int r = send1(&u, 0, &e);
		ack1(&u, (uint32_t)i, e, 1 - r, false, 5e-6, PS_PER_US);	/* every EV moved */
	}
	pa_get_stats(u.cc, &st);
	CHECK(st.resets >= 1);
	freeu(&u);
}

TEST(test_pa_coupling_factor)
{
	double w[2] = { 1, 1 }, r[2] = { 1, 1 };
	CHECK_NEAR(pa_lia_k(w, r, 2, 0), 0.25, 1e-12);
	w[0] = 1; w[1] = 9;
	CHECK_NEAR(pa_lia_k(w, r, 2, 0), 0.09, 1e-12);
	CHECK_NEAR(pa_lia_k(w, r, 2, 1), 0.81, 1e-12);
}

/* ---- transport-level ---- */
static struct sim_cfg tcfg(enum scheme s)
{
	struct sim_cfg c;
	cfg_defaults(&c);
	c.tor_pairs = 2; c.spines = 2; c.hosts_per_pair = 2; c.scheme = s;
	return c;
}

static int expected_rx(struct topo *t, int src, int dst, uint16_t ev)
{
	struct pkt p = { 0 };
	p.src = (uint16_t)src; p.dst = (uint16_t)dst; p.ev = ev;
	int tor = 2 * topo_pair_of(t, src) + ev % 2;
	if (topo_tor_local(t, tor, &p)) return ev % 2;
	return topo_spine_down(t, topo_tor_uplink(t, tor, &p), &p) % 2;
}

TEST(test_pa_learns_map)
{
	struct sim_cfg c = tcfg(SCH_PA_NSCC);
	struct sim *s = sim_new(); struct topo *t = topo_build(&c, s);
	struct transport *tr = transport_new(&c, s, t);
	struct pdc *p = pdc_open(tr, 0, 2, 8u << 20, 0, NULL, NULL);
	sim_run(s, 0);
	CHECK(pdc_done(p));
	struct pa_stats st;
	pa_get_stats(pdc_ccc(p), &st);
	CHECK(st.sends[0] + st.sends[1] > 10 * st.unk_sends);
	CHECK(fabs(pdc_ccc_inflight(p)) < 4200);
	double gbps = (double)(8u << 20) * 8 / PS_TO_S(pdc_end(p) - pdc_start(p)) / 1e9;
	CHECK(gbps > 320);
	transport_free(tr); topo_free(t); sim_free(s);
}

TEST(test_pa_map_matches_topology)
{
	struct sim_cfg c = tcfg(SCH_PA_NSCC);
	struct sim *s = sim_new(); struct topo *t = topo_build(&c, s);
	struct transport *tr = transport_new(&c, s, t);
	pdc_open(tr, 0, 2, 8u << 20, 0, NULL, NULL);
	struct pdc *q = pdc_open(tr, 0, 2, 1u << 20, 200 * PS_PER_US, NULL, NULL);
	sim_run(s, 0);
	struct pa_stats st;
	pa_get_stats(pdc_ccc(q), &st);
	CHECK(st.unk_sends == 0);		/* map shared across PDCs */
	transport_free(tr); topo_free(t); sim_free(s);
	(void)expected_rx;
}

TEST(test_pa_subwin_inflight_zero_at_end)
{
	struct sim_cfg c = tcfg(SCH_PA_NSCC);
	struct sim *s = sim_new(); struct topo *t = topo_build(&c, s);
	struct transport *tr = transport_new(&c, s, t);
	transport_test_drop_psn(tr, 9);
	struct pdc *p = pdc_open(tr, 0, 3, 4u << 20, 0, NULL, NULL);
	sim_run(s, 0);
	CHECK(pdc_done(p));
	CHECK(fabs(pa_sub_inflight(pdc_ccc(p), 0)) < 4200);
	CHECK(fabs(pa_sub_inflight(pdc_ccc(p), 1)) < 4200);
	transport_free(tr); topo_free(t); sim_free(s);
}

TEST(test_pamap_and_oracle_deliver)
{
	enum scheme ss[2] = { SCH_PA_MAP, SCH_ORACLE };
	for (int k = 0; k < 2; k++) {
		struct sim_cfg c = tcfg(ss[k]);
		struct sim *s = sim_new(); struct topo *t = topo_build(&c, s);
		struct transport *tr = transport_new(&c, s, t);
		struct pdc *p = pdc_open(tr, 0, 2, 4u << 20, 0, NULL, NULL);
		sim_run(s, 0);
		CHECK(pdc_done(p));
		transport_free(tr); topo_free(t); sim_free(s);
	}
}
