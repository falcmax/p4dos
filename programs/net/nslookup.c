/* NSLOOKUP - the IPv4 address of a name (API 8: net_dns, net_resolve).
 * NSLOOKUP name [name ...] */
#include <stdio.h>
#include "p4dos.h"

#define API p4dos_api

static void ipstr(uint32_t ip, char *s)
{
	sprintf(s, "%lu.%lu.%lu.%lu", (unsigned long)(ip >> 24), (unsigned long)(ip >> 16 & 255),
	        (unsigned long)(ip >> 8 & 255), (unsigned long)(ip & 255));
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		printf("Usage: NSLOOKUP name [name ...]\n");
		return 1;
	}
	if (API->version < 8) {
		printf("NSLOOKUP needs P4-DOS API 8\n");
		return 1;
	}
	char s[16];
	const uint32_t dns = API->net_dns(0);
	if (dns) {
		ipstr(dns, s);
		printf("Server:  %s\n", s);
		const uint32_t dns2 = API->net_dns(1);
		if (dns2) {
			ipstr(dns2, s);
			printf("         %s\n", s);
		}
	} else {
		printf("Server:  none\n");
	}
	int bad = 0;
	for (int i = 1; i < argc; i++) {
		uint32_t ip;
		const uint32_t t0 = API->time_ms();
		const int r = API->net_resolve(argv[i], &ip);
		if (r < 0) {
			printf("\n*** %s: %s\n", argv[i], API->strerror(-r));
			bad = 1;
			continue;
		}
		ipstr(ip, s);
		printf("\nName:    %s\nAddress: %s  (%lu ms)\n", argv[i], s, (unsigned long)(API->time_ms() - t0));
	}
	return bad;
}
