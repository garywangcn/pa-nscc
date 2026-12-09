/* EV pools. REPS (UE 1.1 §3.6.16.4, option 1): reuse EVs from unmarked ACKs
 * first (small ring), otherwise walk the shuffled space skipping EVs marked
 * within the last RTT, unless the marked fraction has saturated. */
#include <string.h>
#include "lb.h"

void evpool_init(struct evpool *p, const uint16_t *evs, uint16_t n, struct rng *r)
{
	memset(p, 0, sizeof(*p));
	p->n = n;
	memcpy(p->evs, evs, n * sizeof(uint16_t));
	for (int i = n - 1; i > 0; i--) {	/* Fisher-Yates */
		uint32_t j = rng_below(r, (uint32_t)i + 1);
		uint16_t t = p->evs[i];
		p->evs[i] = p->evs[j];
		p->evs[j] = t;
	}
	p->sat_frac = 0.5;
}

bool evpool_contains(const struct evpool *p, uint16_t ev)
{
	for (int i = 0; i < p->n; i++)
		if (p->evs[i] == ev)
			return true;
	return false;
}

void evpool_add(struct evpool *p, uint16_t ev)
{
	if (p->n < EV_MAX && !evpool_contains(p, ev))
		p->evs[p->n++] = ev;
}

void evpool_remove(struct evpool *p, uint16_t ev)
{
	for (int i = 0; i < p->n; i++)
		if (p->evs[i] == ev) {
			p->evs[i] = p->evs[--p->n];
			if (p->next >= p->n)
				p->next = 0;
			break;
		}
	for (int i = 0; i < p->rec_cnt; i++) {
		int k = (p->rec_head + i) % RECYCLE_N;
		if (p->recycle[k] == ev)
			p->recycle[k] = UINT16_MAX;	/* tombstone */
	}
}

int evpool_next_oblivious(struct evpool *p, ev_ok_fn ok, void *arg)
{
	for (int tries = 0; tries < p->n; tries++) {
		uint16_t ev = p->evs[p->next];

		p->next = (uint16_t)((p->next + 1) % p->n);
		if (ok(arg, ev))
			return ev;
	}
	return -1;
}

double evpool_marked_frac(const struct evpool *p, simtime_t now)
{
	int m = 0, n = 0;

	/* over the EVs not retired: a retired EV is neither usable nor a sign
	 * of congestion, so it does not dilute the saturation rule */
	for (int i = 0; i < p->n; i++) {
		uint16_t ev = p->evs[i];

		if (p->retire_until[ev] > now)
			continue;
		n++;
		m += p->skip_until[ev] > now;
	}
	return n ? (double)m / n : 0;
}

int evpool_next_reps(struct evpool *p, simtime_t now, ev_ok_fn ok, void *arg)
{
	bool saturated;

	while (p->rec_cnt) {
		uint16_t ev = p->recycle[p->rec_head];

		p->rec_head = (uint8_t)((p->rec_head + 1) % RECYCLE_N);
		p->rec_cnt--;
		if (ev != UINT16_MAX && ok(arg, ev) && p->skip_until[ev] <= now && p->retire_until[ev] <= now)
			return ev;
	}
	if (!p->n)
		return -1;
	saturated = evpool_marked_frac(p, now) >= p->sat_frac;
	for (int tries = 0; tries < p->n; tries++) {
		uint16_t ev = p->evs[p->next];

		p->next = (uint16_t)((p->next + 1) % p->n);
		if (!ok(arg, ev) || p->retire_until[ev] > now)
			continue;
		if (!saturated && p->skip_until[ev] > now)
			continue;
		return ev;
	}
	/* everything ECN-skipped: fall back, but never to a retired EV */
	for (int tries = 0; tries < p->n; tries++) {
		uint16_t ev = p->evs[p->next];

		p->next = (uint16_t)((p->next + 1) % p->n);
		if (ok(arg, ev) && p->retire_until[ev] <= now)
			return ev;
	}
	return -1;
}

void evpool_retire(struct evpool *p, uint16_t ev, simtime_t until)
{
	if (ev < EV_MAX && until > p->retire_until[ev])
		p->retire_until[ev] = until;
}

void evpool_feedback(struct evpool *p, uint16_t ev, bool marked, simtime_t now, simtime_t rtt)
{
	if (ev >= EV_MAX)
		return;
	if (marked) {
		p->skip_until[ev] = now + rtt;
		return;
	}
	if (p->rec_cnt < RECYCLE_N) {
		p->recycle[(p->rec_head + p->rec_cnt) % RECYCLE_N] = ev;
		p->rec_cnt++;
	}
}
