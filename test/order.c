/* SPDX-License-Identifier: MIT */
/*
 * in_order() of fw/station.c: some frames go to Linux directly, past its sorting. This file plays an access point (bundles of up to 64, frames that get lost and are repeated, some given up, pauses) and Linux:
 * its window for sorting, the block ack request, the check of the packet number. Nothing may come out twice or in the wrong order, and what arrived may only be missing if Linux alone would have lost it too.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
enum { CLOCK = 0 };
struct order { uint16_t next; uint8_t known, direct, n, ready; uint16_t told; uint32_t since, told_at; uint64_t ahead, highest; };
static struct peer { struct order order; } peers[1];
static uint32_t now, window;
static uint32_t get(uint32_t a) { (void)a; return now; }
static void htt_position(uint32_t peer, const uint8_t *f, uint32_t next);
#include "order.h"
#define CHECK(x) do { if (!(x)) { printf("order: line %d, window %u, frame %u: %s\n", __LINE__, window, last, #x); exit(1); } } while (0)
/* Linux: frames are known by their whole number, on the air there are only 12 bits of it. Packet number = whole number + 1 here, they are encrypted in this order */
static uint32_t kept[256], head, last, out, early;
static uint64_t replay;
static void up(uint32_t whole) { if (whole + 1 <= replay) { early++; return; } CHECK(!last || whole > last); last = whole; replay = whole + 1; out++; }
static void forward(uint32_t to) { while (((to - head) & 0xfff) && ((to - head) & 0xfff) < 2048) { uint32_t *k = &kept[head % window]; if (*k) { up(*k); *k = 0; } head = (head + 1) & 0xfff; } }
static void htt_position(uint32_t peer, const uint8_t *f, uint32_t next) { (void)peer; (void)f; forward(next); }
static void sorted(uint32_t whole)
{
	uint32_t n = whole & 0xfff;
	if (((n - head) & 0xfff) >= 2048) return;			/* old */
	if (((n - head) & 0xfff) >= window) forward((n - window + 1) & 0xfff);
	if (kept[n % window]) return;					/* twice */
	kept[n % window] = whole;
	while (kept[head % window]) { up(kept[head % window]); kept[head % window] = 0; head = (head + 1) & 0xfff; }
}
int main(void)
{
	for (uint32_t seed = 0; seed < 60; seed++) {
		static uint8_t arrived[400000];
		uint32_t first = 1, next = 1, lose = seed % 6 * 8, never = seed % 5 ? 0 : 3, came = 0;
		static const uint32_t windows[3] = { 64, 32, 256 };
		srand(seed); window = windows[seed % 3];
		memset(peers, 0, sizeof peers); memset(kept, 0, sizeof kept); memset(arrived, 0, sizeof arrived); memset(&order_counts, 0, sizeof order_counts);
		head = 1; last = out = early = 0; replay = 0;
		while (first < 300000) {
			uint32_t most = window < 64 ? window : 64, end = first + 1 + rand() % most;
			if (end > next) next = end;
			for (uint32_t w = first; w < next; w++) {
				uint8_t f[32] = { 0x88, 2 };
				uint32_t again = arrived[w] && rand() % 50 == 0;	/* our answer was lost: it comes twice */
				if (arrived[w] && !again) continue;
				if (!arrived[w] && (uint32_t)(rand() % 256) < lose) { if ((uint32_t)(rand() % 64) < never) arrived[w] = 2; continue; }
				if (arrived[w] == 2) continue;
				if (!arrived[w]) came++;
				arrived[w] = 1; now += 100;
				uint32_t how = in_order(&peers[0], f, (w & 0xfff) << 4, w + 1);
				if (how == 1) up(w); else if (!how) sorted(w);
			}
			uint32_t before = first;
			while (first < next && arrived[first]) first++;
			for (uint32_t w = before; w < first; w++) if (arrived[w] == 2) { forward(first & 0xfff); break; }	/* given up: the access point says where it is */
			if (rand() % 300 == 0) now += rand() % 2000000;
		}
		forward(next & 0xfff); forward((next + window) & 0xfff);
		if (came - out > came / 200 || (!never && came != out)) { printf("order: seed %u, window %u: %u came, %u went on, %u too early\n", seed, window, came, out, early); return 1; }
		if (seed < 6) printf("order: window %3u, %2u%% lost%s: %u came, %u went on; %u directly, %u gaps\n", window, lose * 100 / 256, never ? ", some for ever" : "", came, out, order_counts.direct, order_counts.gaps);
		CHECK(order_counts.direct);
	}
	return 0;
}
