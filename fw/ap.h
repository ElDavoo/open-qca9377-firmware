/* SPDX-License-Identifier: MIT */
#ifndef AP_H
#define AP_H
#include <stdint.h>
void ap_network(uint32_t vdev, uint32_t interval, uint32_t dtim, uint32_t flags, const uint8_t *ssid, uint32_t len);	/* interval in 1024 us; flags 1: does not answer everybody */
void ap_beacon(uint32_t vdev, const uint8_t *frame, uint32_t len, uint32_t tim);	/* templates */
void ap_answer(uint32_t vdev, const uint8_t *frame, uint32_t len);
void ap_up(uint32_t vdev);
void ap_down(uint32_t vdev);
uint32_t ap_on(void);
void ap_run(void);
uint32_t ap_wait(void);
uint32_t ap_request(const uint8_t *frame, uint32_t len);
enum { TIM_BYTES = 4 };				/* stations 1 to 31 */
#endif
