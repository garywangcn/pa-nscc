/* Admission, marking and queue helpers for egress ports. */
#include "link.h"

enum admit link_admit(const struct link *l, uint32_t size)
{
	if (l->trim_enabled && l->qbytes + size > l->trim_thresh)
		return ADM_TRIM;
	if (l->buffer && l->qbytes + size > l->buffer)
		return ADM_DROP;
	return ADM_OK;
}

bool link_ecn_mark(const struct link *l, uint64_t depth, struct rng *r)
{
	if (!l->ecn)
		return false;
	if (l->ecn_mode == ECN_STEP)
		return depth > l->ecn_step;
	if (depth <= l->ecn_min)
		return false;
	if (depth >= l->ecn_max)
		return true;
	return rng_unif(r) < (double)(depth - l->ecn_min) / (double)(l->ecn_max - l->ecn_min);
}

simtime_t link_ser_time(const struct link *l, uint32_t size)
{
	return (simtime_t)((double)size * 8000.0 / l->gbps + 0.5);
}

void pktq_push(struct pktq *q, struct pkt *p)
{
	p->next = NULL;
	if (q->tail)
		q->tail->next = p;
	else
		q->head = p;
	q->tail = p;
	q->n++;
}

struct pkt *pktq_pop(struct pktq *q)
{
	struct pkt *p = q->head;

	if (!p)
		return NULL;
	q->head = p->next;
	if (!q->head)
		q->tail = NULL;
	q->n--;
	p->next = NULL;
	return p;
}
