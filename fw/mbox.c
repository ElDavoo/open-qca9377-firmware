/* SPDX-License-Identifier: MIT */
/* Messages to and from the host. Received ones are handled in their buffer, one after the other; to send, take a buffer, fill it, send it. */
#include "fw.h"
#include "station.h"
/*
 * Box 1: frames, box 0: everything else; 2 and 3: never seen anything there. If the host has asked for it and we agree, 0 and 1 change places, only the messages of HTC itself stay in box 0.
 * That one has 56 KB of addresses instead of 36, so 32 messages fit into one transfer instead of 20.
 */
uint32_t mbox_frames = 1;
#define FRAMES mbox_frames
enum { ACS_FLAGS = 0x4008c0, SWAP_WANTED = 1, SWAP_AGREED = 1 << 16 };
enum { BOXES = 4, RX = STATION_ROOM + 2, OTHER = 4, TX = 32, BLOCK = 256, BUNDLE = 15, MOST_AT_ONCE = 32768, MOST_JOINED = 3840, GATHER = 2500, ENOUGH = 12, CLOCK = 0x1054 };	/* GATHER: microseconds */
static struct desc rx[BOXES][RX], tx[TX + 1];
static uint8_t rx_buf[RX][BUF] ALIGNED, rx_other[OTHER + 2][BUF] ALIGNED, tx_buf[TX + 2][BUF] ALIGNED;	/* a short message is filled up to the length of the longest one, with what comes behind it: hence one more */
static uint32_t rx_at[BOXES], rx_first, tx_head, tx_ready, tx_tail;		/* tail...ready: with the hardware, ready...head: waiting */
static uint16_t tx_len[TX + 1];
static struct { uint16_t who, packet; } tx_join[TX + 1], join_next;	/* long packets that may go together with the next one */
static uint8_t rx_done[RX];						/* frames: finished, but an older one is not */
uint32_t mbox_bundles;							/* the host understands them */
uint32_t mbox_full;
static uint32_t held, held_from;					/* the host sleeps: messages from this one on stay here */
void mbox_hold(uint32_t on) { held = on; held_from = tx_head; mbox_run(); }
struct { uint32_t n, w[4][4]; } mbox_wrong;

static uint32_t count(uint32_t box) { return box == FRAMES ? RX : box < 2 ? OTHER : 1; }
void mbox_init(void)
{
	if (get(ACS_FLAGS) & SWAP_WANTED) { mbox_frames = 0; put(ACS_FLAGS, get(ACS_FLAGS) | SWAP_AGREED); }
	for (uint32_t b = 0; b < BOXES; b++) {
		uint32_t n = count(b);
		for (uint32_t i = 0; i < n; i++) {
			rx[b][i].buf = b == FRAMES ? rx_buf[i] : rx_other[b > 1 ? OTHER + b - 2 : i];
			rx[b][i].next = &rx[b][(i + 1) % n];
			rx[b][i].ctl = DESC_ROOM(BUF - 256) | DESC_OWN;
		}
		put(MBOX_RX_BASE(b), (uint32_t)&rx[b][0]);
		put(MBOX_RX_CTL(b), MBOX_START);
	}
	for (uint32_t i = 0; i <= TX; i++) { tx[i].buf = tx_buf[i]; tx[i].next = &tx[(i + 1) % (TX + 1)]; tx[i].ctl = 0; }
	put(MBOX_TX_BASE(0), (uint32_t)&tx[0]);
	put(MBOX_TX_CTL(0), MBOX_START);
}
/*
 * The next message from the host, or 0. It stays where it is until mbox_done(): frames until they are sent, nothing is copied. There is a buffer for every frame that the host has credit
 * for; with fewer, messages get lost on the way without a word.
 */
uint8_t *mbox_get(uint32_t box, uint32_t *len, uint32_t *number)
{
	uint32_t i = rx_at[box];
	struct desc *d = &rx[box][i];
	barrier();
	if (d->ctl & DESC_OWN || (box == FRAMES && (rx_done[i] || (i + 1) % RX == rx_first))) return 0;
	*len = DESC_LEN(d->ctl); *number = i;
	rx_at[box] = (i + 1) % count(box);
	return d->buf;
}
static void again(uint32_t box, uint32_t i)
{
	rx[box][i].ctl = DESC_ROOM(BUF - 256) | DESC_OWN;
	barrier();
	put(MBOX_RX_CTL(box), MBOX_RESUME);
}
void mbox_done(uint32_t box, uint32_t number)
{
	if (box != FRAMES) { again(box, number); return; }
	if (rx_first == rx_at[FRAMES] || rx_done[number]) {				/* must not happen */
		if (mbox_wrong.n++ < 4) { uint32_t *w = mbox_wrong.w[mbox_wrong.n - 1]; w[0] = number; w[1] = rx_first; w[2] = rx_at[FRAMES]; w[3] = rx_done[number]; }
		return;
	}
	rx_done[number] = 1;			/* a frame that is thrown away at once ends before older ones */
	while (rx_first != rx_at[FRAMES] && rx_done[rx_first]) { rx_done[rx_first] = 0; again(FRAMES, rx_first); rx_first = (rx_first + 1) % RX; }
}
/*
 * For each message the host needs an interrupt and some registers, 2-3 ms in all. So whatever comes up while it is still busy goes out together afterwards: the header of the
 * first message says how many more follow, and the host reads them in one go. It takes the length of the first for all: only what is not longer can come along.
 */
