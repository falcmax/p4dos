/* netapi.c - the network API for programs (API 8): names, ping, TCP and UDP sockets.
 *
 * Program sockets are lwIP sockets kept in a small table with the owning process, so the
 * BIOS closes them when the program ends (sock_proc_end). They are non-blocking inside: every
 * wait is a select() in 100 ms slices that also watches for Ctrl+Break, because the loader can
 * stop a program only while it runs its own code (a wait inside the BIOS returns -P4DOS_EINTR).
 */
#include <string.h>
#include <fcntl.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include "lwip/inet.h"
#include "bios.h"

#define MAXS 8

typedef struct {
	int fd;          /* lwIP socket, -1 free */
	proc_t *owner;
	uint8_t type;
} psock_t;

static psock_t s_sock[MAXS] = { [0 ... MAXS - 1] = { .fd = -1 } };
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static int map_errno(int e)
{
	switch (e) {
	case EAGAIN: return P4DOS_ETIMEDOUT;
	case ETIMEDOUT: return P4DOS_ETIMEDOUT;
	case ECONNREFUSED: return P4DOS_ECONNREFUSED;
	case ECONNRESET: return P4DOS_ECONNRESET;
	case ECONNABORTED: return P4DOS_ECONNRESET;
	case ENOTCONN: return P4DOS_ENOTCONN;
	case EHOSTUNREACH: return P4DOS_EHOSTUNREACH;
	case ENETUNREACH: return P4DOS_EHOSTUNREACH;
	case EADDRINUSE: return P4DOS_EADDRINUSE;
	case ENOMEM: return P4DOS_ENOMEM;
	case ENFILE: case EMFILE: return P4DOS_EMFILE;
	case EINVAL: return P4DOS_EINVAL;
	default: return P4DOS_EIO;
	}
}

static uint32_t to_host(struct in_addr a)
{
	return ntohl(a.s_addr);
}

static int net_up(void)
{
	p4dos_net_info_t ni = { .size = sizeof(ni) };
	return net_info(&ni) == 0 && (ni.flags & P4DOS_NET_IP);
}

/* the lwIP socket of a program handle, checking the owner */
static int sock_fd(int s)
{
	if (s < 0 || s >= MAXS)
		return -1;
	const psock_t *p = &s_sock[s];
	return p->fd >= 0 && p->owner == proc_current() ? p->fd : -1;
}

/* waits until fd is readable (or writable); 1 ready, -error (ETIMEDOUT, EINTR) */
static int wait_fd(int fd, bool wr, int timeout_ms)
{
	const int64_t end = timeout_ms < 0 ? INT64_MAX : esp_timer_get_time() + (int64_t)timeout_ms * 1000;
	for (;;) {
		if (proc_break_pending())
			return -P4DOS_EINTR;
		int64_t left = end - esp_timer_get_time();
		if (left < 0)
			left = 0;
		if (left > 100000)
			left = 100000;
		fd_set set;
		FD_ZERO(&set);
		FD_SET(fd, &set);
		struct timeval tv = { .tv_sec = 0, .tv_usec = (long)left };
		const int r = select(fd + 1, wr ? NULL : &set, wr ? &set : NULL, NULL, &tv);
		if (r > 0)
			return 1;
		if (r < 0)
			return -map_errno(errno);
		if (esp_timer_get_time() >= end)
			return -P4DOS_ETIMEDOUT;
	}
}

static int add(int fd, int type)
{
	int s = -1;
	portENTER_CRITICAL(&s_mux);
	for (int i = 0; i < MAXS; i++)
		if (s_sock[i].fd < 0) {
			s_sock[i].fd = fd;
			s_sock[i].owner = proc_current();
			s_sock[i].type = (uint8_t)type;
			s = i;
			break;
		}
	portEXIT_CRITICAL(&s_mux);
	if (s < 0) {
		close(fd);
		return -P4DOS_EMFILE;
	}
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
	return s;
}

/* ---------------- names ---------------- */

int netapi_resolve(const char *host, uint32_t *ip)
{
	if (!host || !ip)
		return -P4DOS_EINVAL;
	struct in_addr a;
	if (inet_aton(host, &a)) {
		*ip = to_host(a);
		return 0;
	}
	if (!net_up())
		return -P4DOS_ENETDOWN;
	struct addrinfo hints = { .ai_family = AF_INET }, *res = NULL;
	if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res)
		return -P4DOS_ENOHOST;
	*ip = to_host(((struct sockaddr_in *)res->ai_addr)->sin_addr);
	freeaddrinfo(res);
	return 0;
}

