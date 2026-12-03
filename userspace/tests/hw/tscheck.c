// SPDX-License-Identifier: GPL-2.0
/*
 * tscheck - fast MPEG-TS continuity validator.
 *
 * Reads 188-byte packets from stdin and checks sync bytes and per-PID
 * continuity counters. Prints one summary and exits non-zero on any error.
 * Made for multi-hour soaks where a Python validator would be too slow.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PID 8192
#define PKT 188

int main(void)
{
	static unsigned char buf[PKT * 1000 + PKT];
	static int last[MAX_PID];
	size_t have = 0;
	uint64_t packets = 0, sync = 0, ccerr = 0;

	memset(last, -1, sizeof(last));
	for (;;) {
		size_t n = fread(buf + have, 1, sizeof(buf) - have, stdin);
		size_t off = 0;

		if (n == 0)
			break;
		have += n;
		while (have - off >= PKT) {
			unsigned char *p = buf + off;
			unsigned pid, cc, afc;
			int has_payload;

			off += PKT;
			if (p[0] != 0x47) {
				sync++;
				continue;
			}
			pid = ((p[1] & 0x1f) << 8) | p[2];
			cc = p[3] & 0xf;
			afc = (p[3] >> 4) & 3;
			has_payload = (afc == 1 || afc == 3);
			if (pid < MAX_PID && last[pid] >= 0) {
				int discontinuity = afc >= 2 && p[4] > 0 &&
						    (p[5] & 0x80);

				if (!discontinuity) {
					unsigned expect = has_payload ?
						((unsigned)last[pid] + 1) & 0xf :
						(unsigned)last[pid];

					if (cc != expect &&
					    !(has_payload &&
					      cc == (unsigned)last[pid]))
						ccerr++;
				}
			}
			if (pid < MAX_PID)
				last[pid] = (int)cc;
			packets++;
		}
		memmove(buf, buf + off, have - off);
		have -= off;
	}
	printf("packets=%llu sync=%llu cc=%llu\n",
	       (unsigned long long)packets, (unsigned long long)sync,
	       (unsigned long long)ccerr);
	return (sync || ccerr) ? 1 : 0;
}
