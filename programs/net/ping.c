/* PING - ICMP echo (API 8: net_resolve, net_ping).
 * PING host [-n count] [-l size] [-w timeout_ms] [-t]   Esc or Ctrl+C stops. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "p4dos.h"

#define API p4dos_api

static void ipstr(uint32_t ip, char *s)
{
	sprintf(s, "%lu.%lu.%lu.%lu", (unsigned long)(ip >> 24), (unsigned long)(ip >> 16 & 255),
	        (unsigned long)(ip >> 8 & 255), (unsigned long)(ip & 255));
}

static int stop_key(void)
{
	while (API->con_kbhit()) {
		const int k = API->con_getkey();
		if (k == P4DOS_KEY_ESC || k == 3)
			return 1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	const char *host = NULL;
	int count = 4, size = 32, timeout = 2000, forever = 0;
	for (int i = 1; i < argc; i++) {
		if (!strcasecmp(argv[i], "-t"))
			forever = 1;
		else if (!strcasecmp(argv[i], "-n") && i + 1 < argc)
			count = atoi(argv[++i]);
		else if (!strcasecmp(argv[i], "-l") && i + 1 < argc)
			size = atoi(argv[++i]);
		else if (!strcasecmp(argv[i], "-w") && i + 1 < argc)
			timeout = atoi(argv[++i]);
		else if (argv[i][0] != '-')
			host = argv[i];
	}
	if (!host) {
		printf("Usage: PING host [-n count] [-l size] [-w timeout_ms] [-t]\n"
		       "  -n  echoes to send (4)     -l  data bytes (32, up to 1400)\n"
		       "  -w  wait for each reply    -t  until Esc or Ctrl+C\n");
		return 1;
	}
	if (API->version < 8) {
		printf("PING needs P4-DOS API 8\n");
		return 1;
	}
	if (size < 0) size = 0;
	if (size > 1400) size = 1400;
	uint32_t ip;
	int r = API->net_resolve(host, &ip);
	if (r < 0) {
		printf("Ping request could not find host %s: %s\n", host, API->strerror(-r));
		return 1;
	}
	char ips[16];
	ipstr(ip, ips);
	if (strcmp(ips, host))
		printf("\nPinging %s [%s] with %d bytes of data:\n", host, ips, size);
	else
		printf("\nPinging %s with %d bytes of data:\n", ips, size);

	int sent = 0, got = 0;
	uint32_t tmin = 0xFFFFFFFF, tmax = 0, tsum = 0;
	for (int seq = 1; forever || seq <= count; seq++) {
		const uint32_t t0 = API->time_ms();
		p4dos_ping_t p = { .size = sizeof(p) };
		r = API->net_ping(ip, seq, size, timeout, &p);
		sent++;
		if (r == 0) {
			got++;
			const uint32_t ms = p.rtt_us / 1000;
			char from[16];
			ipstr(p.ip, from);
			if (p.rtt_us < 1000)
				printf("Reply from %s: bytes=%lu time<1ms TTL=%lu\n", from, (unsigned long)p.bytes, (unsigned long)p.ttl);
			else
				printf("Reply from %s: bytes=%lu time=%lums TTL=%lu\n", from, (unsigned long)p.bytes, (unsigned long)ms, (unsigned long)p.ttl);
			if (ms < tmin) tmin = ms;
			if (ms > tmax) tmax = ms;
			tsum += ms;
		} else if (r == -P4DOS_ETIMEDOUT) {
			printf("Request timed out.\n");
		} else if (r == -P4DOS_EHOSTUNREACH) {
			char from[16];
			ipstr(p.ip, from);
			printf("Reply from %s: Destination host unreachable.\n", from);
		} else if (r == -P4DOS_EINTR) {
			sent--;
			break;
		} else {
			printf("PING: %s\n", API->strerror(-r));
			break;
		}
		if (!forever && seq == count)
			break;
		/* one a second; a key stops */
		int stop = 0;
		while (API->time_ms() - t0 < 1000 && !(stop = stop_key()))
			API->delay_ms(20);
		if (stop)
			break;
	}
	printf("\nPing statistics for %s:\n", ips);
	printf("    Packets: Sent = %d, Received = %d, Lost = %d (%d%% loss),\n", sent, got, sent - got,
	       sent ? (sent - got) * 100 / sent : 0);
	if (got)
		printf("Approximate round trip times in milli-seconds:\n"
		       "    Minimum = %lums, Maximum = %lums, Average = %lums\n",
		       (unsigned long)tmin, (unsigned long)tmax, (unsigned long)(tsum / got));
	return got ? 0 : 1;
}
