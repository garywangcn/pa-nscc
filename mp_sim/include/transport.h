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
uint64_t pdc_acks_rx_port(const struct pdc *p, int port);
int transport_npdcs(const struct transport *tr);
struct pdc *transport_pdc(struct transport *tr, int i);
uint64_t transport_tx_bytes(const struct transport *tr, int host, int port);
uint64_t transport_rx_bytes(const struct transport *tr, int host, int port);

/* Test hook: drop the first transmission of this PSN of every PDC. */
void transport_test_drop_psn(struct transport *tr, uint32_t psn);

#endif