#ifdef EXPERIMENT
struct { uint32_t transfers, messages, empty, longer, other, full, reading, resting; } mbox_share;	/* why bundles end; microseconds: the host reads, nothing on the way */
#endif
uint32_t mbox_joined;
#define joined mbox_joined
/* can this message and the next one become one? */
static uint32_t pair(uint32_t i)
{
	uint32_t j = (i + 1) % (TX + 1);
	return tx_join[i].who && j != tx_head && !(held && j == held_from) && tx_join[j].who == tx_join[i].who && JOIN_AT + 4 + tx_join[i].packet + tx_join[j].packet <= MOST_JOINED;
}
void mbox_run(void)
{
	static uint32_t began, last;					/* when the last transfer began, and with how many messages */
	uint32_t n, most, i;
	barrier();
	while (tx_tail != tx_ready && !(tx[tx_tail].ctl & DESC_OWN)) tx_tail = (tx_tail + 1) % (TX + 1);
#ifdef EXPERIMENT
	static uint32_t since, reads;
	if (reads && tx_tail == tx_ready) { mbox_share.reading += get(CLOCK) - since; since = get(CLOCK); reads = 0; }
#endif
	if (tx_tail != tx_ready || tx_ready == tx_head || (held && tx_ready == held_from)) return;
	/* After a pause a message goes at once. While many come they are collected for a moment: each transfer costs the host five interrupts, and the battery feels it */
	n = (tx_head + TX + 1 - tx_ready) % (TX + 1);
	if (mbox_bundles && get(CLOCK) - began < GATHER && n < ENOUGH && last < ENOUGH / 2) return;
	began = get(CLOCK); last = n;
	/*
	 * the driver gives all messages of a bundle to the endpoint of the first one (first byte). Those of endpoint 0 go alone: it only looks at the first whether there is more than credits.
	 * parts: the pieces for the hardware, one or two for each message
	 */
	uint32_t ep = *(uint8_t *)tx[tx_ready].buf, parts = 0, part[TX + 1], size;
	most = 0;
	for (n = 0; n <= (mbox_bundles ? BUNDLE : 0); n++) {
		i = (tx_ready + parts) % (TX + 1);
		if (i == tx_head || (held && i == held_from)) break;
		uint32_t two = pair(i), first = JOIN_AT + ((tx_join[i].packet + 3) & ~3u) + 2;
		size = two ? (first - 2 + tx_join[(i + 1) % (TX + 1)].packet + BLOCK - 1) & -BLOCK : tx_len[i];
		if (n && (size > most || !ep || *(uint8_t *)tx[i].buf != ep || (n + 1) * most > MOST_AT_ONCE)) break;
		if (!n) most = size;
		if (two) {
			uint8_t *a = (uint8_t *)tx[i].buf, *b = (uint8_t *)tx[(i + 1) % (TX + 1)].buf;
			put16(a + 2, first - 2 + tx_join[(i + 1) % (TX + 1)].packet - 8);
			for (uint32_t k = 0; k < 8; k++) a[NUMBER_AT + k] = b[NUMBER_AT + k];		/* the packet number of the later one */
			a[first - 2] = b[JOIN_AT]; a[first - 1] = b[JOIN_AT + 1];		/* so that both pieces have whole words */
			tx[(i + 1) % (TX + 1)].buf = b + JOIN_AT + 2;
			part[parts++] = first; part[parts++] = DESC_END | (most - first);
			joined++;
		} else part[parts++] = DESC_END | most;
	}
#ifdef EXPERIMENT
	mbox_share.resting += get(CLOCK) - since; since = get(CLOCK); reads = 1; mbox_share.transfers++; mbox_share.messages += n;
	if (n > BUNDLE) mbox_share.full++; else if (!mbox_bundles) mbox_share.other++; else if (i == tx_head) mbox_share.empty++; else if (tx_len[i] > most) mbox_share.longer++; else mbox_share.other++;
#endif
	((uint8_t *)tx[tx_ready].buf)[1] |= (n - 1) << 4;
	for (i = n = parts; i--;) tx[(tx_ready + i) % (TX + 1)].ctl = DESC_OWN | part[i];
	barrier();
	tx_ready = (tx_ready + n) % (TX + 1);
	put(MBOX_TX_CTL(0), MBOX_RESUME);
}
/* buffers that are free; idle: the host has fetched everything */
uint32_t mbox_free(void) { mbox_run(); return (tx_tail + TX - tx_head) % (TX + 1); }
uint32_t mbox_idle(void) { mbox_run(); return tx_tail == tx_head; }
/* nothing from the host */
uint32_t mbox_quiet(void)
{
	barrier();
	for (uint32_t b = 0; b < BOXES; b++) if (!(rx[b][rx_at[b]].ctl & DESC_OWN)) return 0;
	return 1;
}
/* a buffer for a message; waits for the host if all are full */
uint8_t *mbox_room(void)
{
	while ((tx_head + 1) % (TX + 1) == tx_tail) { mbox_run(); rest_watch(); mbox_full++; }
	tx[tx_head].buf = tx_buf[tx_head];		/* the hardware may have read only its end */
	return tx_buf[tx_head];
}
void mbox_joinable(uint32_t who, uint32_t packet) { join_next.who = who; join_next.packet = packet; }
void mbox_send(uint32_t len)
{
	tx_join[tx_head] = join_next; join_next.who = 0;
	if (((uint8_t *)tx[tx_head].buf)[1]) tx_join[tx_head].who = 0;		/* something of HTC is behind it */
	tx_len[tx_head] = (len + BLOCK - 1) & -BLOCK;			/* the host reads whole blocks */
	tx_head = (tx_head + 1) % (TX + 1);
	mbox_run();
}
