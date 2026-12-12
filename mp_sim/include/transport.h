/* Simplified UET RUD transport: PSNs, ACK every N with SACK bitmap and
 * rcvd_bytes, NACK on trimmed arrival, SACK-inferred loss, RTO. */
#ifndef MP_TRANSPORT_H
#define MP_TRANSPORT_H
#include "config.h"
#include "topo.h"
#include "ccc.h"

struct transport;
struct pdc;
typedef void (*pdc_done_fn)(void *arg, struct pdc *p);

struct transport *transport_new(const struct sim_cfg *c, struct sim *s, struct topo *t);
void transport_free(struct transport *tr);

struct pdc *pdc_open(struct transport *tr, int src, int dst, uint64_t bytes, simtime_t start,
		     pdc_done_fn done, void *arg);
/* As pdc_open, with a per-PDC scheme and (ROCELAG) pinned port. */
struct pdc *pdc_open_ex(struct transport *tr, int src, int dst, uint64_t bytes, simtime_t start,
			enum scheme s, int force_port, pdc_done_fn done, void *arg);
uint32_t pdc_id(const struct pdc *p);
enum scheme pdc_scheme(const struct pdc *p);
void *transport_dst_state(struct transport *tr, int src, int dst);

/* Host's view of its own port (LACP / link state). */
void transport_host_port_state(struct transport *tr, int host, int port, bool up);

/* Accessors */
bool pdc_done(const struct pdc *p);
simtime_t pdc_start(const struct pdc *p);
simtime_t pdc_end(const struct pdc *p);
uint64_t pdc_bytes(const struct pdc *p);
uint64_t pdc_retx(const struct pdc *p);
int pdc_src(const struct pdc *p);
int pdc_dst(const struct pdc *p);
double pdc_ccc_inflight(const struct pdc *p);
struct ccc *pdc_ccc(struct pdc *p);
uint64_t pdc_rcvd_bytes(const struct pdc *p);	/* accepted at the receiver */
/* Diagnostics: bytes the transport holds as in flight. */
uint64_t pdc_true_inflight(const struct pdc *p);
uint64_t pdc_acks_rx_port(const struct pdc *p, int port);
int transport_npdcs(const struct transport *tr);
struct pdc *transport_pdc(struct transport *tr, int i);
uint64_t transport_tx_bytes(const struct transport *tr, int host, int port);
uint64_t transport_rx_bytes(const struct transport *tr, int host, int port);

/* Test hook: drop the first transmission of this PSN of every PDC. */
void transport_test_drop_psn(struct transport *tr, uint32_t psn);
/* Test hooks: hand the receiver a data packet that arrived on `port`, and
 * capture the acknowledgements it sends (the callback owns nothing). */
struct pkt;
typedef void (*ctrl_tap_fn)(const struct pkt *k);
void transport_test_rx(struct transport *tr, struct pdc *p, uint32_t psn, int port, simtime_t now);
void transport_test_tap(struct transport *tr, ctrl_tap_fn fn);
void transport_test_nack(struct transport *tr, struct pdc *p, uint32_t psn, bool retx, int port, simtime_t now);
void transport_test_ack(struct transport *tr, struct pdc *p, uint32_t cack, uint32_t psn, int port, simtime_t now);

#endif
