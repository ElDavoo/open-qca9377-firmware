/* SPDX-License-Identifier: MIT */
/*
 * Two packets put together in fw/mbox.c, without the chip: this file plays the hardware, the driver ath10k_sdio (bundles, all with the length of the first) and Linux taking an A-MSDU apart.
 * Every packet has to come out once, whole and in order, whatever lies between them.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define get chip_get
#define put chip_put
#include "../fw/mbox.c"
#undef get
#undef put
static uint32_t now, at, sent, seen, joins, singles, others, bundles;
static uint8_t last_other;
uint32_t chip_get(uint32_t a) { (void)a; return now += 7; }
void chip_put(uint32_t a, uint32_t v) { (void)a; (void)v; }
static void host(void);
void rest_watch(void) { now += 3000; if (held) mbox_hold(0); host(); }	/* all buffers full: the host wakes up */
#define CHECK(x) do { if (!(x)) { printf("join: line %d, packet %u: %s\n", __LINE__, seen, #x); exit(1); } } while (0)
static uint32_t length(uint32_t n) { return 1001 + (n * 2654435761u >> 16) % 500; }
static uint8_t content(uint32_t n, uint32_t i) { return n * 31 + i * 7 + (i >> 8); }
static void packet(const uint8_t *p, uint32_t len)
{
	CHECK(len == length(seen));
	for (uint32_t i = 0; i < len; i++) CHECK(p[i] == content(seen, i));
	seen++;
}
static void message(uint8_t *m, uint32_t room)
{
	uint32_t len = get16(m + 2), left, off = JOIN_AT, parts = 0;
	CHECK(len + 8 <= room);
	if (m[8] == 2) { others++; CHECK(m[9] == (uint8_t)(last_other + 1)); last_other = m[9]; return; }
	left = len + 8 - JOIN_AT;
	while (left > 14) {
		uint32_t n = m[off + 12] << 8 | m[off + 13], whole = 14 + n, fill = -whole & 3;
		CHECK(whole <= left);
		packet(m + off + 14, n); parts++;
		if (left <= whole + fill) { left = 0; break; }
		off += whole + fill; left -= whole + fill;
	}
	CHECK(!left && parts);
	CHECK(get32(m + NUMBER_AT) == seen);			/* the number of the last one */
	if (parts == 2) joins++; else singles++;
}
/* fetches a whole bundle, as the driver does */
static void host(void)
{
	static uint8_t all[1 << 17];
	uint32_t n = 0, most, len = 0, more;
	while (tx[at].ctl & DESC_OWN) {
		uint32_t bytes = DESC_LEN(tx[at].ctl), end = tx[at].ctl & DESC_END;
		CHECK(!((uintptr_t)tx[at].buf & 3) && bytes && (end || !(bytes & 3)));
		CHECK((uint8_t *)tx[at].buf + bytes <= (uint8_t *)tx_buf + sizeof tx_buf && n + bytes <= sizeof all);
		memcpy(all + n, tx[at].buf, bytes); n += bytes;
		tx[at].ctl = 0; at = (at + 1) % (TX + 1);
	}
	if (!n) return;
	bundles++;
	most = (get16(all + 2) + 8 + BLOCK - 1) & -BLOCK; more = all[1] >> 4;
	CHECK(most <= 4096 && (more + 1) * most <= MOST_AT_ONCE);
	for (uint32_t i = 0; i <= more; i++, len += most) { CHECK(all[len] == all[0]); all[len + 1] &= 15; message(all + len, most); }
	CHECK(len == n);
}
int main(void)
{
	uint32_t other = 0;
	mbox_bundles = 1;
	for (uint32_t i = 0; i <= TX; i++) { tx[i].buf = tx_buf[i]; tx[i].next = &tx[(i + 1) % (TX + 1)]; }
	srand(1);
	while (sent < 300000) {
		uint8_t *m = mbox_room();
		uint32_t kind = rand() % 16;
		memset(m, 0, JOIN_AT);
		if (!kind) {						/* something else in between, now and then of another endpoint */
			m[0] = rand() % 4 ? 2 : 1; m[8] = 2; m[9] = ++other; put16(m + 2, 20);
			mbox_send(28);
		} else {
			uint32_t n = length(sent);
			m[0] = 2; m[8] = 1; put16(m + 2, JOIN_AT - 8 + 14 + n); put32(m + NUMBER_AT, sent + 1);
			m[JOIN_AT + 12] = n >> 8; m[JOIN_AT + 13] = n;
			for (uint32_t i = 0; i < n; i++) m[JOIN_AT + 14 + i] = content(sent, i);
			if (kind != 1) mbox_joinable(1 + (sent >> 6 & 1), 14 + n);	/* two stations in turns; some must stay alone */
			sent++;
			mbox_send(JOIN_AT + 14 + n);
		}
		if (rand() % 1000 == 0) mbox_hold(1);
		if (held && rand() % 8 == 0) mbox_hold(0);
		if (rand() % 12 == 0) { now += 3000; host(); mbox_run(); }
	}
	mbox_hold(0);
	for (uint32_t i = 0; i < 100; i++) { now += 3000; host(); mbox_run(); }
	CHECK(seen == sent && last_other == (uint8_t)other && mbox_idle());
	printf("join: %u packets, %u in pairs, %u alone, %u other messages, %u transfers\n", seen, 2 * joins, singles, others, bundles);
	return !joins || !singles;
}
