/* Two-tier Leaf-Spine fabric with dual-homed, single-IP hosts.
 * Host h is in ToR pair p = h / hosts_per_pair; its port 0 attaches to
 * ToR 2p (ToR-A), port 1 to ToR 2p+1 (ToR-B). Each ToR advertises a /32
 * for its attached hosts, so a Spine has two next hops per host. */
#ifndef MP_TOPO_H
#define MP_TOPO_H
#include "config.h"
#include "pkt.h"
#include "link.h"

typedef void (*deliver_fn)(void *ctx, int host, int port, struct pkt *p, simtime_t now);
typedef void (*port_free_fn)(void *ctx, int host, int port, simtime_t now);

struct topo;
struct topo *topo_build(const struct sim_cfg *c, struct sim *s);
void topo_free(struct topo *t);
void topo_set_callbacks(struct topo *t, deliver_fn d, port_free_fn f, void *ctx);

int topo_hosts(const struct topo *t);
int topo_pair_of(const struct topo *t, int host);
simtime_t topo_base_rtt(const struct topo *t);
double topo_plane_bdp(const struct topo *t);	/* bytes */
double topo_port_gbps(const struct topo *t);

/* Routing decisions (pure functions of state and headers). */
int topo_tor_uplink(const struct topo *t, int tor, const struct pkt *p);
int topo_spine_down(const struct topo *t, int spine, const struct pkt *p);
int topo_tor_local(const struct topo *t, int tor, const struct pkt *p);

/* Host transmit: enqueue on host NIC port (no ECN/trim, unbounded). */
void topo_host_send(struct topo *t, int host, int port, struct pkt *p);
bool topo_host_port_idle(const struct topo *t, int host, int port);

/* State changes used by failure scenarios. */
void topo_link_phys(struct topo *t, int host, int port, bool up);
void topo_tor_local_route(struct topo *t, int host, int port, bool ok, enum fail_mode mode);
void topo_spine_route(struct topo *t, int host, int port, bool up);
void topo_tor_phys(struct topo *t, int tor, bool up);
/* Gray failures: routing is unaffected. */
void topo_link_gray(struct topo *t, int spine, int tor, double drop_frac);
void topo_host_tx_gray(struct topo *t, int host, int port, double drop_frac);

/* Observability. */
uint64_t topo_rxq_bytes(const struct topo *t, int host, int port);	/* ToR->host queue */
struct link *topo_tor_down_link(struct topo *t, int host, int port);
struct link *topo_host_link(struct topo *t, int host, int port);
uint64_t topo_drops(const struct topo *t);

#endif
