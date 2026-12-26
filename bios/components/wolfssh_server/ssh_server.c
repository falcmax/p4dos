/*
 * SSH server (SFTP + SCP) of the P4-DOS BIOS, from MiniMAME-P4's.
 * See include/ssh_server.h.
 */
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <unistd.h>
#include <fcntl.h>
#include <ctype.h>
#include <stdlib.h>
#include <dirent.h>
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_heap_caps.h"

#include <wolfssl/wolfcrypt/settings.h>
#include <wolfssl/wolfcrypt/random.h>
#include <wolfssl/wolfcrypt/ecc.h>
#include <wolfssl/wolfcrypt/asn_public.h>
#include <wolfssh/ssh.h>
#include <wolfssh/wolfscp.h>
#include <wolfssh/wolfsftp.h>

#include "ssh_server.h"

static const char *TAG = "ssh";

#define DEFAULT_DIR "/C"                      /* where relative paths start */
#define USER        "p4dos"
#define DEFAULT_PW  "p4dos"

static char s_password[64] = DEFAULT_PW;
static volatile unsigned s_sessions;

int p4_rand_block(unsigned char *output, unsigned int sz)
{
	esp_fill_random(output, sz);
	return 0;
}

/* POSIX calls used by wolfSSH that the ESP-IDF C library lacks (FAT has no
 * links nor permissions) */
int lstat(const char *path, struct stat *st) { return stat(path, st); }
int fchmod(int fd, mode_t mode) { return 0; }

/* --------------------------------------------------------------- paths */

/* Map a client path onto the BIOS mount points: "/C/x" and "/D/x" are the drives (VFS
 * "/C", "/D"), "C:/x" or "c:\\x" too, and any other path without a drive is on C: (so a
 * folder named C or D at the root of the SD card is not reachable by name). "/" alone stays
 * "/": a virtual directory listing the drives (p4_sftp_opendir below).
 * Idempotent. Called by wolfSSH_RealPath() (patched in src/ssh.c), so it covers SFTP. */
void p4_ssh_map_path(char *path, unsigned size)
{
	char tmp[256];
	const char *p = path;
	/* "X:" inside the path ("/C/D:/x": an sftp client joins "cd D:/x" to its
	 * current directory): the last one starts the path */
	for (const char *s = path; *s; s++)
		if ((s == path || s[-1] == '/' || s[-1] == '\\') && isalpha((unsigned char)s[0]) &&
		    s[1] == ':' && (s[2] == 0 || s[2] == '/' || s[2] == '\\'))
			p = s;
	while (*p == '/' || *p == '\\')
		p++;
	char drv = 0;
	if (isalpha((unsigned char)p[0]) && p[1] == ':') {
		drv = toupper((unsigned char)p[0]);
		p += 2;
	} else if ((toupper((unsigned char)p[0]) == 'C' || toupper((unsigned char)p[0]) == 'D') &&
	           (p[1] == 0 || p[1] == '/' || p[1] == '\\')) {
		drv = toupper((unsigned char)p[0]);
		p += 1;
	}
	while (*p == '/' || *p == '\\')
		p++;
	if (!drv && !*p) {
		if (size > 1)
			strcpy(path, "/");
		return;
	}
	snprintf(tmp, sizeof(tmp), "/%c%s%s", drv ? drv : 'C', *p ? "/" : "", p);
	for (char *q = tmp; *q; q++)
		if (*q == '\\')
			*q = '/';
	/* "." segments: FAT rejects them */
	char *d;
	while ((d = strstr(tmp, "/./")) != NULL)
		memmove(d, d + 2, strlen(d + 2) + 1);
	size_t n = strlen(tmp);
	if (n > 2 && tmp[n - 2] == '/' && tmp[n - 1] == '.')
		tmp[n -= 2] = 0;
	if (n > 2 && tmp[n - 1] == '/')
		tmp[--n] = 0;
	if (n < size)
		memcpy(path, tmp, n + 1);
}

