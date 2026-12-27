/* SPDX-License-Identifier: MIT */
/*
 * Looking for networks: the host sends a list of channels. On each of them we listen for a while and pass on every beacon and every answer. Where the law allows to send first (the host's list
 * of channels says so), we ask: once for everybody and once for each name that the host looks for, which is the only way to find networks that hide theirs. Then a short time is enough,
 * elsewhere it has to be longer than the usual distance of 102 ms between two beacons.
 * With a connection we go back to its channel after each one, so that it hardly notices. The access point keeps its frames for us meanwhile.
 */
#include "fw.h"
#include "radio.h"
#include "receive.h"
#include "transmit.h"
#include "station.h"
enum { CLOCK = 0x1054, CHANNELS = 64, NAMES = 16, ELEMENTS = 512, SHORTEST = 110, SHORTEST_ACTIVE = 30, REST = 50, ASK_AGAIN = 20000, FILTER = 0x180217 };	/* clock in microseconds; frames for us and all, beacons */
enum { STARTED = 1, COMPLETED = 2, FOREIGN_CHANNEL = 8, START_FAILED = 64 };
enum { REASON_COMPLETED = 0, REASON_CANCELLED = 1, REASON_FAILED = 4 };
enum { BAD = 1u << 30, DONE = 1u << 31, LENGTH = 0x3fff, CHECKSUM = 4, BEACON = 0x80, PROBE_ANSWER = 0x50, REQUEST = 0x40, ACTION = 0xd0, REQUESTS = 0x189cbf };	/* the last one: filter; bit 7 alone does not let them through */
enum { SENT_FOR = 0x180ec, HEARD_FOR = 0x180f0, BUSY_FOR = 0x180f4, CYCLES = 0x180f8, NOISE = 0x19e1c };	/* counters with 88 MHz */
enum { LISTEN_ONLY = 1 << 7, RADAR = 1 << 10 };			/* flags of a channel */
static struct { struct scan_order o; uint32_t at, until, latest, busy, asked, on, away; uint16_t channel[CHANNELS]; uint8_t name[NAMES][33], elements[ELEMENTS], mac[6]; } scan;
static struct { uint16_t mhz, flags; uint8_t dbm, gain; } law[CHANNELS];
static uint32_t laws;
struct { uint32_t scans, channels, frames, bad, passed, asked, tuning, away, sent, there, requests; } scan_counts;	/* tuning, away: microseconds, the longest time */