/* ---------------- ping ---------------- */

static uint16_t csum(const uint8_t *p, int n)
{
	uint32_t s = 0;
	for (int i = 0; i + 1 < n; i += 2)
		s += (uint32_t)(p[i] << 8 | p[i + 1]);
	if (n & 1)
		s += (uint32_t)p[n - 1] << 8;
	while (s >> 16)
		s = (s & 0xFFFF) + (s >> 16);
	return (uint16_t)~s;
}

int netapi_ping(uint32_t ip, int seq, int bytes, int timeout_ms, p4dos_ping_t *r)
{
	if (!r || r->size < sizeof(*r) || bytes < 0 || bytes > 1400)
		return -P4DOS_EINVAL;
	if (!net_up())
		return -P4DOS_ENETDOWN;
	const int fd = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
	if (fd < 0)
		return -map_errno(errno);
	static uint8_t pkt[8 + 1400], in[1500];
	const uint16_t id = 0x5034;   /* "P4" */
	memset(pkt, 0, sizeof(pkt));
	pkt[0] = 8;   /* echo request */
	pkt[4] = id >> 8;
	pkt[5] = id & 0xFF;
	pkt[6] = (uint8_t)(seq >> 8);
	pkt[7] = (uint8_t)seq;
	for (int i = 0; i < bytes; i++)
		pkt[8 + i] = (uint8_t)('a' + i % 23);
	const uint16_t c = csum(pkt, 8 + bytes);
	pkt[2] = c >> 8;
	pkt[3] = c & 0xFF;
	struct sockaddr_in to = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(ip) };
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
	const int64_t t0 = esp_timer_get_time();
	int ret = -P4DOS_ETIMEDOUT;
	if (sendto(fd, pkt, 8 + bytes, 0, (struct sockaddr *)&to, sizeof(to)) < 0) {
		ret = -map_errno(errno);
		goto out;
	}
	for (;;) {
		const int left = timeout_ms - (int)((esp_timer_get_time() - t0) / 1000);
		if (left <= 0)
			break;
		const int w = wait_fd(fd, false, left);
		if (w < 0) {
			ret = w;
			break;
		}
		struct sockaddr_in from;
		socklen_t fl = sizeof(from);
		const int n = recvfrom(fd, in, sizeof(in), 0, (struct sockaddr *)&from, &fl);
		if (n < 20)
			continue;
		const int ihl = (in[0] & 15) * 4;
		if (n < ihl + 8)
			continue;
		const uint8_t *ic = in + ihl;
		if (ic[0] == 0 && (ic[4] << 8 | ic[5]) == id && (ic[6] << 8 | ic[7]) == (seq & 0xFFFF)) {
			r->ip = to_host(from.sin_addr);
			r->rtt_us = (uint32_t)(esp_timer_get_time() - t0);
			r->ttl = in[8];
			r->bytes = (uint32_t)(n - ihl - 8);
			ret = 0;
			break;
		}
		/* destination unreachable about our echo */
		if (ic[0] == 3 && n >= ihl + 8 + 20 + 8) {
			const uint8_t *orig = ic + 8;
			const uint8_t *oic = orig + (orig[0] & 15) * 4;
			if (oic + 8 <= in + n && (oic[4] << 8 | oic[5]) == id) {
				r->ip = to_host(from.sin_addr);
				ret = -P4DOS_EHOSTUNREACH;
				break;
			}
		}
	}
out:
	close(fd);
	return ret;
}

/* ---------------- sockets ---------------- */

int netapi_open(int type)
{
	if (type != P4DOS_SOCK_TCP && type != P4DOS_SOCK_UDP)
		return -P4DOS_EINVAL;
	if (!net_up())
		return -P4DOS_ENETDOWN;
	const int fd = type == P4DOS_SOCK_TCP ? socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)
	                                      : socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (fd < 0)
		return -map_errno(errno);
	return add(fd, type);
}

int netapi_close(int s)
{
	const int fd = sock_fd(s);
	if (fd < 0)
		return -P4DOS_EBADF;
	close(fd);
	portENTER_CRITICAL(&s_mux);
	s_sock[s].fd = -1;
	s_sock[s].owner = NULL;
	portEXIT_CRITICAL(&s_mux);
	return 0;
}

int netapi_connect(int s, uint32_t ip, int port, int timeout_ms)
{
	const int fd = sock_fd(s);
	if (fd < 0)
		return -P4DOS_EBADF;
	struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = htonl(ip) };
	if (connect(fd, (struct sockaddr *)&to, sizeof(to)) == 0)
		return 0;
	if (errno != EINPROGRESS)
		return -map_errno(errno);
	const int w = wait_fd(fd, true, timeout_ms);
	if (w < 0)
		return w;
	int err = 0;
	socklen_t l = sizeof(err);
	getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &l);
	return err ? -map_errno(err) : 0;
}

