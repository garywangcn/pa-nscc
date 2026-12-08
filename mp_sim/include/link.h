/* Egress port: FIFO data queue + high-priority queue, ECN at dequeue, trimming. */
#ifndef MP_LINK_H
#define MP_LINK_H
#include "sim.h"
#include "config.h"
#include "pkt.h"

enum admit { ADM_OK, ADM_TRIM, ADM_DROP };
enum node_kind { NODE_HOST, NODE_TOR, NODE_SPINE };

struct pktq { struct pkt *head, *tail; uint32_t n; };

struct topo;

struct link {
	double gbps;
	simtime_t prop;
	bool ecn;
	enum ecn_mode ecn_mode;
	uint64_t ecn_min, ecn_max, ecn_step;
	bool trim_enabled;
	uint64_t trim_thresh, buffer;
	uint64_t qbytes;		/* bytes in the data queue */
	struct pktq q, hiq;
	bool busy;
	bool up;			/* physical state */
	double drop_frac;		/* gray failure: fraction of packets silently dropped */
	enum node_kind to_kind;
	int to_id, to_port;
	int host, hport;		/* for host NIC ports: owner, else -1 */
	struct topo *t;
	/* counters */
	uint64_t tx_bytes, drops, trims, marks;
	uint64_t max_qbytes;
};

enum admit link_admit(const struct link *l, uint32_t size);
bool link_ecn_mark(const struct link *l, uint64_t depth, struct rng *r);
simtime_t link_ser_time(const struct link *l, uint32_t size);
void pktq_push(struct pktq *q, struct pkt *p);
struct pkt *pktq_pop(struct pktq *q);

#endif
