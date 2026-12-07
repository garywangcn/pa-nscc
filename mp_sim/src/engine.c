/* Binary-heap event queue keyed by (time, insertion sequence). */
#include <stdlib.h>
#include <string.h>
#include "sim.h"

struct event {
	simtime_t t;
	uint64_t seq;
	ev_fn fn;
	void *ctx;
	void *arg;
};

struct sim {
	struct event *heap;
	size_t n, cap;
	uint64_t seq;
	simtime_t now;
	uint64_t fired;
	bool stop;
};

struct sim *sim_new(void)
{
	struct sim *s = calloc(1, sizeof(*s));

	s->cap = 1024;
	s->heap = malloc(s->cap * sizeof(*s->heap));
	return s;
}

void sim_free(struct sim *s)
{
	if (!s)
		return;
	free(s->heap);
	free(s);
}

static bool before(const struct event *a, const struct event *b)
{
	return a->t < b->t || (a->t == b->t && a->seq < b->seq);
}

void sim_at(struct sim *s, simtime_t t, ev_fn fn, void *ctx, void *arg)
{
	size_t i;

	if (t < s->now)
		t = s->now;
	if (s->n == s->cap) {
		s->cap *= 2;
		s->heap = realloc(s->heap, s->cap * sizeof(*s->heap));
	}
	i = s->n++;
	s->heap[i] = (struct event){ t, s->seq++, fn, ctx, arg };
	while (i > 0) {
		size_t p = (i - 1) / 2;
		struct event tmp;

		if (!before(&s->heap[i], &s->heap[p]))
			break;
		tmp = s->heap[p];
		s->heap[p] = s->heap[i];
		s->heap[i] = tmp;
		i = p;
	}
}

static struct event pop(struct sim *s)
{
	struct event top = s->heap[0];
	size_t i = 0;

	s->heap[0] = s->heap[--s->n];
	for (;;) {
		size_t l = 2 * i + 1, r = l + 1, m = i;
		struct event tmp;

		if (l < s->n && before(&s->heap[l], &s->heap[m]))
			m = l;
		if (r < s->n && before(&s->heap[r], &s->heap[m]))
			m = r;
		if (m == i)
			break;
		tmp = s->heap[m];
		s->heap[m] = s->heap[i];
		s->heap[i] = tmp;
		i = m;
	}
	return top;
}

void sim_run(struct sim *s, simtime_t until)
{
	s->stop = false;
	while (s->n > 0 && !s->stop) {
		struct event e;

		if (until && s->heap[0].t > until)
			break;
		e = pop(s);
		s->now = e.t;
		s->fired++;
		e.fn(e.ctx, e.arg, e.t);
	}
	if (until && s->now < until && !s->stop)
		s->now = until;
}

simtime_t sim_now(const struct sim *s) { return s->now; }
uint64_t sim_events(const struct sim *s) { return s->fired; }
void sim_stop(struct sim *s) { s->stop = true; }