static void make_path(char *out, size_t size, const char *dir, const char *name)
{
	if (name[0] == '/')
		snprintf(out, size, "%s", name);
	else
		snprintf(out, size, "%s/%s", dir, name);
	p4_ssh_map_path(out, size);
	if (!strcmp(out, "/"))            /* SCP into the drive list: C: */
		snprintf(out, size, "%s", DEFAULT_DIR);
}

/* ------------------------------------------------ "/": the drive list (SFTP) */

/* wolfSSH's directory and stat calls (port.h, WOLFSSH_P4DOS) */
#define ROOT_MAGIC 0x50345254u
struct p4_root {
	uint32_t magic;               /* a real DIR starts with a small VFS index: never this */
	int idx;
	struct dirent ent;
};

static int drive_mounted(char d)
{
	const char r[3] = { '/', d, 0 };
	DIR *x = opendir(r);
	if (!x)
		return 0;
	closedir(x);
	return 1;
}

int p4_sftp_stat(const char *path, struct stat *st)
{
	/* "/" and a drive's root ("/C") have no directory entry to stat */
	if (!strcmp(path, "/") || (path[0] == '/' && (path[1] == 'C' || path[1] == 'D') && !path[2] &&
	                           drive_mounted(path[1]))) {
		memset(st, 0, sizeof(*st));
		st->st_mode = S_IFDIR | 0777;
		return 0;
	}
	return stat(path, st);
}

int p4_sftp_opendir(DIR **out, const char *path)
{
	if (!strcmp(path, "/")) {
		struct p4_root *r = calloc(1, sizeof(*r));
		if (!r)
			return -1;
		r->magic = ROOT_MAGIC;
		*out = (DIR *)r;
		return 0;
	}
	*out = opendir(path);
	return *out == NULL;
}

struct dirent *p4_sftp_readdir(DIR **d)
{
	struct p4_root *r = (struct p4_root *)*d;
	if (r->magic != ROOT_MAGIC)
		return readdir(*d);
	while (r->idx < 2) {
		const char c = "CD"[r->idx++];
		if (drive_mounted(c)) {
			r->ent.d_name[0] = c;
			r->ent.d_name[1] = 0;
			r->ent.d_type = DT_DIR;
			return &r->ent;
		}
	}
	return NULL;
}

int p4_sftp_closedir(DIR **d)
{
	struct p4_root *r = (struct p4_root *)*d;
	if (r->magic != ROOT_MAGIC)
		return closedir(*d);
	free(r);
	return 0;
}

void p4_sftp_rewinddir(DIR **d)
{
	struct p4_root *r = (struct p4_root *)*d;
	if (r->magic != ROOT_MAGIC)
		rewinddir(*d);
	else
		r->idx = 0;
}

/* ------------------------------------------------------- SD writes */

/* The SD card DMA reads PSRAM directly when the buffer is cache-aligned;
 * otherwise the driver needs a bounce buffer in internal DMA memory, which
 * the Ethernet and audio DMA leave scarce. All uploads are written from
 * these aligned PSRAM buffers. */
#define SD_BUF_SZ (32 * 1024)
static unsigned char *s_sd_buf;     /* SFTP writes */
static unsigned char *s_scp_vbuf;   /* stdio buffer of the SCP file */

