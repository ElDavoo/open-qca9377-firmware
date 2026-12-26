/* SPDX-License-Identifier: MIT */
#ifndef WAKE_H
#define WAKE_H
#include <stdint.h>
/* The host sleeps and stays connected (WoWLAN, see wake.c). The numbers of the events and reasons are the host's */
enum { WAKE_NO_BEACONS = 0, WAKE_DEAUTH = 2, WAKE_KEY = 4, WAKE_DISASSOC = 8, WAKE_PATTERN = 9, WAKE_CHANNEL = 10, WAKE_ROUTER = 15 };
enum { BECAUSE_NO_BEACONS = 1, BECAUSE_DEAUTH = 3, BECAUSE_DISASSOC, BECAUSE_KEY, BECAUSE_LOGIN = 7, BECAUSE_PATTERN = 9, BECAUSE_CHANNEL = 13, BECAUSE_ROUTER = 18 };
enum { WAKE_V4 = 4, WAKE_V6 = 10 };
void wake_events(uint32_t vdev, uint32_t add, uint32_t bits);
void wake_router_every(uint32_t seconds);				/* router advertisements wake the host at most so often */
void wake_no_addresses(uint32_t vdev);
void wake_address(uint32_t version, const uint8_t *address);		/* 4 or 6; the host's addresses, for which we answer */
void wake_keys(uint32_t vdev, const uint8_t *kek, const uint8_t *kck, uint64_t replay);	/* kek 0: none */
void wake_status(uint32_t *renewed, uint64_t *replay);
void wake_sleep(void);							/* the host wants to sleep */
void wake_here(void);							/* something came from the host */
uint32_t wake_reason(void);						/* why we woke it, for the event */
uint32_t wake_asleep(void);
void wake_host(uint32_t event, uint32_t reason);
/* a frame came while the host sleeps; 1: the host should get it, and is being woken */
uint32_t wake_data(uint32_t vdev, const uint8_t *frame, uint32_t head, uint32_t len);
uint32_t wake_management(uint32_t vdev, const uint8_t *frame, uint32_t len);
uint32_t wake_run(void);						/* again and again. Result: how long the processor may rest, in microseconds */
#endif
