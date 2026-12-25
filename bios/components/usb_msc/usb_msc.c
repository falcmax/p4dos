/*
 * USB Mass Storage host on TinyUSB + FatFs diskio + VFS registration.
 *
 * TinyUSB 0.21 (copied from bmds) ships no MSC host class, so this file is one: an
 * application class driver (usbh_app_driver_get_cb) that binds Bulk-Only SCSI interfaces.
 *
 * Threading: every USB submission (bulk transfer, control request, abort) runs inside the
 * TinyUSB task through usbh_defer_func(); completion callbacks also run there and wake the
 * caller through a semaphore. The SCSI layer itself runs in the caller's task (FatFs diskio
 * or the usb_msc task during enumeration), serialised by a mutex. A removed drive wakes any
 * pending wait immediately (driver close callback), so I/O fails fast instead of hanging.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "diskio_impl.h"
#include "ff.h"
#include "tusb.h"
#include "host/usbh_pvt.h"
#include "host/hcd.h"
#include "usb_msc.h"
#include "usb_msc_priv.h"

static const char *TAG = "usb_msc";

#define MSC_CLASS            0x08
#define MSC_PROTOCOL_BOT     0x50
#define BOT_CBW_SIGNATURE    0x43425355u
#define BOT_CSW_SIGNATURE    0x53425355u
#define BOT_REQ_RESET        0xFF

#define XFER_CHUNK           32768u      /* bytes per bulk transfer (API limit is 16 bit) */
#define CMD_MAX_BYTES        65536u      /* bytes per READ10/WRITE10 command */
#define DATA_TIMEOUT_MS      10000
#define CALL_TIMEOUT_MS      2000

/* ---------------- Device state (written in the TinyUSB task) ---------------- */

typedef struct {
	volatile bool attached;    /* interface bound, endpoints open */
	volatile bool ready;       /* SCSI init done, capacity known */
	volatile uint32_t gen;     /* bumped on every attach: detects media change */
	uint8_t daddr;
	uint8_t itf;
	uint8_t ep_in, ep_out;
	uint16_t mps;
} msc_dev_t;

static msc_dev_t s_dev;
static usb_msc_info_t s_info;
static usb_msc_config_t s_cfg;

static SemaphoreHandle_t s_lock;     /* serialises SCSI commands */
static SemaphoreHandle_t s_done;     /* transfer completed */
static SemaphoreHandle_t s_call;     /* deferred function executed */
static QueueHandle_t s_evq;          /* attach/detach to the usb_msc task */
static EventGroupHandle_t s_flags;
#define FLAG_READY  BIT0

typedef enum { EVQ_ATTACH, EVQ_DETACH } evq_t;

/* Single in-flight request (protected by s_lock). */
static struct {
	uint32_t gen;
	uint8_t ep;
	uint8_t *buf;
	uint16_t len;
	bool ok;
} s_req;
static volatile bool s_pending;
static volatile xfer_result_t s_res;
static volatile uint32_t s_actual;
static tusb_control_request_t s_setup;

static uint32_t s_tag;
static uint8_t s_cbw[31] __attribute__((aligned(4)));
static uint8_t s_csw[13] __attribute__((aligned(4)));
static uint8_t s_small[64] __attribute__((aligned(4)));   /* INQUIRY / SENSE / CAPACITY */

/* ---------------- Deferred calls into the TinyUSB task ---------------- */

static bool call_in_usb_task(osal_task_func_t fn)
{
	xSemaphoreTake(s_call, 0);
	usbh_defer_func(fn, NULL, false);
	return xSemaphoreTake(s_call, pdMS_TO_TICKS(CALL_TIMEOUT_MS)) == pdTRUE;
}

static void submit_fn(void *p)
{
	(void)p;
	s_req.ok = false;
	if (s_dev.attached && s_dev.gen == s_req.gen && usbh_edpt_claim(s_dev.daddr, s_req.ep)) {
		s_pending = true;
		if (usbh_edpt_xfer(s_dev.daddr, s_req.ep, s_req.buf, s_req.len))
			s_req.ok = true;
		else {
			s_pending = false;
			usbh_edpt_release(s_dev.daddr, s_req.ep);
		}
	}
	xSemaphoreGive(s_call);
}

