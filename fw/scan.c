/* SPDX-License-Identifier: MIT */
/*
 * Looking for networks: the host sends a list of channels, we listen on each of them for a while and pass on every beacon and every answer to a probe.
 * Only listening so far, nothing is sent: so a channel needs longer than the usual distance of 102 ms between two beacons, whatever the host asks for.
 */
#include "fw.h"
#include "radio.h"
#include "receive.h"
#include "station.h"
enum { CLOCK = 0x1054, CHANNELS = 64, SHORTEST = 110, FILTER = 0x180217 };	/* clock in microseconds; frames for all, beacons */
enum { STARTED = 1, COMPLETED = 2, FOREIGN_CHANNEL = 8, START_FAILED = 64 };
enum { REASON_COMPLETED = 0, REASON_CANCELLED = 1, REASON_FAILED = 4 };
enum { BAD = 1u << 30, DONE = 1u << 31, LENGTH = 0x3fff, CHECKSUM = 4, BEACON = 0x80, PROBE_ANSWER = 0x50 };
static struct { uint32_t id, request, vdev, dwell, count, at, until, on; uint16_t channel[CHANNELS]; } scan;
struct { uint32_t scans, channels, frames, bad, passed; } scan_counts;

static void tell(uint32_t event, uint32_t reason, uint32_t mhz) { wmi_scan_event(event, reason, mhz, scan.request, scan.id, scan.vdev); }
static void finish(uint32_t event, uint32_t reason) { scan.on = 0; receive_stop(); station_return(); tell(event, reason, 0); }
static uint32_t listen(void)
{
	uint32_t mhz = scan.channel[scan.at];
	if (!radio_tune(mhz) || !receive_start(FILTER)) return 0;
	scan_counts.channels++;
	scan.until = get(CLOCK) + scan.dwell * 1000;
	tell(FOREIGN_CHANNEL, REASON_COMPLETED, mhz);
	return 1;
}
void scan_start(uint32_t id, uint32_t request, uint32_t vdev, uint32_t dwell, const uint8_t *channels, uint32_t count)
{
	if (scan.on) finish(COMPLETED, REASON_CANCELLED);
	scan.id = id; scan.request = request; scan.vdev = vdev; scan.dwell = dwell < SHORTEST ? SHORTEST : dwell; scan.at = 0;
	scan.count = count < CHANNELS ? count : CHANNELS;
	for (uint32_t i = 0; i < scan.count; i++) scan.channel[i] = get32(channels + 4 * i);
	scan_counts.scans++;
	tell(STARTED, REASON_COMPLETED, 0);
	station_leave();
	scan.on = 1;
	if (!scan.count) finish(COMPLETED, REASON_COMPLETED);
	else if (!listen()) finish(START_FAILED, REASON_FAILED);
}
uint32_t scan_on(void) { return scan.on; }
void scan_stop(void) { if (scan.on) finish(COMPLETED, REASON_CANCELLED); }
/* called again and again by the main loop */
void scan_run(void)
{
	struct rx *r;
	if (!scan.on) return;
	if ((r = receive_next())) {
		uint32_t len = r->packet_start[0] & LENGTH, type = r->head[0];
		scan_counts.frames++;
		if (r->attention & BAD || !(r->attention & DONE)) scan_counts.bad++;
		else if ((type == BEACON || type == PROBE_ANSWER) && len > 36 + CHECKSUM && len <= sizeof r->data) {
			wmi_management(r->data, len - CHECKSUM, radio_number(scan.channel[scan.at]), r->radio_start[4] & 0xff);
			scan_counts.passed++;
		}
		receive_done();
	}
	if ((int32_t)(get(CLOCK) - scan.until) < 0) return;
	if (++scan.at == scan.count) finish(COMPLETED, REASON_COMPLETED);
	else if (!listen()) finish(COMPLETED, REASON_FAILED);
}
