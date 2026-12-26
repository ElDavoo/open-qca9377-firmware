/* SPDX-License-Identifier: MIT */
/* Receiving: a ring of buffers, the hardware fills them one after the other. */
#include "receive.h"
void rom_ring_setup(uint32_t, void *, uint32_t, uint32_t, const uint16_t *, uint32_t, uint32_t), rom_ring_frames(uint32_t, uint32_t), rom_ring_set(uint32_t, uint32_t);
void rom_ring_on(uint32_t), rom_rings_on(uint32_t), rom_receiver_on(void), *rom_alloc(uint32_t, uint32_t);
uint32_t rom_ring_get(uint32_t);
enum { FILTER = 0x1803c, DIAG = 0x18048, DIAG_NO_RECEIVE = 1 << 5, DIAG_ABORT = 1 << 25, MULTICAST_LOW = 0x18040, MULTICAST_HIGH = 0x18044, ALL_FRAMES = 0x3f03ff, OWN_MASK = 0x180e0 };
#define WORD(part) (__builtin_offsetof(struct rx, part) / 4)
static struct rx *buffers[RX_BUFFERS], *memory;
static uint32_t next;
/* What goes into the first byte of the CCMP nonce of management frames (IEEE 802.11, 12.5.3.3.4: bit 4). After a reset it is 0x0f, and nothing can be decrypted. As AR_PCU_MISC_MODE2_MGMT_QOS in ath9k */
enum { MODE2 = 0x18344, MANAGEMENT = 0xff00, MANAGEMENT_NONCE = 0x1000 };
uint32_t receive_start(uint32_t filter)
{
	static const uint16_t offsets[10] = { WORD(attention), WORD(fragments), WORD(packet_start), WORD(packet_end), WORD(frame_start), WORD(frame_end),
		WORD(radio_start), WORD(radio_end), WORD(head), WORD(data) };
	if (!memory && !(memory = rom_alloc(0, sizeof(struct rx) * RX_BUFFERS))) return 0;
	for (uint32_t i = 0; i < RX_BUFFERS; i++) { buffers[i] = &memory[i]; memory[i].attention = 0; }
	rom_ring_setup(0, buffers, RX_BUFFERS, sizeof(struct rx) / 4, offsets, 8, 0);
	rom_ring_frames(0, ALL_FRAMES); rom_ring_frames(1, 0); rom_ring_frames(2, 0); rom_ring_frames(3, 0);
	next = rom_ring_get(0) % RX_BUFFERS;
	rom_ring_set(0, (next + RX_BUFFERS - 1) % RX_BUFFERS);
	rom_ring_on(0);
	put(MODE2, (get(MODE2) & ~MANAGEMENT) | MANAGEMENT_NONCE);
	put(FILTER, filter); put(MULTICAST_LOW, ~0u); put(MULTICAST_HIGH, ~0u);
	put(DIAG, get(DIAG) & ~(DIAG_NO_RECEIVE | DIAG_ABORT));
	rom_receiver_on(); rom_rings_on(1);
	return (uint32_t)memory;
}
void receive_filter(uint32_t filter) { put(FILTER, filter); }
struct rx *receive_next(void) { return next == rom_ring_get(0) ? 0 : buffers[next]; }
uint32_t receive_waiting(void) { return (rom_ring_get(0) + RX_BUFFERS - next) % RX_BUFFERS; }
void receive_done(void)
{
	buffers[next]->attention = 0;
	rom_ring_set(0, next);
	next = (next + 1) % RX_BUFFERS;
}
void receive_stop(void)
{
	put(DIAG, get(DIAG) | DIAG_NO_RECEIVE);
	rom_ring_frames(0, 0);
}
