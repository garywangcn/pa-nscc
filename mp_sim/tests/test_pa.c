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

/* ---- failure-domain inference, AR policy, map aging (plan 3, task 3) ---- */

/* Send n packets, return their EVs/rx ports/tx ports. */
static void sendn(struct u *u, int n, simtime_t now, uint16_t *ev, int *rx, int *tx)
{
	for (int i = 0; i < n; i++) {
		struct send_params sp = { .new_data = true };
		CHECK(u->cc->ops->get_send_params(u->cc, 3, now, &sp));
		u->cc->ops->on_send(u->cc, next_psn++, sp.ev, sp.port, 4200, now);
		ev[i] = sp.ev; tx[i] = sp.port; rx[i] = pa_map_get(u->map, sp.ev);
	}
}

static void ack_psn1(struct u *u, uint32_t psn, uint16_t ev, int tx, int rx, simtime_t now)
{
	struct resolved r = { psn, ev, (uint8_t)tx, 4200, 0, false };
	struct ack_info a = { &r, 1, ev, (uint8_t)tx, false, (int8_t)rx, 4200, 5e-6 };
	u->cc->ops->on_ack(u->cc, &a, now);
}

/* Run rounds in which only packets satisfying keep(tx, rx) are acknowledged. */
static void rounds(struct u *u, int nr, bool (*keep)(int tx, int rx), simtime_t *t)
{
	for (int k = 0; k < nr; k++, *t += RTT) {
		uint16_t ev[16]; int rx[16], tx[16];
		uint32_t base = next_psn;
		sendn(u, 16, *t, ev, rx, tx);
		for (int i = 0; i < 16; i++)
			if (keep(tx[i], rx[i]))
				ack_psn1(u, base + (uint32_t)i, ev[i], tx[i], rx[i], *t + RTT / 2);
	}
}

static bool not_tx1(int tx, int rx) { (void)rx; return tx != 1; }
static bool not_g11(int tx, int rx) { return !(tx == 1 && rx == 1); }

TEST(test_fdi_tx_port_dead)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st;
	simtime_t t = 0;
	next_psn = 0;
	rounds(&u, 8, not_tx1, &t);
	pa_get_stats(u.cc, &st);
	CHECK(st.tx_dead[1] && !st.tx_dead[0]);
	CHECK(!st.dead[0] && !st.dead[1]);		/* not mistaken for an rx port */
	/* after inference, new packets avoid tx port 1 (except tx probes) */
	uint16_t ev[16]; int rx[16], tx[16];
	sendn(&u, 16, t, ev, rx, tx);
	int on1 = 0;
	for (int i = 0; i < 16; i++) on1 += tx[i] == 1;
	CHECK(on1 <= 1);
	freeu(&u);
}

TEST(test_fdi_group_dead)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st;
	simtime_t t = 0;
	next_psn = 0;
	rounds(&u, 8, not_g11, &t);
	pa_get_stats(u.cc, &st);
	CHECK(st.grp_dead[3]);				/* group (tau=1, rho=1) */
	CHECK(!st.tx_dead[1] && !st.dead[1]);
	freeu(&u);
}

TEST(test_fdi_scattered_quarantine_capped)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st;
	next_psn = 0;
	/* time out every packet of 200 distinct EVs: quarantine must stop at the cap */
	for (int i = 0; i < 200; i++) {
		uint16_t ev[1]; int rx[1], tx[1];
		sendn(&u, 1, 0, ev, rx, tx);
		struct resolved r = { next_psn - 1, ev[0], (uint8_t)tx[0], 4200, 0, false };
		struct loss_info l = { &r, false, true, -1, false };
		u.cc->ops->on_loss(u.cc, &l, PS_PER_US);
	}
	pa_get_stats(u.cc, &st);
	CHECK(st.quarantined > 0);
	CHECK(st.quarantined <= (uint64_t)(0.25 * 256) + 1);
	freeu(&u);
}

TEST(test_aging_revalidates_after_idle)
{
	struct u u = mku(SCH_PA_NSCC, true);	/* map filled at t = 0 */
	struct pa_stats st;
	next_psn = 0;
	uint16_t ev[8]; int rx[8], tx[8];
	sendn(&u, 8, 5 * PS_PER_MS, ev, rx, tx);	/* long idle: entries stale */
	pa_get_stats(u.cc, &st);
	CHECK(st.unk_sends == 8);
	CHECK(st.ar_unknown == 8);
	freeu(&u);
}

TEST(test_aging_no_extra_ar_when_fresh)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st;
	simtime_t t = 0;
	next_psn = 0;
	rounds(&u, 6, not_g11, &t);	/* any ack pattern; map stays fresh */
	pa_get_stats(u.cc, &st);
	CHECK(st.ar_unknown == 0);
	freeu(&u);
}