/* what is allowed on a channel; the list comes again after each change of the country */
void scan_law(uint32_t at, uint32_t mhz, uint32_t flags, uint32_t dbm, uint32_t gain)
{
	if (at >= CHANNELS) return;
	law[at].mhz = mhz; law[at].flags = flags; law[at].dbm = dbm; law[at].gain = gain; laws = at + 1;
}
static void tell(uint32_t event, uint32_t reason, uint32_t mhz) { if (!(scan.o.flags & SCAN_OWN)) wmi_scan_event(event, reason, mhz, scan.o.request, scan.o.id, scan.o.vdev); }
/* time and how much of it the channel was busy; the host takes the difference of begin and end */
static void statistics(uint32_t end)
{
	int32_t noise = (int32_t)(get(NOISE) << 3) >> 23;
	if (scan.o.flags & SCAN_OWN) return;
	wmi_channel_info(scan.channel[scan.at], end, noise, get(BUSY_FOR), get(CYCLES));
}
static uint32_t random(void)
{
	static uint32_t s;
	s ^= cycles() ^ get(CLOCK) << 7 ^ get(HEARD_FOR) ^ get(BUSY_FOR) << 16;
	s ^= s << 13; s ^= s >> 17; s ^= s << 5;
	return s;
}
/* a request for one name or (length 0) for all */
static void ask(const uint8_t *name, uint32_t mhz)
{
	static uint8_t f[24 + 34 + ELEMENTS] __attribute__((aligned(4)));
	static uint32_t number;
	uint32_t n = 24, ok, len = name ? name[0] : 0;
	rom_memset(f, 0, 24);
	f[0] = 0x40;
	for (uint32_t i = 0; i < 6; i++) { f[4 + i] = f[16 + i] = 0xff; f[10 + i] = scan.mac[i]; }
	f[22] = number << 4; f[23] = number++ >> 4;
	f[n++] = 0; f[n++] = len;
	for (uint32_t i = 0; i < len; i++) f[n++] = name[1 + i];
	for (uint32_t i = 0; i < scan.o.elements; i++) f[n++] = scan.elements[i];
	transmit(f, n, mhz < 3000 ? RATE_1M : RATE_6M, &ok);
	scan_counts.asked++;
}
static void ask_all(void)
{
	uint32_t mhz = scan.channel[scan.at], all = 0;
	for (uint32_t i = 0; i < scan.o.names; i++) { ask(scan.name[i], mhz); all |= !scan.name[i][0]; }
	if (!all && scan.o.flags & SCAN_ASK_ALL) ask(0, mhz);
	scan.asked++;
}
static void home(void)
{
	if (!scan.away) return;
	statistics(1);
	receive_stop();
	scan.away = 0;
	station_return();
}
/* one channel, only listening, and requests of others are not to be left out */
static uint32_t being_there(void) { return (scan.o.flags & (SCAN_NO_REQUESTS | SCAN_LISTEN_ONLY | SCAN_OWN)) == SCAN_LISTEN_ONLY && scan.o.channels == 1; }
static void finish(uint32_t event, uint32_t reason) { scan.on = 0; home(); tell(event, reason, 0); if (scan.o.flags & SCAN_OWN) seek_done(reason == REASON_COMPLETED); }
static uint32_t leave(void)
{
	uint32_t mhz = scan.channel[scan.at], from = get(CLOCK), may = 0, i;
	if (!scan.away) station_leave();
	scan.away = 1; scan.asked = 0;
	for (i = 0; i < laws && law[i].mhz != mhz; i++) ;
	radio_allowed(i < laws ? law[i].dbm : 0, i < laws ? law[i].gain : 0);
	if (!radio_tune(mhz)) return 0;
	radio_address(scan.mac, (const uint8_t *)"\0\0\0\0\0", 0, (const uint8_t *)"\377\377\377\377\377\377");
	if (!receive_start(FILTER | (being_there() ? REQUESTS : 0))) return 0;
	transmit_start();
	if (get(CLOCK) - from > scan_counts.tuning) scan_counts.tuning = get(CLOCK) - from;
	scan_counts.channels++; scan_counts.there += being_there();
	statistics(0);
	tell(FOREIGN_CHANNEL, REASON_COMPLETED, mhz);
	may = !(scan.o.flags & SCAN_LISTEN_ONLY) && i < laws && !(law[i].flags & (LISTEN_ONLY | RADAR)) && (scan.o.names || scan.o.flags & SCAN_OWN);
	if (may) ask_all(); else scan.asked = 2;
	i = may ? scan.o.active : scan.o.passive;
	if (i < (may ? SHORTEST_ACTIVE : SHORTEST)) i = may ? SHORTEST_ACTIVE : SHORTEST;
	scan.until = get(CLOCK) + i * 1000;
	return 1;
}
/* channels: 4 bytes each. names: 36 bytes each, length first */
void scan_start(const struct scan_order *o, const uint8_t *channels, uint32_t count, const uint8_t *names, const uint8_t *elements)
{
	static const uint8_t ordinary[] = { 1, 8, 0x8c, 0x12, 0x98, 0x24, 0xb0, 0x48, 0x60, 0x6c };		/* rates, if the host has never searched */
	if (scan.on) finish(COMPLETED, REASON_CANCELLED);
	uint32_t before = scan.o.elements;
	scan.o = *o; scan.at = 0;
	if (scan.o.names > NAMES) scan.o.names = NAMES;
	if (scan.o.elements > ELEMENTS) scan.o.elements = 0;
	scan.o.channels = count < CHANNELS ? count : CHANNELS;
	for (uint32_t i = 0; i < scan.o.channels; i++) scan.channel[i] = get32(channels + 4 * i);
	for (uint32_t i = 0; i < scan.o.names; i++) {
		uint32_t n = get32(names + 36 * i);
		scan.name[i][0] = n > 32 ? 32 : n;
		for (uint32_t j = 0; j < 32; j++) scan.name[i][1 + j] = names[36 * i + 4 + j];
	}
	if (scan.o.flags & SCAN_OWN) { scan.o.elements = before; if (!before) { elements = ordinary; scan.o.elements = sizeof ordinary; } }	/* otherwise those of the last one */
	if (elements) for (uint32_t i = 0; i < scan.o.elements; i++) scan.elements[i] = elements[i];
	/* the host may want another address for the requests, partly or completely made up; the hardware then acknowledges the answers to that one */
	for (uint32_t i = 0; i < 6; i++) scan.mac[i] = scan.o.flags & SCAN_OTHER_ADDRESS ? (o->mac[i] & o->mask[i]) | (random() >> 11 & ~o->mask[i]) : station_mac(o->vdev)[i];
	scan_counts.scans++;
	tell(STARTED, REASON_COMPLETED, 0);
	scan.on = 1;
	if (!scan.o.channels) finish(COMPLETED, REASON_COMPLETED);
	else if (!leave()) finish(START_FAILED, REASON_FAILED);
}
uint32_t scan_on(void) { return scan.on; }
/*
 * Being on a channel for a while (ath10k: remain on channel; Wi-Fi Direct needs it to be found and to agree with others): a search of one channel that also passes on the requests of others and
 * what is meant for us, and where the host sends frames meanwhile.
 */