static void abort_fn(void *p)
{
	(void)p;
	if (s_dev.attached && s_dev.gen == s_req.gen)
		tuh_edpt_abort_xfer(s_dev.daddr, s_req.ep);
	s_pending = false;
	xSemaphoreGive(s_call);
}

static void ctrl_cb(tuh_xfer_t *xfer)
{
	if (!s_pending)
		return;
	s_pending = false;
	s_res = xfer->result;
	s_actual = xfer->actual_len;
	xSemaphoreGive(s_done);
}

static void ctrl_submit_fn(void *p)
{
	(void)p;
	s_req.ok = false;
	if (s_dev.attached && s_dev.gen == s_req.gen) {
		tuh_xfer_t x = {
			.daddr = s_dev.daddr,
			.ep_addr = 0,
			.setup = &s_setup,
			.buffer = NULL,
			.complete_cb = ctrl_cb,
			.user_data = 0,
		};
		s_pending = true;
		s_req.ok = tuh_control_xfer(&x);
		if (!s_req.ok)
			s_pending = false;
	}
	xSemaphoreGive(s_call);
}

static void clear_toggle_fn(void *p)
{
	(void)p;
	if (s_dev.attached && s_dev.gen == s_req.gen)
		hcd_edpt_clear_stall(usbh_get_rhport(s_dev.daddr), s_dev.daddr, s_req.ep);
	xSemaphoreGive(s_call);
}