int netapi_bind(int s, int port)
{
	const int fd = sock_fd(s);
	if (fd < 0)
		return -P4DOS_EBADF;
	const int one = 1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = htonl(INADDR_ANY) };
	return bind(fd, (struct sockaddr *)&a, sizeof(a)) == 0 ? 0 : -map_errno(errno);
}

int netapi_listen(int s, int backlog)
{
	const int fd = sock_fd(s);
	if (fd < 0)
		return -P4DOS_EBADF;
	return listen(fd, backlog > 0 ? backlog : 2) == 0 ? 0 : -map_errno(errno);
}

int netapi_accept(int s, uint32_t *ip, int *port, int timeout_ms)
{
	const int fd = sock_fd(s);
	if (fd < 0)
		return -P4DOS_EBADF;
	for (;;) {
		struct sockaddr_in a;
		socklen_t l = sizeof(a);
		const int c = accept(fd, (struct sockaddr *)&a, &l);
		if (c >= 0) {
			if (ip) *ip = to_host(a.sin_addr);
			if (port) *port = ntohs(a.sin_port);
			return add(c, P4DOS_SOCK_TCP);
		}
		if (errno != EAGAIN && errno != EWOULDBLOCK)
			return -map_errno(errno);
		const int w = wait_fd(fd, false, timeout_ms);
		if (w < 0)
			return w;
	}
}

int32_t netapi_send(int s, const void *buf, uint32_t n)
{
	const int fd = sock_fd(s);
	if (fd < 0)
		return -P4DOS_EBADF;
	uint32_t done = 0;
	while (done < n) {
		const int r = send(fd, (const uint8_t *)buf + done, n - done, 0);
		if (r > 0) {
			done += (uint32_t)r;
			continue;
		}
		if (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
			return -map_errno(errno);
		const int w = wait_fd(fd, true, 30000);
		if (w < 0)
			return w;
	}
	return (int32_t)n;
}

int32_t netapi_recv(int s, void *buf, uint32_t n, int timeout_ms)
{
	const int fd = sock_fd(s);
	if (fd < 0)
		return -P4DOS_EBADF;
	for (;;) {
		const int r = recv(fd, buf, n, 0);
		if (r >= 0)
			return r;
		if (errno != EAGAIN && errno != EWOULDBLOCK)
			return -map_errno(errno);
		if (timeout_ms == 0)
			return -P4DOS_ETIMEDOUT;
		const int w = wait_fd(fd, false, timeout_ms);
		if (w < 0)
			return w;
	}
}

int32_t netapi_sendto(int s, const void *buf, uint32_t n, uint32_t ip, int port)
{
	const int fd = sock_fd(s);
	if (fd < 0)
		return -P4DOS_EBADF;
	struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = htonl(ip) };
	const int r = sendto(fd, buf, n, 0, (struct sockaddr *)&to, sizeof(to));
	return r >= 0 ? r : -map_errno(errno);
}

int32_t netapi_recvfrom(int s, void *buf, uint32_t n, uint32_t *ip, int *port, int timeout_ms)
{
	const int fd = sock_fd(s);
	if (fd < 0)
		return -P4DOS_EBADF;
	for (;;) {
		struct sockaddr_in a;
		socklen_t l = sizeof(a);
		const int r = recvfrom(fd, buf, n, 0, (struct sockaddr *)&a, &l);
		if (r >= 0) {
			if (ip) *ip = to_host(a.sin_addr);
			if (port) *port = ntohs(a.sin_port);
			return r;
		}
		if (errno != EAGAIN && errno != EWOULDBLOCK)
			return -map_errno(errno);
		if (timeout_ms == 0)
			return -P4DOS_ETIMEDOUT;
		const int w = wait_fd(fd, false, timeout_ms);
		if (w < 0)
			return w;
	}
}

void sock_proc_end(proc_t *p)
{
	for (int i = 0; i < MAXS; i++) {
		int fd = -1;
		portENTER_CRITICAL(&s_mux);
		if (s_sock[i].fd >= 0 && s_sock[i].owner == p) {
			fd = s_sock[i].fd;
			s_sock[i].fd = -1;
			s_sock[i].owner = NULL;
		}
		portEXIT_CRITICAL(&s_mux);
		if (fd >= 0)
			close(fd);
	}
}