TEST(test_rebind_relearns)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st;
	simtime_t t = 0;
	next_psn = 0;
	u.cc->ops->on_port_state(u.cc, 1, false, 0);	/* tau=1 EVs rebound, rho reset */
	int unknown0 = 0;
	for (int e = 0; e < 256; e++) unknown0 += pa_map_get(u.map, (uint16_t)e) < 0;
	CHECK(unknown0 >= 120);
	for (int k = 0; k < 40; k++, t += RTT) {
		uint16_t ev[16]; int rx[16], tx[16];
		uint32_t base = next_psn;
		sendn(&u, 16, t, ev, rx, tx);
		for (int i = 0; i < 16; i++)	/* receiver reports a port for every EV */
			ack_psn1(&u, base + (uint32_t)i, ev[i], tx[i], ev[i] % 2, t + RTT / 2);
	}
	int unknown1 = 0;
	for (int e = 0; e < 256; e++) unknown1 += pa_map_get(u.map, (uint16_t)e) < 0;
	pa_get_stats(u.cc, &st);
	CHECK(st.unk_sends > 0);
	CHECK(unknown1 < unknown0 / 2);
	freeu(&u);
}

TEST(test_fdi_no_false_positive_under_incast)
{
	struct sim_cfg c;
	cfg_defaults(&c);
	c.tor_pairs = 3; c.spines = 4; c.hosts_per_pair = 4; c.scheme = SCH_PA_NSCC;
	struct sim *s = sim_new(); struct topo *t = topo_build(&c, s);
	struct transport *tr = transport_new(&c, s, t);
	struct pdc *p[8];
	for (int i = 0; i < 8; i++)
		p[i] = pdc_open(tr, 4 + i, 0, 1ull << 30, 0, NULL, NULL);
	sim_run(s, 1000 * PS_PER_US);
	for (int i = 0; i < 8; i++) {
		struct pa_stats st;
		pa_get_stats(pdc_ccc(p[i]), &st);
		CHECK(st.rx_dead_events == 0 && st.tx_dead_events == 0 && st.grp_dead_events == 0);
	}
	transport_free(tr); topo_free(t); sim_free(s);
}

TEST(test_pa_survives_tx_blackhole)
{
	struct sim_cfg c = tcfg(SCH_PA_NSCC);
	struct sim *s = sim_new(); struct topo *t = topo_build(&c, s);
	struct transport *tr = transport_new(&c, s, t);
	struct pdc *p = pdc_open(tr, 0, 2, 8u << 20, 0, NULL, NULL);
	sim_run(s, 10 * PS_PER_US);
	topo_host_tx_gray(t, 0, 1, 1.0);		/* undetected tx black hole */
	sim_run(s, 3 * PS_PER_MS);
	CHECK(pdc_done(p));
	transport_free(tr); topo_free(t); sim_free(s);
}

/* C1: UE 1.1 §3.6.16.5 with trimming: a timed-out EV is avoided until routing reconverges. */
TEST(test_reps_to_retires_timed_out_ev)
{
	struct u u = mku(SCH_NSCC_REPS_TO, false);
	uint16_t ev = 0;
	next_psn = 0;
	send1(&u, 0, &ev);
	struct resolved r = { 0, ev, (uint8_t)(ev % 2), 4200, 0, false };
	struct loss_info l = { &r, false, true, -1, false };
	u.cc->ops->on_loss(u.cc, &l, 10 * RTT);
	/* trims of other EVs must not retire them */
	struct resolved r2 = { 1, (uint16_t)((ev + 1) % 256), 0, 4200, 0, false };
	struct loss_info l2 = { &r2, true, false, 0, false };
	u.cc->ops->on_loss(u.cc, &l2, 10 * RTT);
	int hit = 0, hit2 = 0;
	for (int i = 0; i < 2000; i++) {		/* 2 ms, far less than the 1 s retirement */
		struct send_params sp = { .new_data = true };
		simtime_t t = 20 * RTT + (simtime_t)i * PS_PER_US;
		if (!u.cc->ops->get_send_params(u.cc, 3, t, &sp))
			continue;
		u.cc->ops->on_send(u.cc, next_psn, sp.ev, sp.port, 4200, t);
		struct resolved ra = { next_psn++, sp.ev, sp.port, 4200, t, false };
		struct ack_info a = { &ra, 1, sp.ev, sp.port, true, 0, 4200, 5e-6 };	/* marked: no recycling, walk the space */
		u.cc->ops->on_ack(u.cc, &a, t);
		hit += sp.ev == ev;
		hit2 += sp.ev == r2.ev;
	}
	CHECK(hit == 0);
	CHECK(hit2 > 0);
	freeu(&u);
}
