/* SPDX-License-Identifier: MIT */
/* usage: inject INTERFACE NAME [SECONDS [CHANNEL]]  - sends beacons of an open network NAME through a monitor interface, ten per second: any device in the room should list it. For testing */
#include <arpa/inet.h>
#include <net/if.h>
#include <netpacket/packet.h>
#include <net/ethernet.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
int main(int n, char **a)
{
	uint8_t f[256] = { 0, 0, 8, 0, 0, 0, 0, 0 }, *p = f + 8;		/* radiotap header without anything */
	const uint8_t me[6] = { 2, 0, 0, 0x71, 0x65, 0x74 }, rates[] = { 1, 4, 0x82, 0x84, 0x8b, 0x96 };
	int s = socket(PF_PACKET, SOCK_RAW, htons(ETH_P_ALL)), sent = 0, seconds = n > 3 ? atoi(a[3]) : 10, len;
	struct sockaddr_ll to = { .sll_family = AF_PACKET, .sll_protocol = htons(ETH_P_ALL) };
	if (n < 3 || strlen(a[2]) > 32) return fprintf(stderr, "usage: inject INTERFACE NAME [SECONDS [CHANNEL]]\n"), 1;
	if (s < 0 || !(to.sll_ifindex = if_nametoindex(a[1])) || bind(s, (void *)&to, sizeof to)) return perror(a[1]), 1;
	p[0] = 0x80; memset(p + 4, 0xff, 6); memcpy(p + 10, me, 6); memcpy(p + 16, me, 6);
	p[32] = 100; p[34] = 1;							/* interval, "I am an access point" */
	p += 36; *p++ = 0; *p++ = strlen(a[2]); memcpy(p, a[2], strlen(a[2])); p += strlen(a[2]);
	memcpy(p, rates, sizeof rates); p += sizeof rates;
	*p++ = 3; *p++ = 1; *p++ = n > 4 ? atoi(a[4]) : 6;
	len = p - f;
	for (int i = 0; i < 10 * seconds; i++) {
		f[8 + 22] = i << 4; f[8 + 23] = i >> 4;
		uint64_t time = i * 102400ull; memcpy(f + 8 + 24, &time, 8);
		if (send(s, f, len, 0) == len) sent++; else if (!i) perror("send");
		usleep(102400);
	}
	printf("%d sent\n", sent);
}