static unsigned char *sd_buf_alloc(void)
{
	return heap_caps_aligned_alloc(128, SD_BUF_SZ, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

/* pwrite() for wolfSSH's SFTP (patched in src/port.c) */
int p4_sd_pwrite(int fd, const unsigned char *buf, unsigned int sz, unsigned int offset)
{
	if (lseek(fd, offset, SEEK_SET) == -1)
		return -1;
	unsigned int done = 0;
	while (done < sz) {
		unsigned int n = sz - done > SD_BUF_SZ ? SD_BUF_SZ : sz - done;
		memcpy(s_sd_buf, buf + done, n);
		int w = write(fd, s_sd_buf, n);
		if (w < 0)
			return done ? (int)done : -1;
		done += w;
		if ((unsigned)w < n)
			break;
	}
	return done;
}

/* --------------------------------------------------------------- SCP */

static char s_scp_dir[256];
static int s_scp_fd = -1;
static unsigned s_scp_fill;         /* bytes waiting in s_scp_vbuf */

static int scp_flush(void)
{
	int ok = s_scp_fill == 0 || write(s_scp_fd, s_scp_vbuf, s_scp_fill) == (int)s_scp_fill;
	s_scp_fill = 0;
	return ok;
}

static int scp_close(void)
{
	if (s_scp_fd < 0)
		return 1;
	int ok = scp_flush();
	close(s_scp_fd);
	s_scp_fd = -1;
	return ok;
}
static char s_scp_name[256];

static int scp_recv(WOLFSSH *ssh, int state, const char *basePath, const char *fileName,
                    int fileMode, word64 mTime, word64 aTime, word32 totalFileSz,
                    byte *buf, word32 bufSz, word32 fileOffset, void *ctx)
{
	struct stat st;
	switch (state) {
	case WOLFSSH_SCP_NEW_REQUEST:
		make_path(s_scp_dir, sizeof(s_scp_dir), DEFAULT_DIR, basePath && basePath[0] ? basePath : ".");
		/* a drive's root ("/C") has no directory entry to stat */
		if (strlen(s_scp_dir) != 2 && (stat(s_scp_dir, &st) != 0 || !S_ISDIR(st.st_mode))) {
			wolfSSH_SetScpErrorMsg(ssh, "invalid destination directory");
			return WS_SCP_ABORT;
		}
		return WS_SCP_CONTINUE;
	case WOLFSSH_SCP_NEW_FILE:
		make_path(s_scp_name, sizeof(s_scp_name), s_scp_dir, fileName);
		s_scp_fd = open(s_scp_name, O_WRONLY | O_CREAT | O_TRUNC, 0666);
		s_scp_fill = 0;
		if (s_scp_fd < 0) {
			wolfSSH_SetScpErrorMsg(ssh, "unable to open file for writing");
			return WS_SCP_ABORT;
		}
		ESP_LOGI(TAG, "scp: receiving %s (%lu bytes)", s_scp_name, (unsigned long)totalFileSz);
		return WS_SCP_CONTINUE;
	case WOLFSSH_SCP_FILE_PART:
		if (s_scp_fd < 0)
			return WS_SCP_ABORT;
		while (bufSz) {                 /* full, aligned 32 KB writes */
			unsigned n = SD_BUF_SZ - s_scp_fill;
			if (n > bufSz)
				n = bufSz;
			memcpy(s_scp_vbuf + s_scp_fill, buf, n);
			s_scp_fill += n;
			buf += n;
			bufSz -= n;
			if (s_scp_fill == SD_BUF_SZ && !scp_flush()) {
				wolfSSH_SetScpErrorMsg(ssh, "write error (SD card full?)");
				return WS_SCP_ABORT;
			}
		}
		return WS_SCP_CONTINUE;
	case WOLFSSH_SCP_FILE_DONE:
		if (!scp_close()) {
			wolfSSH_SetScpErrorMsg(ssh, "write error (SD card full?)");
			return WS_SCP_ABORT;
		}
		return WS_SCP_CONTINUE;
	case WOLFSSH_SCP_NEW_DIR:
		if (fileName && fileName[0]) {
			char dir[256];
			make_path(dir, sizeof(dir), s_scp_dir, fileName);
			mkdir(dir, 0777);
			snprintf(s_scp_dir, sizeof(s_scp_dir), "%s", dir);
		}
		return WS_SCP_CONTINUE;
	case WOLFSSH_SCP_END_DIR: {
		char *slash = strrchr(s_scp_dir, '/');
		if (slash && slash != s_scp_dir)
			*slash = 0;
		return WS_SCP_CONTINUE;
	}
	default:
		return WS_SCP_CONTINUE;
	}
}

/* copying files from the board is not supported over legacy SCP (use SFTP) */
static int scp_send(WOLFSSH *ssh, int state, const char *peerRequest, char *fileName,
                    word32 fileNameSz, word64 *mTime, word64 *aTime, int *fileMode,
                    word32 fileOffset, word32 *totalFileSz, byte *buf, word32 bufSz, void *ctx)
{
	wolfSSH_SetScpErrorMsg(ssh, "download not supported, use sftp");
	return WS_SCP_ABORT;
}

/* --------------------------------------------------------------- login */

static int user_auth(byte authType, WS_UserAuthData *auth, void *ctx)
{
	if (authType != WOLFSSH_USERAUTH_PASSWORD)
		return WOLFSSH_USERAUTH_INVALID_AUTHTYPE;
	if (auth->usernameSz != strlen(USER) || memcmp(auth->username, USER, auth->usernameSz))
		return WOLFSSH_USERAUTH_INVALID_USER;
	const size_t pl = strlen(s_password);
	if (auth->sf.password.passwordSz != pl || memcmp(auth->sf.password.password, s_password, pl))
		return WOLFSSH_USERAUTH_INVALID_PASSWORD;
	return WOLFSSH_USERAUTH_SUCCESS;
}

void ssh_server_get_password(char *out, unsigned size)
{
	snprintf(out, size, "%s", DEFAULT_PW);
	nvs_handle_t h;
	if (nvs_open("bios", NVS_READONLY, &h) == ESP_OK) {
		size_t len = size;
		if (nvs_get_str(h, "sshpass", out, &len) != ESP_OK || !out[0])
			snprintf(out, size, "%s", DEFAULT_PW);
		nvs_close(h);
	}
}

int ssh_server_set_password(const char *pw)
{
	nvs_handle_t h;
	if (!pw || !pw[0] || strlen(pw) >= sizeof(s_password) || nvs_open("bios", NVS_READWRITE, &h) != ESP_OK)
		return -1;
	int ok = nvs_set_str(h, "sshpass", pw) == ESP_OK && nvs_commit(h) == ESP_OK;
	nvs_close(h);
	if (ok)
		snprintf(s_password, sizeof(s_password), "%s", pw);   /* the next login uses it */
	return ok ? 0 : -1;
}

/* ---------------------------------------------------------- host key */

static int load_host_key(byte *der, int size)
{
	nvs_handle_t h;
	if (nvs_open("bios", NVS_READONLY, &h) == ESP_OK) {
		size_t len = size;
		esp_err_t e = nvs_get_blob(h, "sshkey", der, &len);
		nvs_close(h);
		if (e == ESP_OK && len > 0)
			return (int)len;
	}

	ESP_LOGI(TAG, "generating the host key (ECDSA P-256)");
	WC_RNG rng;
	ecc_key key;
	int n = -1;
	if (wc_InitRng(&rng) != 0)
		return -1;
	if (wc_ecc_init(&key) == 0) {
		if (wc_ecc_make_key(&rng, 32, &key) == 0)
			n = wc_EccKeyToDer(&key, der, size);
		wc_ecc_free(&key);
	}
	wc_FreeRng(&rng);
	if (n > 0 && nvs_open("bios", NVS_READWRITE, &h) == ESP_OK) {
		nvs_set_blob(h, "sshkey", der, n);
		nvs_commit(h);
		nvs_close(h);
	}
	return n;
}

/* ------------------------------------------------------------ server */


static void session(WOLFSSH_CTX *ctx, int fd)
{
	WOLFSSH *ssh = wolfSSH_new(ctx);
	if (!ssh)
		return;
	wolfSSH_set_fd(ssh, fd);
	wolfSSH_SFTP_SetDefaultPath(ssh, DEFAULT_DIR);

	int ret = wolfSSH_accept(ssh);
	if (ret == WS_SCP_INIT)
		ret = wolfSSH_accept(ssh);          /* runs the transfer */
	if (ret == WS_SFTP_COMPLETE) {
		ESP_LOGI(TAG, "sftp session");
		for (;;) {
			ret = wolfSSH_SFTP_read(ssh);
			int err = wolfSSH_get_error(ssh);
			if (ret >= 0 || err == WS_WANT_READ || err == WS_WANT_WRITE ||
			    err == WS_CHAN_RXD || err == WS_REKEYING)
				continue;
			if (err == WS_WINDOW_FULL || ret == WS_WINDOW_FULL) {
				/* download faster than the client's window: take in its
				 * WINDOW_ADJUST, then wolfSSH resends the pending reply */
				if (wolfSSH_worker(ssh, NULL) < 0) {
					err = wolfSSH_get_error(ssh);
					if (err != WS_WANT_READ && err != WS_CHAN_RXD && err != WS_WINDOW_FULL)
						break;
				}
				continue;
			}
			if (err != WS_EOF && err != WS_CHANNEL_CLOSED && err != WS_SOCKET_ERROR_E)
				ESP_LOGW(TAG, "sftp session ended: %d (%d)", ret, err);
			break;
		}
	} else if (ret != WS_SCP_COMPLETE && ret != WS_SUCCESS && wolfSSH_get_error(ssh) != WS_EOF) {
		ESP_LOGW(TAG, "session ended: %d (%d)", ret, wolfSSH_get_error(ssh));
	}
	scp_close();
	wolfSSH_shutdown(ssh);
	wolfSSH_free(ssh);
}

static void ssh_task(void *arg)
{
	static byte der[256];
	s_sd_buf = sd_buf_alloc();
	s_scp_vbuf = sd_buf_alloc();
	ssh_server_get_password(s_password, sizeof(s_password));
	int der_len = load_host_key(der, sizeof(der));

	wolfSSH_Init();
	WOLFSSH_CTX *ctx = wolfSSH_CTX_new(WOLFSSH_ENDPOINT_SERVER, NULL);
	if (!ctx || der_len <= 0 ||
	    wolfSSH_CTX_UsePrivateKey_buffer(ctx, der, der_len, WOLFSSH_FORMAT_ASN1) < 0) {
		ESP_LOGE(TAG, "cannot set up the SSH server (host key)");
		vTaskDelete(NULL);
	}
	wolfSSH_SetUserAuth(ctx, user_auth);
	wolfSSH_SetScpRecv(ctx, scp_recv);
	wolfSSH_SetScpSend(ctx, scp_send);
	wolfSSH_CTX_SetBanner(ctx, "P4-DOS: drives /C (microSD) and /D (USB), e.g. /C/P4DOS/BIN\r\n");

	int ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	int one = 1;
	setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(22),
	                            .sin_addr.s_addr = htonl(INADDR_ANY) };
	if (ls < 0 || bind(ls, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(ls, 1) != 0) {
		ESP_LOGE(TAG, "cannot listen on port 22: %d", errno);
		vTaskDelete(NULL);
	}
	ESP_LOGI(TAG, "listening on port 22 (user \"%s\")", USER);

	for (;;) {
		int fd = accept(ls, NULL, NULL);
		if (fd < 0)
			continue;
		setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));   /* no Nagle stalls on small SSH replies */
		session(ctx, fd);
		close(fd);
		s_sessions++;
	}
}

void ssh_server_start(void)
{
	/* wolfCrypt keeps big temporaries on the heap; the stack holds the rest */
	xTaskCreatePinnedToCore(ssh_task, "ssh", 16384, NULL, 2, NULL, 0);
}

unsigned ssh_server_sessions(void)
{
	return s_sessions;
}