static xfer_result_t wait_done(uint32_t timeout_ms, uint32_t *actual)
{
	if (xSemaphoreTake(s_done, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
		extern void tuh_dwc2_dump(void);
		ESP_LOGW(TAG, "transfer timeout ep %02X len %u", s_req.ep, s_req.len);
		tuh_dwc2_dump();
		call_in_usb_task(abort_fn);
		xSemaphoreTake(s_done, 0);
		return XFER_RESULT_TIMEOUT;
	}
	if (actual)
		*actual = s_actual;
	return s_res;
}

/* Bulk transfer on ep, blocking. */
static xfer_result_t bulk_xfer(uint32_t gen, uint8_t ep, uint8_t *buf, uint16_t len, uint32_t *actual)
{
	if (!s_dev.attached || s_dev.gen != gen)
		return XFER_RESULT_FAILED;
	xSemaphoreTake(s_done, 0);
	s_req.gen = gen;
	s_req.ep = ep;
	s_req.buf = buf;
	s_req.len = len;
	if (!call_in_usb_task(submit_fn) || !s_req.ok)
		return XFER_RESULT_FAILED;
	return wait_done(DATA_TIMEOUT_MS, actual);
}

/* No-data control request, blocking. */
static xfer_result_t control_nodata(uint32_t gen, uint8_t bmreq, uint8_t breq, uint16_t wvalue, uint16_t windex)
{
	if (!s_dev.attached || s_dev.gen != gen)
		return XFER_RESULT_FAILED;
	xSemaphoreTake(s_done, 0);
	s_setup = (tusb_control_request_t){
		.bmRequestType = bmreq, .bRequest = breq, .wValue = wvalue, .wIndex = windex, .wLength = 0,
	};
	s_req.gen = gen;
	if (!call_in_usb_task(ctrl_submit_fn) || !s_req.ok)
		return XFER_RESULT_FAILED;
	return wait_done(CALL_TIMEOUT_MS, NULL);
}

static bool clear_halt(uint32_t gen, uint8_t ep)
{
	/* CLEAR_FEATURE(ENDPOINT_HALT) to the endpoint, then reset our data toggle */
	if (control_nodata(gen, 0x02, TUSB_REQ_CLEAR_FEATURE, 0, ep) != XFER_RESULT_SUCCESS)
		return false;
	s_req.gen = gen;
	s_req.ep = ep;
	call_in_usb_task(clear_toggle_fn);
	return true;
}

static void reset_recovery(uint32_t gen)
{
	ESP_LOGW(TAG, "BOT reset recovery");
	control_nodata(gen, 0x21, BOT_REQ_RESET, 0, s_dev.itf);
	clear_halt(gen, s_dev.ep_in);
	clear_halt(gen, s_dev.ep_out);
}

/* ---------------- Bulk-Only Transport ---------------- */

typedef enum { BOT_OK = 0, BOT_CHECK = 1, BOT_ERR = -1 } bot_rc_t;

static void put_le32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static uint32_t get_le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static void put_be32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static uint32_t get_be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static bot_rc_t bot_cmd(uint32_t gen, const uint8_t *cdb, uint8_t cdb_len, bool dir_in,
                        uint8_t *data, uint32_t len)
{
	uint32_t actual = 0;
	xfer_result_t r;
	const uint32_t tag = ++s_tag;

	memset(s_cbw, 0, sizeof(s_cbw));
	put_le32(&s_cbw[0], BOT_CBW_SIGNATURE);
	put_le32(&s_cbw[4], tag);
	put_le32(&s_cbw[8], len);
	s_cbw[12] = dir_in ? 0x80 : 0x00;
	s_cbw[13] = 0;   /* LUN */
	s_cbw[14] = cdb_len;
	memcpy(&s_cbw[15], cdb, cdb_len);

	r = bulk_xfer(gen, s_dev.ep_out, s_cbw, sizeof(s_cbw), NULL);
	if (r != XFER_RESULT_SUCCESS) {
		if (r == XFER_RESULT_STALLED)
			reset_recovery(gen);
		return BOT_ERR;
	}

	/* Data phase, split into transfers of at most XFER_CHUNK (multiple of mps) */
	uint32_t done = 0;
	while (done < len) {
		const uint16_t n = (uint16_t)((len - done) > XFER_CHUNK ? XFER_CHUNK : (len - done));
		r = bulk_xfer(gen, dir_in ? s_dev.ep_in : s_dev.ep_out, data + done, n, &actual);
		if (r == XFER_RESULT_STALLED) {
			clear_halt(gen, dir_in ? s_dev.ep_in : s_dev.ep_out);
			break;
		}
		if (r != XFER_RESULT_SUCCESS) {
			if (s_dev.attached && s_dev.gen == gen)
				reset_recovery(gen);
			return BOT_ERR;
		}
		done += actual;
		if (actual < n)
			break;   /* short packet: device ended the data phase */
	}

	/* Status phase */
	for (int attempt = 0; attempt < 2; attempt++) {
		r = bulk_xfer(gen, s_dev.ep_in, s_csw, sizeof(s_csw), &actual);
		if (r == XFER_RESULT_STALLED) {
			clear_halt(gen, s_dev.ep_in);
			continue;
		}
		break;
	}
	if (r != XFER_RESULT_SUCCESS || actual != sizeof(s_csw) ||
	    get_le32(&s_csw[0]) != BOT_CSW_SIGNATURE || get_le32(&s_csw[4]) != tag) {
		if (s_dev.attached && s_dev.gen == gen)
			reset_recovery(gen);
		return BOT_ERR;
	}
	switch (s_csw[12]) {
	case 0:
		return BOT_OK;
	case 1:
		return BOT_CHECK;
	default:
		reset_recovery(gen);   /* phase error */
		return BOT_ERR;
	}
}

/* ---------------- SCSI ---------------- */

static bot_rc_t scsi_request_sense(uint32_t gen, uint8_t *key, uint8_t *asc, uint8_t *ascq)
{
	const uint8_t cdb[6] = { 0x03, 0, 0, 0, 18, 0 };
	memset(s_small, 0, 18);
	bot_rc_t rc = bot_cmd(gen, cdb, 6, true, s_small, 18);
	if (rc == BOT_OK) {
		*key = s_small[2] & 0x0F;
		*asc = s_small[12];
		*ascq = s_small[13];
	}
	return rc;
}

/* Command with sense handling: CHECK CONDITION -> REQUEST SENSE logged. */
static bot_rc_t scsi_cmd(uint32_t gen, const uint8_t *cdb, uint8_t cdb_len, bool dir_in,
                         uint8_t *data, uint32_t len, bool quiet)
{
	bot_rc_t rc = bot_cmd(gen, cdb, cdb_len, dir_in, data, len);
	if (rc == BOT_CHECK) {
		uint8_t key = 0, asc = 0, ascq = 0;
		if (scsi_request_sense(gen, &key, &asc, &ascq) == BOT_OK && !quiet)
			ESP_LOGW(TAG, "SCSI %02X failed: sense key %X asc %02X ascq %02X", cdb[0], key, asc, ascq);
	}
	return rc;
}

static void trim_copy(char *dst, const uint8_t *src, int n)
{
	memcpy(dst, src, n);
	dst[n] = 0;
	for (int i = n - 1; i >= 0 && (dst[i] == ' ' || dst[i] == 0); i--)
		dst[i] = 0;
}

static bool scsi_init(uint32_t gen)
{
	/* INQUIRY */
	const uint8_t inq[6] = { 0x12, 0, 0, 0, 36, 0 };
	memset(s_small, 0, 36);
	if (scsi_cmd(gen, inq, 6, true, s_small, 36, false) != BOT_OK) {
		ESP_LOGE(TAG, "INQUIRY failed");
		return false;
	}
	trim_copy(s_info.vendor, &s_small[8], 8);
	trim_copy(s_info.product, &s_small[16], 16);
	trim_copy(s_info.revision, &s_small[32], 4);

	/* TEST UNIT READY until the medium is ready (some sticks need a few seconds) */
	const uint8_t tur[6] = { 0 };
	bool unit_ready = false;
	for (int i = 0; i < 25 && s_dev.attached && s_dev.gen == gen; i++) {
		bot_rc_t rc = scsi_cmd(gen, tur, 6, false, NULL, 0, true);
		if (rc == BOT_OK) {
			unit_ready = true;
			break;
		}
		vTaskDelay(pdMS_TO_TICKS(200));
	}
	if (!unit_ready) {
		ESP_LOGE(TAG, "unit not ready");
		return false;
	}

	/* READ CAPACITY(10) */
	const uint8_t cap[10] = { 0x25 };
	for (int i = 0; i < 3; i++) {
		memset(s_small, 0, 8);
		if (scsi_cmd(gen, cap, 10, true, s_small, 8, i < 2) == BOT_OK) {
			const uint32_t last = get_be32(&s_small[0]);
			s_info.block_size = get_be32(&s_small[4]);
			s_info.block_count = (last == 0xFFFFFFFFu) ? 0xFFFFFFFFu : last + 1;
			if (s_info.block_size < 512 || s_info.block_size > FF_MAX_SS) {
				ESP_LOGE(TAG, "unsupported block size %u", (unsigned)s_info.block_size);
				return false;
			}
			return true;
		}
		vTaskDelay(pdMS_TO_TICKS(100));
	}
	ESP_LOGE(TAG, "READ CAPACITY failed");
	return false;
}

static bool scsi_rw(bool write, uint8_t *buf, uint32_t lba, uint32_t count)
{
	const uint32_t gen = s_dev.gen;
	const uint32_t bs = s_info.block_size;
	const uint32_t max_blocks = CMD_MAX_BYTES / bs;

	while (count) {
		const uint32_t n = count > max_blocks ? max_blocks : count;
		uint8_t cdb[10] = { write ? 0x2A : 0x28, 0 };
		put_be32(&cdb[2], lba);
		cdb[7] = (uint8_t)(n >> 8);
		cdb[8] = (uint8_t)n;
		bot_rc_t rc = BOT_ERR;
		for (int attempt = 0; attempt < 2 && s_dev.ready && s_dev.gen == gen; attempt++) {
			rc = scsi_cmd(gen, cdb, 10, !write, buf, n * bs, false);
			if (rc == BOT_OK)
				break;
		}
		if (rc != BOT_OK)
			return false;
		buf += n * bs;
		lba += n;
		count -= n;
	}
	return true;
}

/* ---------------- TinyUSB class driver ---------------- */

static bool msch_init(void) { return true; }
static bool msch_deinit(void) { return true; }

static uint16_t msch_open(uint8_t rhport, uint8_t daddr, const tusb_desc_interface_t *itf, uint16_t max_len)
{
	(void)rhport;
	if (itf->bInterfaceClass != MSC_CLASS || itf->bInterfaceProtocol != MSC_PROTOCOL_BOT)
		return 0;
	if (s_dev.attached) {
		ESP_LOGW(TAG, "dev %u: second mass storage device ignored", daddr);
		return 0;
	}
	const uint16_t drv_len = sizeof(tusb_desc_interface_t) + itf->bNumEndpoints * sizeof(tusb_desc_endpoint_t);
	if (drv_len > max_len || itf->bNumEndpoints < 2)
		return 0;

	uint8_t ep_in = 0, ep_out = 0;
	uint16_t mps = 0;
	const uint8_t *p = tu_desc_next(itf);
	for (int i = 0; i < itf->bNumEndpoints; i++, p = tu_desc_next(p)) {
		const tusb_desc_endpoint_t *ep = (const tusb_desc_endpoint_t *)p;
		if (ep->bDescriptorType != TUSB_DESC_ENDPOINT || ep->bmAttributes.xfer != TUSB_XFER_BULK)
			continue;
		if (!tuh_edpt_open(daddr, ep))
			return 0;
		if (tu_edpt_dir(ep->bEndpointAddress) == TUSB_DIR_IN)
			ep_in = ep->bEndpointAddress;
		else
			ep_out = ep->bEndpointAddress;
		mps = tu_edpt_packet_size(ep);
	}
	if (!ep_in || !ep_out)
		return 0;

	s_dev.daddr = daddr;
	s_dev.itf = itf->bInterfaceNumber;
	s_dev.ep_in = ep_in;
	s_dev.ep_out = ep_out;
	s_dev.mps = mps;
	return drv_len;
}

static bool msch_set_config(uint8_t daddr, uint8_t itf_num)
{
	if (daddr == s_dev.daddr && !s_dev.attached) {
		s_dev.gen++;
		s_dev.attached = true;
		tuh_vid_pid_get(daddr, &s_info.vid, &s_info.pid);
		const evq_t ev = EVQ_ATTACH;
		xQueueSend(s_evq, &ev, 0);
	}
	usbh_driver_set_config_complete(daddr, itf_num);
	return true;
}

static bool msch_xfer_cb(uint8_t daddr, uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
	(void)ep_addr;
	if (daddr == s_dev.daddr && s_pending) {
		s_pending = false;
		s_res = result;
		s_actual = xferred_bytes;
		xSemaphoreGive(s_done);
	}
	return true;
}

static void msch_close(uint8_t daddr)
{
	if (daddr != s_dev.daddr || !s_dev.attached)
		return;
	s_dev.attached = false;
	s_dev.ready = false;
	xEventGroupClearBits(s_flags, FLAG_READY);
	if (s_pending) {
		s_pending = false;
		s_res = XFER_RESULT_FAILED;
		s_actual = 0;
		xSemaphoreGive(s_done);
	}
	const evq_t ev = EVQ_DETACH;
	xQueueSend(s_evq, &ev, 0);
}

static const usbh_class_driver_t s_msc_driver = {
	.name = "MSC",
	.init = msch_init,
	.deinit = msch_deinit,
	.open = msch_open,
	.set_config = msch_set_config,
	.xfer_cb = msch_xfer_cb,
	.close = msch_close,
};

usbh_class_driver_t const *usbh_app_driver_get_cb(uint8_t *driver_count)
{
	*driver_count = 1;
	return &s_msc_driver;
}

/* ---------------- usb_msc task: enumeration and events ---------------- */

static void usb_msc_task(void *arg)
{
	(void)arg;
	evq_t ev;
	for (;;) {
		xQueueReceive(s_evq, &ev, portMAX_DELAY);
		if (ev == EVQ_ATTACH) {
			const uint32_t gen = s_dev.gen;
			ESP_LOGI(TAG, "mass storage device %u (%04x:%04x), bulk mps %u", s_dev.daddr,
			         s_info.vid, s_info.pid, s_dev.mps);
			xSemaphoreTake(s_lock, portMAX_DELAY);
			const bool ok = scsi_init(gen);
			if (ok && s_dev.attached && s_dev.gen == gen)
				s_dev.ready = true;
			xSemaphoreGive(s_lock);
			if (s_dev.ready) {
				ESP_LOGI(TAG, "%s %s %s: %u blocks of %u bytes (%llu MB)", s_info.vendor, s_info.product,
				         s_info.revision, (unsigned)s_info.block_count, (unsigned)s_info.block_size,
				         (unsigned long long)s_info.block_count * s_info.block_size / (1024 * 1024));
				xEventGroupSetBits(s_flags, FLAG_READY);
				if (s_cfg.event_cb)
					s_cfg.event_cb(USB_MSC_EVENT_CONNECTED, s_cfg.user_ctx);
			}
		} else {
			ESP_LOGI(TAG, "mass storage device removed");
			if (s_cfg.event_cb)
				s_cfg.event_cb(USB_MSC_EVENT_DISCONNECTED, s_cfg.user_ctx);
		}
	}
}

/* ---------------- FatFs diskio ---------------- */

static BYTE s_pdrv = FF_DRV_NOT_USED;
static uint32_t s_mounted_gen;   /* gen seen by the last disk_initialize */
static FATFS *s_fs;
static char s_base_path[16];
static char s_drv[3];

static DSTATUS msc_disk_status(BYTE pdrv)
{
	(void)pdrv;
	if (!s_dev.ready)
		return STA_NOINIT | STA_NODISK;
	/* A different (or re-plugged) drive: make FatFs remount the volume */
	return (s_mounted_gen == s_dev.gen) ? 0 : STA_NOINIT;
}

static DSTATUS msc_disk_initialize(BYTE pdrv)
{
	(void)pdrv;
	if (!s_dev.ready)
		return STA_NOINIT | STA_NODISK;
	s_mounted_gen = s_dev.gen;
	return 0;
}

static DRESULT msc_disk_rw(bool write, BYTE *buff, uint32_t sector, UINT count)
{
	if (!s_dev.ready || s_mounted_gen != s_dev.gen)
		return RES_NOTRDY;
	xSemaphoreTake(s_lock, portMAX_DELAY);
	const bool ok = s_dev.ready && scsi_rw(write, buff, sector, count);
	xSemaphoreGive(s_lock);
	if (ok)
		return RES_OK;
	return s_dev.ready ? RES_ERROR : RES_NOTRDY;
}

static DRESULT msc_disk_read(BYTE pdrv, BYTE *buff, uint32_t sector, UINT count)
{
	(void)pdrv;
	return msc_disk_rw(false, buff, sector, count);
}

static DRESULT msc_disk_write(BYTE pdrv, const BYTE *buff, uint32_t sector, UINT count)
{
	(void)pdrv;
	return msc_disk_rw(true, (BYTE *)buff, sector, count);
}

static DRESULT msc_disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
	(void)pdrv;
	if (!s_dev.ready)
		return RES_NOTRDY;
	switch (cmd) {
	case CTRL_SYNC: {
		/* SYNCHRONIZE CACHE(10); many sticks reject it, that is fine */
		const uint8_t cdb[10] = { 0x35 };
		xSemaphoreTake(s_lock, portMAX_DELAY);
		scsi_cmd(s_dev.gen, cdb, 10, false, NULL, 0, true);
		xSemaphoreGive(s_lock);
		return RES_OK;
	}
	case GET_SECTOR_COUNT:
		*(LBA_t *)buff = s_info.block_count;
		return RES_OK;
	case GET_SECTOR_SIZE:
		*(WORD *)buff = (WORD)s_info.block_size;
		return RES_OK;
	case GET_BLOCK_SIZE:
		*(DWORD *)buff = 1;
		return RES_OK;
	case CTRL_TRIM:
		return RES_OK;
	default:
		return RES_PARERR;
	}
}

