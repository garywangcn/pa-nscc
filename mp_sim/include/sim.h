/* Discrete-event engine and deterministic RNG for mp_sim. */
#ifndef MP_SIM_H
#define MP_SIM_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef uint64_t simtime_t;			/* picoseconds */
#define PS_PER_NS 1000ULL
#define PS_PER_US 1000000ULL
#define PS_PER_MS 1000000000ULL
#define PS_TO_S(t) ((double)(t) * 1e-12)
#define S_TO_PS(s) ((simtime_t)((s) * 1e12 + 0.5))

typedef void (*ev_fn)(void *ctx, void *arg, simtime_t now);

struct sim;
struct sim *sim_new(void);
void sim_free(struct sim *s);
/* Schedule fn(ctx, arg) at absolute time t; equal times fire FIFO. */
void sim_at(struct sim *s, simtime_t t, ev_fn fn, void *ctx, void *arg);
/* Run events with time <= until (until == 0: until the queue is empty). */
void sim_run(struct sim *s, simtime_t until);
simtime_t sim_now(const struct sim *s);
uint64_t sim_events(const struct sim *s);
void sim_stop(struct sim *s);

/* xoshiro256** */
struct rng { uint64_t s[4]; };
void rng_seed(struct rng *r, uint64_t seed);
uint64_t rng_next(struct rng *r);
double rng_unif(struct rng *r);			/* [0, 1) */
uint32_t rng_below(struct rng *r, uint32_t n);	/* [0, n) */

#endif
