/* NSCC per UE 1.1 §3.6.13.5 (source algorithm) and §3.6.13.6 (internal
 * functions). Function names follow the pseudocode. */
#include <math.h>
#include "nscc.h"

#define BASE_BDP 150000.0		/* Table 3-97 base_BDP */
#define DELAY_EWMA (1.0 / 8.0)		/* get_avg_delay(): implementation choice */
#define NEAR_ZERO 0.05			/* "delay ~= 0": below 5% of base_rtt */

void nscc_params_default(struct nscc_params *p, double linkspeed, double base_rtt,
			 double mtu, bool trim)
{
	double sa, sb;

	p->mtu = mtu;
	p->linkspeed = linkspeed;
	p->base_rtt = base_rtt;
	p->bdp = linkspeed * base_rtt;
	p->max_wnd = 1.5 * p->bdp;
	sa = p->bdp / BASE_BDP;
	p->target_qdelay = (trim ? 0.75 : 1.0) * base_rtt;
	sb = p->target_qdelay / 12e-6;
	p->gamma = 0.8;
	p->fi = 5 * mtu * sa;
	p->fi_scale = 0.25 * sa;
	p->max_md_jump = 0.5;
	p->eta = 0.15 * mtu * sa;
	p->alpha = 4.0 * sa * sb * mtu / p->target_qdelay;
	p->qa_threshold = trim ? 1.0 : 4 * p->target_qdelay;
	p->adjust_bytes_threshold = 8 * mtu;
	p->adjust_period_threshold = base_rtt;
	p->qa_gate = 3;
}

void nscc_init(struct nscc *n, const struct nscc_params *p, double now)
{
	*n = (struct nscc){ 0 };
	n->p = *p;
	n->max_wnd = p->max_wnd;
	n->cwnd = p->max_wnd;
	n->base_rtt = p->base_rtt;
	n->last_adjust_time = now;
	n->last_dec_time = now;
	n->inc_scale = 1.0;
}

void nscc_on_send(struct nscc *n, double bytes) { n->inflight += bytes; }

bool nscc_can_send(const struct nscc *n) { return n->inflight + n->p.mtu <= n->cwnd; }

static void update_delay(struct nscc *n, double delay)
{
	if (!n->have_delay) {
		n->avg_delay = DELAY_EWMA * delay;
		n->have_delay = true;
	} else {
		n->avg_delay += DELAY_EWMA * (delay - n->avg_delay);
	}
}

static void update_base_rtt(struct nscc *n, double raw)
{
	if (n->base_rtt > raw) {
		n->base_rtt = raw;
		n->max_wnd = 1.5 * n->p.linkspeed * raw;
	}
}

static void fulfill_adjustment(struct nscc *n, double now)
{
	n->cwnd += n->inc_bytes / n->cwnd;
	if (now - n->last_adjust_time >= n->p.adjust_period_threshold) {
		n->last_adjust_time = now;
		n->cwnd += n->p.eta * n->inc_scale;
	}
	if (n->cwnd > n->max_wnd)
		n->cwnd = n->max_wnd;
	n->inc_bytes = 0;
	n->received_bytes = 0;
}

static void fair_increase(struct nscc *n, double newly)
{
	n->inc_bytes += n->p.fi * newly * n->inc_scale;
}

static void fast_increase(struct nscc *n, double newly, double delay)
{
	if (delay < NEAR_ZERO * n->base_rtt) {
		n->fi_count += newly;
		if (n->fi_count > n->cwnd || n->increase_mode) {
			n->cwnd += newly * n->p.fi_scale;	/* not coupled (paper §4.4) */
			if (n->cwnd > n->max_wnd)
				n->cwnd = n->max_wnd;
			n->increase_mode = true;
			return;
		}
	} else {
		n->fi_count = 0;
	}
	n->increase_mode = false;
}

static void proportional_increase(struct nscc *n, double newly, double delay)
{
	fast_increase(n, newly, delay);
	if (n->increase_mode)
		return;
	n->inc_bytes += n->p.alpha * newly * (n->p.target_qdelay - delay) * n->inc_scale;
}

static void multiplicative_decrease(struct nscc *n, double now)
{
	double avg = n->avg_delay;

	n->increase_mode = false;
	n->fi_count = 0;
	if (avg > n->p.target_qdelay && now - n->last_dec_time > n->base_rtt) {
		n->cwnd *= fmax(1 - n->p.gamma * (avg - n->p.target_qdelay) / avg, n->p.max_md_jump);
		n->cwnd = fmax(n->cwnd, n->p.mtu);
		n->last_dec_time = now;
		n->n_md++;
	}
}

static bool quick_adapt(struct nscc *n, bool is_loss, bool m, double qdelay, double now)
{
	bool done = false;

	if (n->bytes_ignored < n->bytes_to_ignore && m) {
		done = true;
	} else if (now >= n->qa_endtime) {
		if (n->qa_endtime != 0 && (n->trigger_qa || is_loss || qdelay > n->p.qa_threshold) &&
		    n->achieved_bytes < n->max_wnd / (double)(1 << n->p.qa_gate)) {
			n->cwnd = fmax(n->achieved_bytes, n->p.mtu);
			n->bytes_to_ignore = n->inflight;
			n->bytes_ignored = 0;
			n->trigger_qa = false;
			done = true;
			n->n_qa++;
		}
		n->achieved_bytes = 0;
		n->qa_endtime = now + n->base_rtt + n->p.target_qdelay;
	}
	if (done) {
		n->inc_bytes = 0;
		n->received_bytes = 0;
	}
	return done;
}

void nscc_on_ack(struct nscc *n, double newly, bool m, double rtt, double now)
{
	double delay;

	n->inflight -= newly;
	n->n_acks++;
	n->n_marked += m;
	n->bytes_ignored += newly;
	n->received_bytes += newly;
	n->achieved_bytes += newly;
	if (rtt < 0)
		return;
	update_base_rtt(n, rtt);
	delay = fmax(rtt - n->base_rtt, 0);
	n->n_rtt++;
	n->sum_delay += delay;
	update_delay(n, delay);
	if (quick_adapt(n, false, m, delay, now))
		return;
	if (!m && delay >= n->p.target_qdelay)
		fair_increase(n, newly);
	else if (!m && delay < n->p.target_qdelay)
		proportional_increase(n, newly, delay);
	else if (m && delay >= n->p.target_qdelay)
		multiplicative_decrease(n, now);
	if (now - n->last_adjust_time >= n->p.adjust_period_threshold ||
	    n->received_bytes > n->p.adjust_bytes_threshold)
		fulfill_adjustment(n, now);
}

void nscc_on_nack(struct nscc *n, double bytes, bool trimmed, double rtt, double now)
{
	bool adjust = false;

	n->inflight -= bytes;
	n->n_nack++;
	if (rtt >= 0)
		update_base_rtt(n, rtt);
	if (trimmed) {
		update_delay(n, n->p.base_rtt);
		n->bytes_ignored += bytes;
		adjust = true;
		n->trigger_qa = true;
		if (quick_adapt(n, true, true, 0, now))
			adjust = false;
	}
	if (adjust)
		n->cwnd = fmax(n->cwnd - bytes, n->p.mtu);
}

bool nscc_ack_request(const struct nscc *n, double ack_gen_trigger)
{
	return n->cwnd - n->inflight < n->p.mtu || n->cwnd < ack_gen_trigger;
}

void nscc_on_inferred_loss(struct nscc *n, double bytes)
{
	n->n_loss++;
	n->cwnd = fmax(n->cwnd - bytes, n->p.mtu);
	n->bytes_ignored += bytes;
	n->inflight -= bytes;
}