static const ff_diskio_impl_t s_diskio = {
	.init = msc_disk_initialize,
	.status = msc_disk_status,
	.read = msc_disk_read,
	.write = msc_disk_write,
	.ioctl = msc_disk_ioctl,
};

/* ---------------- Public API ---------------- */

esp_err_t usb_msc_init(const usb_msc_config_t *config)
{
	if (s_lock)
		return ESP_ERR_INVALID_STATE;
	if (config)
		s_cfg = *config;
	else
		s_cfg = (usb_msc_config_t)USB_MSC_CONFIG_DEFAULT();

	s_lock = xSemaphoreCreateMutex();
	s_done = xSemaphoreCreateBinary();
	s_call = xSemaphoreCreateBinary();
	s_evq = xQueueCreate(8, sizeof(evq_t));
	s_flags = xEventGroupCreate();
	if (!s_lock || !s_done || !s_call || !s_evq || !s_flags)
		return ESP_ERR_NO_MEM;
	if (xTaskCreatePinnedToCore(usb_msc_task, "usb_msc", 4096, NULL, 4, NULL, tskNO_AFFINITY) != pdPASS)
		return ESP_ERR_NO_MEM;

	if (s_cfg.start_host)
		return usb_msc_host_start(s_cfg.host_task_core, s_cfg.host_task_priority);
	return ESP_OK;
}