uint32_t scan_send(uint32_t vdev, uint8_t *f, uint32_t len, uint32_t *result)
{
	static uint16_t number;
	uint32_t i;
	if (!scan.on || !scan.away || !being_there() || vdev != scan.o.vdev || (f[0] & 0xc)) return 0;
	for (i = 0; i < laws && law[i].mhz != scan.channel[scan.at]; i++) ;
	*result = 1;
	if (i == laws || law[i].flags & (LISTEN_ONLY | RADAR) || len < 24) return 1;
	f[22] = ++number << 4; f[23] = number >> 4;
	uint32_t s = transmit_with(f, len, RATE_6M, radio_power(RATE_6M));		/* Wi-Fi Direct never uses the rates of 802.11b */
	*result = s && (f[4] & 1 || transmit_heard()) ? 0 : 2;
	scan_counts.sent++;
	return 1;
}
uint32_t scan_away(void) { return scan.away; }
void scan_stop(void) { if (scan.on) finish(COMPLETED, REASON_CANCELLED); }
static uint32_t for_us(const struct rx *r, uint32_t len)
{
	const uint8_t *f = r->data;
	if (len < 24 + CHECKSUM || len > sizeof r->data || f[0] & 0xc) return 0;
	scan_counts.requests += f[0] == REQUEST;
	if (f[0] == ACTION && f[4] & 1) return 1;			/* for everybody: Wi-Fi Aware announces services like that */
	for (uint32_t i = 0; i < 6; i++) if (f[4 + i] != scan.mac[i]) return f[0] == REQUEST;
	return 1;
}
/* called again and again by the main loop */
void scan_run(void)
{
	struct rx *r;
	uint32_t now;
	if (!scan.on) return;
	now = get(CLOCK);
	if (!scan.away) {						/* back on our channel for a while: longer if there is something to do */
		if ((int32_t)(now - scan.until) < 0) return;
		if (station_traffic() != scan.busy && (int32_t)(now - scan.latest) < 0) { scan.busy = station_traffic(); scan.until = now + 10000; return; }
		if (!leave()) finish(COMPLETED, REASON_FAILED);
		return;
	}
	if ((r = receive_next())) {
		uint32_t len = r->packet_start[0] & LENGTH, type = r->head[0];
		scan_counts.frames++;
		if (r->attention & BAD || !(r->attention & DONE)) scan_counts.bad++;
		else if (((type == BEACON || type == PROBE_ANSWER) && len > 36 + CHECKSUM && len <= sizeof r->data) || (being_there() && for_us(r, len))) {
			(scan.o.flags & SCAN_OWN ? seek_frame : wmi_management)(r->data, len - CHECKSUM, radio_number(scan.channel[scan.at]), radio_strength(r->radio_start[4] & 0xff, 0));
			scan_counts.passed++;
		}
		receive_done();
	}
	if (scan.asked == 1 && (int32_t)(now - (scan.until - ASK_AGAIN)) > 0) ask_all();
	if ((int32_t)(now - scan.until) < 0) return;
	if (scan.at + 1 == scan.o.channels) { finish(COMPLETED, REASON_COMPLETED); return; }
	if (station_home()) {
		home();
		scan.at++;
		scan.busy = station_traffic(); now = get(CLOCK);
		scan.until = now + (scan.o.rest < REST ? REST : scan.o.rest) * 1000; scan.latest = now + scan.o.most_rest * 1000;
	} else {
		statistics(1); scan.at++;
		if (!leave()) finish(COMPLETED, REASON_FAILED);
	}
}
