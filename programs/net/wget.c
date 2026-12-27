/* WGET - download a file over HTTP (API 8: net_resolve, sock_*).
 * WGET url [-O file]    -O - writes to the screen. Redirects are followed (http only). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include "p4dos.h"

#define API p4dos_api

static char host[128], path[512], out_name[256];
static int port;
static char buf[8192];

/* http://host[:port]/path; 0 ok, -1 bad, -2 https */
static int parse_url(const char *url)
{
	if (!strncasecmp(url, "https://", 8))
		return -2;
	if (!strncasecmp(url, "http://", 7))
		url += 7;
	const char *slash = strchr(url, '/');
	const size_t hl = slash ? (size_t)(slash - url) : strlen(url);
	if (hl == 0 || hl >= sizeof(host))
		return -1;
	memcpy(host, url, hl);
	host[hl] = 0;
	port = 80;
	char *colon = strchr(host, ':');
	if (colon) {
		*colon = 0;
		port = atoi(colon + 1);
		if (port <= 0 || port > 65535)
			return -1;
	}
	snprintf(path, sizeof(path), "%s", slash ? slash : "/");
	return 0;
}

/* the file name from the path: the last part, without the query */
static void name_from_path(void)
{
	char p[512];
	snprintf(p, sizeof(p), "%s", path);
	char *q = strpbrk(p, "?#");
	if (q)
		*q = 0;
	char *s = strrchr(p, '/');
	s = s ? s + 1 : p;
	snprintf(out_name, sizeof(out_name), "%s", *s ? s : "INDEX.HTM");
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

static void show(uint32_t got, int32_t total, uint32_t t0, int final)
{
	const uint32_t ms = API->time_ms() - t0 + 1;
	const unsigned long rate = (unsigned long)((uint64_t)got * 1000 / ms / 1024);
	if (total > 0)
		printf("\r  %lu KB of %lu KB (%d%%), %lu KB/s   ", (unsigned long)(got / 1024), (unsigned long)(total / 1024),
		       (int)((uint64_t)got * 100 / (uint32_t)total), rate);
	else
		printf("\r  %lu KB, %lu KB/s   ", (unsigned long)(got / 1024), rate);
	if (final)
		printf("\n");
	fflush(stdout);
}

int main(int argc, char **argv)
{
	const char *url = NULL, *outarg = NULL;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-O") && i + 1 < argc)
			outarg = argv[++i];
		else
			url = argv[i];
	}
	if (!url) {
		printf("Usage: WGET url [-O file]\n"
		       "  url   http://host[:port]/path (HTTPS is not supported)\n"
		       "  -O    the file to write (- for the screen); default: the name in the url\n");
		return 1;
	}
	if (API->version < 8) {
		printf("WGET needs P4-DOS API 8\n");
		return 1;
	}
	static char cur[1024];
	snprintf(cur, sizeof(cur), "%s", url);

	for (int redirects = 0;; redirects++) {
		const int pr = parse_url(cur);
		if (pr == -2) {
			printf("WGET: HTTPS is not supported (%s)\n", cur);
			return 1;
		}
		if (pr < 0) {
			printf("WGET: bad url %s\n", cur);
			return 1;
		}
		uint32_t ip;
		int r = API->net_resolve(host, &ip);
		if (r < 0) {
			printf("WGET: %s: %s\n", host, API->strerror(-r));
			return 1;
		}
		printf("Connecting to %s (%lu.%lu.%lu.%lu):%d...", host, (unsigned long)(ip >> 24), (unsigned long)(ip >> 16 & 255),
		       (unsigned long)(ip >> 8 & 255), (unsigned long)(ip & 255), port);
		fflush(stdout);
		const int s = API->sock_open(P4DOS_SOCK_TCP);
		if (s < 0 || (r = API->sock_connect(s, ip, port, 10000)) < 0) {
			printf(" %s\n", API->strerror(s < 0 ? -s : -r));
			return 1;
		}
		printf(" connected.\n");
		int n = snprintf(buf, sizeof(buf),
		                 "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: P4-DOS-WGET/1.0\r\nAccept: */*\r\nConnection: close\r\n\r\n",
		                 path, host);
		if ((r = API->sock_send(s, buf, (uint32_t)n)) < 0) {
			printf("WGET: %s\n", API->strerror(-r));
			return 1;
		}

		/* the header: up to the empty line */
		int hl = 0, body_at = -1;
		while (body_at < 0) {
			if (hl >= (int)sizeof(buf) - 1) {
				printf("WGET: header too long\n");
				return 1;
			}
			const int32_t got = API->sock_recv(s, buf + hl, sizeof(buf) - 1 - hl, 15000);
			if (got <= 0) {
				printf("WGET: %s\n", got == 0 ? "connection closed" : API->strerror(-got));
				return 1;
			}
			hl += got;
			buf[hl] = 0;
			char *e = strstr(buf, "\r\n\r\n");
			if (e)
				body_at = (int)(e - buf) + 4;
		}
		int status = 0;
		sscanf(buf, "HTTP/%*s %d", &status);
		char *eol = strstr(buf, "\r\n");
		if (eol) *eol = 0;
		printf("%s\n", buf);
		if (eol) *eol = '\r';
		int32_t total = -1;
		char location[1024] = "";
		for (char *l = strstr(buf, "\r\n"); l && l < buf + body_at - 2; l = strstr(l + 2, "\r\n")) {
			char *v = l + 2;
			if (!strncasecmp(v, "Content-Length:", 15))
				total = atol(v + 15);
			else if (!strncasecmp(v, "Location:", 9)) {
				v += 9;
				while (*v == ' ')
					v++;
				const char *end = strstr(v, "\r\n");
				const int len = end ? (int)(end - v) : (int)strlen(v);
				snprintf(location, sizeof(location), "%.*s", len, v);
			}
		}
		if (status >= 300 && status < 400 && location[0]) {
			API->sock_close(s);
			if (redirects >= 5) {
				printf("WGET: too many redirects\n");
				return 1;
			}
			if (location[0] == '/') {   /* same host */
				char h[160];
				if (port != 80)
					snprintf(h, sizeof(h), "%s:%d", host, port);
				else
					snprintf(h, sizeof(h), "%s", host);
				snprintf(cur, sizeof(cur), "http://%s%s", h, location);
			} else {
				snprintf(cur, sizeof(cur), "%s", location);
			}
			printf("Redirected to %s\n", cur);
			continue;
		}
		if (status != 200) {
			printf("WGET: the server answered %d\n", status);
			return 1;
		}

		/* the body */
		const int to_screen = outarg && !strcmp(outarg, "-");
		FILE *f = stdout;
		if (!to_screen) {
			if (outarg)
				snprintf(out_name, sizeof(out_name), "%s", outarg);
			else
				name_from_path();
			f = fopen(out_name, "wb");
			if (!f) {
				printf("WGET: cannot create %s\n", out_name);
				return 1;
			}
			printf("Saving to %s\n", out_name);
		}
		uint32_t got = (uint32_t)(hl - body_at);
		if (got)
			fwrite(buf + body_at, 1, got, f);
		const uint32_t t0 = API->time_ms();
		uint32_t shown = API->time_ms();
		int err = 0;
		for (;;) {
			if (stop_key()) {
				err = -P4DOS_EINTR;
				break;
			}
			const int32_t k = API->sock_recv(s, buf, sizeof(buf), 30000);
			if (k == 0)
				break;
			if (k < 0) {
				err = k;
				break;
			}
			if (fwrite(buf, 1, (size_t)k, f) != (size_t)k) {
				err = -P4DOS_ENOSPC;
				break;
			}
			got += (uint32_t)k;
			if (!to_screen && API->time_ms() - shown > 250) {
				show(got, total, t0, 0);
				shown = API->time_ms();
			}
		}
		API->sock_close(s);
		if (!to_screen) {
			fclose(f);
			show(got, total, t0, 1);
		}
		if (err) {
			printf("WGET: %s\n", API->strerror(-err));
			return 1;
		}
		if (total >= 0 && got != (uint32_t)total) {
			printf("WGET: incomplete, %lu of %ld bytes\n", (unsigned long)got, (long)total);
			return 1;
		}
		if (!to_screen)
			printf("%s saved (%lu bytes)\n", out_name, (unsigned long)got);
		return 0;
	}
}