esp_err_t usb_msc_mount(const char *base_path, size_t max_files)
{
	if (!s_lock)
		return ESP_ERR_INVALID_STATE;
	if (s_fs)
		return ESP_ERR_INVALID_STATE;
	if (strlen(base_path) >= sizeof(s_base_path))
		return ESP_ERR_INVALID_ARG;

	BYTE pdrv;
	esp_err_t err = ff_diskio_get_drive(&pdrv);
	if (err != ESP_OK)
		return err;
	ff_diskio_register(pdrv, &s_diskio);
	s_drv[0] = (char)('0' + pdrv);
	s_drv[1] = ':';
	s_drv[2] = 0;

	const esp_vfs_fat_conf_t conf = { .base_path = base_path, .fat_drive = s_drv, .max_files = max_files };
	FATFS *fs = NULL;
	err = esp_vfs_fat_register(&conf, &fs);
	if (err != ESP_OK) {
		ff_diskio_unregister(pdrv);
		return err;
	}
	/* Lazy mount: FatFs mounts on first access (or now, if a drive is present) */
	FRESULT fr = f_mount(fs, s_drv, s_dev.ready ? 1 : 0);
	if (fr != FR_OK && fr != FR_NOT_READY) {
		ESP_LOGE(TAG, "f_mount failed (%d)%s", fr, fr == FR_NO_FILESYSTEM ? ": no FAT filesystem (exFAT?)" : "");
		/* keep it registered: a different drive may be plugged in later */
	}
	s_fs = fs;
	s_pdrv = pdrv;
	strcpy(s_base_path, base_path);
	ESP_LOGI(TAG, "registered on %s (drive %s)", base_path, s_drv);
	return ESP_OK;
}

esp_err_t usb_msc_unmount(void)
{
	if (!s_fs)
		return ESP_ERR_INVALID_STATE;
	f_mount(NULL, s_drv, 0);
	esp_vfs_fat_unregister_path(s_base_path);
	ff_diskio_unregister(s_pdrv);
	s_fs = NULL;
	s_pdrv = FF_DRV_NOT_USED;
	return ESP_OK;
}

bool usb_msc_is_connected(void)
{
	return s_dev.ready;
}

bool usb_msc_is_mounted(void)
{
	return s_fs != NULL && s_fs->fs_type != 0 && s_dev.ready && s_mounted_gen == s_dev.gen;
}

bool usb_msc_wait_connected(uint32_t timeout_ms)
{
	if (!s_flags)
		return false;
	return (xEventGroupWaitBits(s_flags, FLAG_READY, pdFALSE, pdTRUE, pdMS_TO_TICKS(timeout_ms)) & FLAG_READY) != 0;
}

esp_err_t usb_msc_get_info(usb_msc_info_t *info)
{
	if (!s_dev.ready)
		return ESP_ERR_NOT_FOUND;
	*info = s_info;
	return ESP_OK;
}

int usb_msc_fat_drive(void)
{
	return s_fs ? (int)s_pdrv : -1;
}
