/*
 * P4-DOS BIOS SETUP: settings kept in NVS and the full-screen, keyboard-only setup utility
 * in the style of a PC BIOS of the late 1980s and early 1990s (blue screen, double-line
 * frame, a menu bar of pages, an item help panel, pop-up option lists and Y/N dialogs).
 *
 * Entered with DEL (or F2) during the POST, or with SETUP from the BIOS monitor.
 * Keys: arrows, Tab, Enter, +/- (PgUp/PgDn), F1 help, F9 defaults, F10 save, Esc.
 */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <time.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_system.h"
#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_psram.h"
#include "esp_flash.h"
#include "esp_memory_utils.h"
#include "nvs.h"
#include "ssh_server.h"
#include "bios.h"

#define SETUP_VERSION 1

bios_setup_t g_setup;

static const bios_setup_t s_defaults = {
	.version = SETUP_VERSION,
	.boot_order = 0,
	.post_wait = 1,
	.usb_wait = 2,
	.quick_boot = 0,
	.startup_files = 1,
	.numlock = 1,
	.typ_delay = 1,
	.typ_rate = 0,
	.net_enable = 1,
	.ssh_enable = 1,
	.video_mode = 0,
	.ntp_enable = 1,
	.time_zone = 2,
	.ip_static = 0,
	.ip = { 192, 168, 1, 119 },
	.netmask = { 255, 255, 255, 0 },
	.gateway = { 192, 168, 1, 1 },
	.dns = { 192, 168, 1, 1 },
};
static const char *const c_ipmode[] = { "DHCP", "Static" };

/* ---------------- choices ---------------- */

static const char *const c_boot[] = { "C: then D:", "D: then C:", "C: only", "D: only" };
static const char *const c_post[] = { "0.5 s", "1 s", "2 s", "3 s", "5 s" };
static const uint16_t v_post[] = { 500, 1000, 2000, 3000, 5000 };
static const char *const c_usb[] = { "Off", "1 s", "2.5 s", "5 s" };
static const uint16_t v_usb[] = { 0, 1000, 2500, 5000 };
static const char *const c_enable[] = { "Disabled", "Enabled" };
static const char *const c_onoff[] = { "Off", "On" };
static const char *const c_delay[] = { "250 ms", "500 ms", "750 ms", "1000 ms" };
static const uint16_t v_delay[] = { 250, 500, 750, 1000 };
static const char *const c_rate[] = { "30 chars/s", "20 chars/s", "15 chars/s", "10 chars/s" };
static const uint16_t v_rate[] = { 33, 50, 67, 100 };
static const char *const c_layout[] = { "Italian (IT)", "US English (US)", "UK English (UK)" };
static const char *const s_layout_code[] = { "IT", "US", "UK" };
static const char *const c_vmode[] = { "80x25", "160x45", "160x60", "160x80" };
/* time zones: the name shown, and the POSIX TZ rule (daylight saving included) */
static const char *const c_tz[] = {
	"UTC", "UK, Ireland, Portugal", "Central Europe", "Eastern Europe", "Moscow", "India", "China",
	"Japan", "Australia East", "US Eastern", "US Central", "US Mountain", "US Pacific", "Brazil East",
};
static const char *const v_tz[] = {
	"UTC0", "GMT0BST,M3.5.0/1,M10.5.0", "CET-1CEST,M3.5.0,M10.5.0/3", "EET-2EEST,M3.5.0/3,M10.5.0/4",
	"MSK-3", "IST-5:30", "CST-8", "JST-9", "AEST-10AEDT,M10.1.0,M4.1.0/3", "EST5EDT,M3.2.0,M11.1.0",
	"CST6CDT,M3.2.0,M11.1.0", "MST7MDT,M3.2.0,M11.1.0", "PST8PDT,M3.2.0,M11.1.0", "<-03>3",
};

#define N(a) ((int)(sizeof(a) / sizeof((a)[0])))

/* ---------------- NVS ---------------- */

static void sanitize(bios_setup_t *s)
{
	if (s->boot_order >= N(c_boot)) s->boot_order = s_defaults.boot_order;
	if (s->post_wait >= N(c_post)) s->post_wait = s_defaults.post_wait;
	if (s->usb_wait >= N(c_usb)) s->usb_wait = s_defaults.usb_wait;
	if (s->typ_delay >= N(c_delay)) s->typ_delay = s_defaults.typ_delay;
	if (s->typ_rate >= N(c_rate)) s->typ_rate = s_defaults.typ_rate;
	if (s->video_mode >= N(c_vmode)) s->video_mode = s_defaults.video_mode;
	if (s->time_zone >= N(c_tz)) s->time_zone = s_defaults.time_zone;
	s->ntp_enable = !!s->ntp_enable;
	s->quick_boot = !!s->quick_boot;
	s->startup_files = !!s->startup_files;
	s->numlock = !!s->numlock;
	s->net_enable = !!s->net_enable;
	s->ssh_enable = !!s->ssh_enable;
	s->ip_static = !!s->ip_static;
	if (s->ip_static && (s->ip[0] == 0 || s->netmask[0] == 0))
		s->ip_static = 0;   /* no usable address: DHCP */
}

void setup_load(void)
{
	g_setup = s_defaults;
	nvs_handle_t h;
	if (nvs_open("bios", NVS_READONLY, &h) == ESP_OK) {
		/* a shorter record (older BIOS) keeps the defaults of the fields added since */
		bios_setup_t s = s_defaults;
		size_t len = 0;
		if (nvs_get_blob(h, "setup", NULL, &len) == ESP_OK && len >= 1 && len <= sizeof(s) &&
		    nvs_get_blob(h, "setup", &s, &len) == ESP_OK && s.version == SETUP_VERSION) {
			g_setup = s;
			sanitize(&g_setup);
		}
		nvs_close(h);
	}
}

static bool setup_save(const bios_setup_t *s)
{
	nvs_handle_t h;
	if (nvs_open("bios", NVS_READWRITE, &h) != ESP_OK)
		return false;
	bool ok = nvs_set_blob(h, "setup", s, sizeof(*s)) == ESP_OK && nvs_commit(h) == ESP_OK;
	nvs_close(h);
	return ok;
}

/* Writing the flash (NVS) disables the cache: the calling task's stack must be in internal
 * RAM. A program's may be in PSRAM (seen: IPCONFIG /STATIC, assert in cache_utils.c), so then
 * the work is done by a short task with an internal stack, the caller waiting for it. */
typedef struct {
	void (*fn)(void *);
	void *arg;
	TaskHandle_t caller;
} flash_job_t;

static void flash_job(void *p)
{
	flash_job_t *j = p;
	j->fn(j->arg);
	xTaskNotifyGive(j->caller);
	vTaskDelete(NULL);
}

void bios_flash_call(void (*fn)(void *), void *arg)
{
	if (esp_ptr_internal(&fn)) {   /* this stack is internal already */
		fn(arg);
		return;
	}
	flash_job_t j = { fn, arg, xTaskGetCurrentTaskHandle() };
	if (xTaskCreatePinnedToCore(flash_job, "flash", 4096, &j, uxTaskPriorityGet(NULL), NULL, 0) != pdPASS)
		return;
	ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
}

static void store_job(void *arg)
{
	*(bool *)arg = setup_save(&g_setup);
}

bool setup_store(void)
{
	g_setup.version = SETUP_VERSION;
	bool ok = false;
	bios_flash_call(store_job, &ok);
	return ok;
}

void setup_apply(void)
{
	/* the clock counts UTC; local time (DATE, TIME, file dates) follows the zone */
	setenv("TZ", v_tz[g_setup.time_zone], 1);
	tzset();
	kbd_set_typematic(v_delay[g_setup.typ_delay], v_rate[g_setup.typ_rate]);
	kbd_set_numlock(g_setup.numlock);
	if (con_get_mode() != g_setup.video_mode)
		con_set_mode(g_setup.video_mode);
}

uint32_t setup_post_wait_ms(void) { return v_post[g_setup.post_wait]; }
uint32_t setup_usb_wait_ms(void) { return v_usb[g_setup.usb_wait]; }

/* ---------------- colours and drawing ---------------- */

#define A(fg, bg)   P4DOS_ATTR(P4DOS_##fg, P4DOS_##bg)
#define A_BAR       A(BLACK, CYAN)          /* title bar, menu bar, key legend */
#define A_BAR_KEY   A(WHITE, CYAN)
#define A_TAB       A(WHITE, BLUE)          /* the page shown */
#define A_FRAME     A(WHITE, BLUE)
#define A_TEXT      A(LIGHTGRAY, BLUE)
#define A_VALUE     A(WHITE, BLUE)
#define A_INFO      A(LIGHTCYAN, BLUE)
#define A_GROUP     A(YELLOW, BLUE)
#define A_SEL       A(BLUE, LIGHTGRAY)      /* the selected field */
#define A_HELP      A(LIGHTCYAN, BLUE)
#define A_SHADOW    A(DARKGRAY, BLACK)
#define A_POP       A(BLACK, LIGHTGRAY)     /* option list */
#define A_POP_SEL   A(WHITE, BLUE)
#define A_DLG       A(WHITE, RED)           /* Y/N dialog */
#define A_DLG_BTN   A(RED, LIGHTGRAY)

/* CP437 line drawing */
#define D_H   "\xCD"
#define D_V   '\xBA'
#define S_H   '\xC4'
#define S_V   '\xB3'

static void put(int x, int y, const char *s, uint8_t a)
{
	con_putcells(x, y, s, strlen(s), a);
}

static void fill(int x, int y, int w, char c, uint8_t a)
{
	char buf[80];
	if (w > 80)
		w = 80;
	if (w <= 0)
		return;
	memset(buf, c, w);
	con_putcells(x, y, buf, w, a);
}

/* a box: double or single line, interior cleared */
static void box(int x, int y, int w, int h, bool dbl, uint8_t a)
{
	const char tl = dbl ? '\xC9' : '\xDA', tr = dbl ? '\xBB' : '\xBF';
	const char bl = dbl ? '\xC8' : '\xC0', br = dbl ? '\xBC' : '\xD9';
	const char hz = dbl ? '\xCD' : '\xC4', vt = dbl ? '\xBA' : '\xB3';
	char row[80];
	memset(row, hz, w);
	row[0] = tl;
	row[w - 1] = tr;
	con_putcells(x, y, row, w, a);
	memset(row, ' ', w);
	row[0] = row[w - 1] = vt;
	for (int r = 1; r < h - 1; r++)
		con_putcells(x, y + r, row, w, a);
	memset(row, hz, w);
	row[0] = bl;
	row[w - 1] = br;
	con_putcells(x, y + h - 1, row, w, a);
}

static void shadow(int x, int y, int w, int h)
{
	con_attr_rect(x + w, y + 1, 2, h, A_SHADOW);
	con_attr_rect(x + 2, y + h, w, 1, A_SHADOW);
}

static void center(int y, int x0, int x1, const char *s, uint8_t a)
{
	int n = strlen(s);
	put(x0 + (x1 - x0 - n) / 2, y, s, a);
}

/* ---------------- information items ---------------- */

static void i_version(char *o, size_t m) { snprintf(o, m, "%s  (%s)", BIOS_VERSION, __DATE__); }
static void i_board(char *o, size_t m) { snprintf(o, m, "%s", BIOS_BOARD); }
static void i_cpu(char *o, size_t m)
{
	esp_chip_info_t ci;
	esp_chip_info(&ci);
	snprintf(o, m, "ESP32-P4 rev v%d.%d, %d cores", ci.revision / 100, ci.revision % 100, ci.cores);
}
static void i_speed(char *o, size_t m) { snprintf(o, m, "%d MHz", CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ); }
static void i_iram(char *o, size_t m)
{
	snprintf(o, m, "%u KB", (unsigned)(heap_caps_get_total_size(MALLOC_CAP_INTERNAL) / 1024));
}
static void i_psram(char *o, size_t m) { snprintf(o, m, "%u KB", (unsigned)(esp_psram_get_size() / 1024)); }
static void i_flash(char *o, size_t m)
{
	uint32_t sz = 0;
	esp_flash_get_size(NULL, &sz);
	snprintf(o, m, "%u KB", (unsigned)(sz / 1024));
}
static void i_video(char *o, size_t m)
{
	snprintf(o, m, con_hdmi_ok() ? "HDMI 1280x720" : "Not available");
}
static void drive(char *o, size_t m, int letter, const char *what)
{
	p4dos_drive_info_t di = { .size = sizeof(di) };
	if (disk_info(letter, &di) == 0)
		snprintf(o, m, "%s %llu MB %s", what, (unsigned long long)(di.total_bytes / (1024 * 1024)), di.fs_type);
	else
		snprintf(o, m, "%s, not present", what);
}
static void i_drive_c(char *o, size_t m) { drive(o, m, 'C', "microSD"); }
static void i_drive_d(char *o, size_t m) { drive(o, m, 'D', "USB"); }
static void i_sysfile(char *o, size_t m) { snprintf(o, m, "\\P4DOS\\KERNEL.ELF"); }
static void i_kbd(char *o, size_t m) { snprintf(o, m, "USB HID, boot protocol"); }

static p4dos_net_info_t netinfo(void)
{
	p4dos_net_info_t ni = { .size = sizeof(ni) };
	net_info(&ni);
	return ni;
}
static void i_link(char *o, size_t m)
{
	p4dos_net_info_t ni = netinfo();
	if (!(ni.flags & P4DOS_NET_ENABLED))
		snprintf(o, m, g_setup.net_enable ? "Not available" : "Disabled");
	else if (!(ni.flags & P4DOS_NET_LINK))
		snprintf(o, m, "No cable");
	else
		snprintf(o, m, "%lu Mbps", (unsigned long)ni.speed_mbps);
}
static void i_ip(char *o, size_t m)
{
	p4dos_net_info_t ni = netinfo();
	snprintf(o, m, "%s", ni.flags & P4DOS_NET_IP ? ni.ip : (ni.flags & P4DOS_NET_LINK ? "Waiting for DHCP" : "-"));
}
static void i_mask(char *o, size_t m) { p4dos_net_info_t ni = netinfo(); snprintf(o, m, "%s", ni.flags & P4DOS_NET_IP ? ni.netmask : "-"); }
static void i_gw(char *o, size_t m) { p4dos_net_info_t ni = netinfo(); snprintf(o, m, "%s", ni.flags & P4DOS_NET_IP ? ni.gateway : "-"); }
static void i_mac(char *o, size_t m) { p4dos_net_info_t ni = netinfo(); snprintf(o, m, "%s", ni.mac[0] ? ni.mac : "-"); }
static void i_ntp(char *o, size_t m)
{
	time_t when;
	if (!g_setup.ntp_enable)
		snprintf(o, m, "Disabled");
	else if (net_time_synced(&when)) {
		struct tm tm;
		localtime_r(&when, &tm);
		snprintf(o, m, "Set at %02d:%02d:%02d from pool.ntp.org", tm.tm_hour, tm.tm_min, tm.tm_sec);
	} else
		snprintf(o, m, "Waiting for the network");
}
static void i_login(char *o, size_t m)
{
	p4dos_net_info_t ni = netinfo();
	if (ni.flags & P4DOS_NET_SSH)
		snprintf(o, m, "p4dos@%s, port 22", ni.ip);
	else
		snprintf(o, m, "Not running");
}

/* ---------------- pages ---------------- */

typedef enum { IT_GAP, IT_GROUP, IT_INFO, IT_CHOICE, IT_DATE, IT_TIME, IT_ACTION, IT_IPADDR } itype_t;
enum { ACT_SAVE_EXIT = 1, ACT_DISCARD_EXIT, ACT_DISCARD, ACT_DEFAULTS, ACT_PASSWORD };

typedef struct {
	itype_t type;
	const char *label;
	const char *help;
	uint8_t *val;             /* IT_IPADDR: the 4 bytes */
	const char *const *choices;
	int nchoices;
	void (*info)(char *out, size_t max);
	int action;
} item_t;

static bios_setup_t s_edit;     /* the values being edited */
static uint8_t s_layout;        /* keyboard layout being edited (index into c_layout) */
static int64_t s_tdelta;        /* edited date/time minus the clock, seconds */
static char s_newpw[32];        /* SSH password typed in Setup, saved with the settings */
static bool s_time_changed;

#define CHOICE(lbl, field, ch, hlp) \
	{ .type = IT_CHOICE, .label = lbl, .help = hlp, .val = &s_edit.field, .choices = ch, .nchoices = N(ch) }
#define INFO(lbl, fn) { .type = IT_INFO, .label = lbl, .info = fn }

static const item_t p_main[] = {
	{ .type = IT_DATE, .label = "System Date", .help = "Month, day and year.\n\nTab or Enter moves between the fields, + and - change "
	  "the one shown.\n\nThe board has no battery: the clock keeps time across a reset, not across a "
	  "power-off." },
	{ .type = IT_TIME, .label = "System Time", .help = "Hours, minutes and seconds (24 hour clock).\n\nTab or Enter moves between the "
	  "fields, + and - change the one shown." },
	CHOICE("Time Zone", time_zone, c_tz,
	       "The local time shown and used for file dates, daylight saving time included.\n\nThe "
	       "clock itself counts UTC: the internet time (Network page) needs no change."),
	CHOICE("Text Mode", video_mode, c_vmode,
	       "Columns and rows of the console on HDMI.\n\n80x25: large characters. 160x45: the VGA 8x16 "
	       "font at its size. 160x60: an 8x12 font. 160x80: an 8x8 font, the smallest.\n\nMODE in P4-DOS changes it until the next reset. "
	       "Setup itself is always 80x25."),
	{ .type = IT_GAP },
	{ .type = IT_GROUP, .label = "System Information" },
	INFO("BIOS Version", i_version),
	INFO("Board", i_board),
	INFO("Processor", i_cpu),
	INFO("CPU Speed", i_speed),
	INFO("Internal RAM", i_iram),
	INFO("PSRAM", i_psram),
	INFO("Flash", i_flash),
	INFO("Video", i_video),
	INFO("Drive C:", i_drive_c),
	INFO("Drive D:", i_drive_d),
};

static const item_t p_boot[] = {
	CHOICE("Boot Device Order", boot_order, c_boot,
	       "The drives searched for \\P4DOS\\KERNEL.ELF, in order.\n\nC: is the microSD card, D: the USB "
	       "flash drive."),
	CHOICE("POST Key Wait", post_wait, c_post,
	       "How long the POST waits for DEL (Setup), ESC (monitor), F5 or F8 before booting."),
	CHOICE("USB Drive Detection", usb_wait, c_usb,
	       "How long the POST waits for a USB flash drive to be ready.\n\nOff boots faster; D: still "
	       "appears later when the drive is ready."),
	CHOICE("Quick Boot", quick_boot, c_enable, "Enabled skips the PSRAM test during the POST."),
	CHOICE("Startup Files", startup_files, c_enable,
	       "Enabled: P4-DOS runs CONFIG.SYS and AUTOEXEC.BAT from the boot drive.\n\nF5 during the POST "
	       "skips them once, F8 asks for each line."),
	{ .type = IT_GAP },
	{ .type = IT_GROUP, .label = "Boot Information" },
	INFO("System File", i_sysfile),
};

static const item_t p_kbd[] = {
	{ .type = IT_CHOICE, .label = "Keyboard Layout", .help = "The layout of the USB keyboard.\n\nKEYB in P4-DOS "
	  "changes it too.", .val = &s_layout, .choices = c_layout, .nchoices = N(c_layout) },
	CHOICE("Num Lock at Boot", numlock, c_onoff, "The state of Num Lock when the system starts."),
	CHOICE("Typematic Delay", typ_delay, c_delay, "How long a key is held before it starts to repeat."),
	CHOICE("Typematic Rate", typ_rate, c_rate, "How fast a held key repeats."),
	{ .type = IT_GAP },
	{ .type = IT_GROUP, .label = "Keyboard Information" },
	INFO("Interface", i_kbd),
};

static const item_t p_net[] = {
	CHOICE("Ethernet", net_enable, c_enable,
	       "The Ethernet port, with an address from DHCP.\n\nDisabled saves about 50 KB of internal RAM."),
	CHOICE("SSH File Server", ssh_enable, c_enable,
	       "SFTP and SCP on port 22, user p4dos. The drives are /C and /D.\n\nFrom the PC:\nscp FILE "
	       "p4dos@IP:/C/P4DOS/BIN/"),
	CHOICE("Internet Time (NTP)", ntp_enable, c_enable,
	       "Sets the clock from pool.ntp.org when the network is up, then every hour.\n\nThe time "
	       "zone is on the Main page."),
	CHOICE("IP Address Mode", ip_static, c_ipmode,
	       "DHCP: the address comes from the router.\n\nStatic: the board always has the address "
	       "below, with that netmask, gateway and DNS server (IPCONFIG /STATIC and /DHCP in P4-DOS "
	       "change it too, at once)."),
	{ .type = IT_IPADDR, .label = "Static IP Address", .val = s_edit.ip, .help = "The board's address when the mode "
	  "is Static.\n\nTab or Enter moves between the four numbers, digits type one, + and - change it. "
	  "Pick one outside the router's DHCP range." },
	{ .type = IT_IPADDR, .label = "Static Netmask", .val = s_edit.netmask, .help = "Usually 255.255.255.0." },
	{ .type = IT_IPADDR, .label = "Static Gateway", .val = s_edit.gateway, .help = "The router's address." },
	{ .type = IT_IPADDR, .label = "Static DNS Server", .val = s_edit.dns, .help = "Usually the router's address too "
	  "(or 8.8.8.8, 1.1.1.1)." },
	{ .type = IT_ACTION, .label = "SSH Password", .help = "Sets the password of the user p4dos (until set: "
	  "p4dos). It is saved with the settings.", .action = ACT_PASSWORD },
	{ .type = IT_GAP },
	{ .type = IT_GROUP, .label = "Network Status" },
	INFO("Link", i_link),
	INFO("IP Address", i_ip),
	INFO("Netmask", i_mask),
	INFO("Gateway", i_gw),
	INFO("MAC Address", i_mac),
	INFO("SSH Login", i_login),
	INFO("Internet Time", i_ntp),
};

static const item_t p_exit[] = {
	{ .type = IT_ACTION, .label = "Save Changes and Exit", .help = "Saves the settings and restarts the system with them.", .action = ACT_SAVE_EXIT },
	{ .type = IT_ACTION, .label = "Discard Changes and Exit", .help = "Leaves Setup without saving; the boot goes on.", .action = ACT_DISCARD_EXIT },
	{ .type = IT_ACTION, .label = "Discard Changes", .help = "Puts back the settings saved last, without leaving Setup.", .action = ACT_DISCARD },
	{ .type = IT_ACTION, .label = "Load Setup Defaults", .help = "Sets every item to its default value. Nothing is saved until you "
	  "choose to.", .action = ACT_DEFAULTS },
};

typedef struct {
	const char *name;
	const item_t *items;
	int n;
} page_t;

static const page_t s_pages[] = {
	{ "Main", p_main, N(p_main) },
	{ "Boot", p_boot, N(p_boot) },
	{ "Keyboard", p_kbd, N(p_kbd) },
	{ "Network", p_net, N(p_net) },
	{ "Exit", p_exit, N(p_exit) },
};
#define NPAGES N(s_pages)

static int s_page, s_sel, s_field;
static int s_typed;              /* IT_IPADDR: digits typed into the number shown */

static bool selectable(const item_t *it)
{
	return it->type == IT_CHOICE || it->type == IT_DATE || it->type == IT_TIME || it->type == IT_ACTION ||
	       it->type == IT_IPADDR;
}

/* ---------------- date and time ---------------- */

static const char *s_wday[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };

static void edited_tm(struct tm *tm)
{
	time_t t = time(NULL) + s_tdelta;
	localtime_r(&t, tm);
}

static void change_datetime(bool date, int field, int d)
{
	struct tm tm;
	edited_tm(&tm);
	if (date) {
		if (field == 0) {
			tm.tm_mon += d;
		} else if (field == 1) {
			tm.tm_mday += d;
		} else {
			tm.tm_year += d;
			if (tm.tm_year < 100) tm.tm_year = 100;   /* 2000 .. 2099 */
			if (tm.tm_year > 199) tm.tm_year = 199;
		}
		if (field != 1) {
			/* keep the day within the new month */
			static const int mdays[12] = { 31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
			while (tm.tm_mon < 0) tm.tm_mon += 12;
			tm.tm_mon %= 12;
			int y = tm.tm_year + 1900;
			int md = mdays[tm.tm_mon] - (tm.tm_mon == 1 && !((y % 4 == 0 && y % 100) || y % 400 == 0));
			if (tm.tm_mday > md) tm.tm_mday = md;
		}
	} else {
		/* wrap each field on its own, as a BIOS does */
		if (field == 0) tm.tm_hour = (tm.tm_hour + d + 24) % 24;
		else if (field == 1) tm.tm_min = (tm.tm_min + d + 60) % 60;
		else tm.tm_sec = (tm.tm_sec + d + 60) % 60;
	}
	tm.tm_isdst = -1;
	time_t nt = mktime(&tm);
	s_tdelta = (int64_t)nt - (int64_t)time(NULL);
	s_time_changed = true;
}

/* ---------------- screen ---------------- */

#define FX0 0          /* frame */
#define FY0 2
#define FY1 22
#define SPLIT 56       /* column of the help panel's frame */
#define LX 3           /* labels */
#define VX 26          /* values */
#define IY 4           /* first item row */

static void draw_value(const item_t *it, int y, bool sel)
{
	char buf[64];
	fill(VX, y, SPLIT - VX - 1, ' ', A_TEXT);
	switch (it->type) {
	case IT_INFO:
		it->info(buf, sizeof(buf));
		buf[SPLIT - VX - 2] = 0;
		put(VX, y, buf, A_INFO);
		break;
	case IT_CHOICE:
		put(VX, y, "[", A_VALUE);
		snprintf(buf, sizeof(buf), "%s", it->choices[*it->val]);
		put(VX + 1, y, buf, sel ? A_SEL : A_VALUE);
		put(VX + 1 + strlen(buf), y, "]", A_VALUE);
		break;
	case IT_DATE:
	case IT_TIME: {
		struct tm tm;
		edited_tm(&tm);
		char f[3][12];
		int x = VX;
		put(x++, y, "[", A_VALUE);
		if (it->type == IT_DATE) {
			put(x, y, s_wday[tm.tm_wday], A_VALUE);
			x += 4;
			snprintf(f[0], 12, "%02d", tm.tm_mon + 1);
			snprintf(f[1], 12, "%02d", tm.tm_mday);
			snprintf(f[2], 12, "%04d", tm.tm_year + 1900);
		} else {
			snprintf(f[0], 12, "%02d", tm.tm_hour);
			snprintf(f[1], 12, "%02d", tm.tm_min);
			snprintf(f[2], 12, "%02d", tm.tm_sec);
		}
		for (int i = 0; i < 3; i++) {
			put(x, y, f[i], sel && s_field == i ? A_SEL : A_VALUE);
			x += strlen(f[i]);
			if (i < 2)
				put(x++, y, it->type == IT_DATE ? "/" : ":", A_VALUE);
		}
		put(x, y, "]", A_VALUE);
		break;
	}
	case IT_IPADDR: {
		int x = VX;
		put(x++, y, "[", A_VALUE);
		for (int i = 0; i < 4; i++) {
			char f[4];
			snprintf(f, sizeof f, "%3u", it->val[i]);
			put(x, y, f, sel && s_field == i ? A_SEL : A_VALUE);
			x += 3;
			if (i < 3)
				put(x++, y, ".", A_VALUE);
		}
		put(x, y, "]", A_VALUE);
		break;
	}
	default:
		break;
	}
}

static void draw_help(const char *text)
{
	for (int y = IY + 1; y < FY1; y++)
		fill(SPLIT + 1, y, 79 - SPLIT - 1, ' ', A_TEXT);
	if (!text)
		return;
	/* word wrap in the panel */
	const int w = 79 - SPLIT - 3;
	int y = IY + 1;
	const char *p = text;
	while (*p && y < FY1) {
		if (*p == '\n') {
			y++;
			p++;
			continue;
		}
		int n = 0, cut = 0;
		while (p[n] && p[n] != '\n' && n < w) {
			if (p[n] == ' ')
				cut = n;
			n++;
		}
		if (p[n] && p[n] != '\n' && p[n] != ' ' && cut > 0)
			n = cut;
		con_putcells(SPLIT + 2, y++, p, n, A_HELP);
		p += n;
		if (*p == ' ')
			p++;
	}
}

static void draw_page(void)
{
	const page_t *pg = &s_pages[s_page];
	for (int y = FY0 + 1; y < FY1; y++)
		fill(1, y, SPLIT - 1, ' ', A_TEXT);
	for (int i = 0; i < pg->n; i++) {
		const item_t *it = &pg->items[i];
		const int y = IY + i;
		const bool sel = i == s_sel;
		switch (it->type) {
		case IT_GROUP:
			put(LX - 1, y, it->label, A_GROUP);
			break;
		case IT_ACTION:
			if (it->action == ACT_PASSWORD) {   /* an action with a value, inside the list */
				put(LX, y, it->label, sel ? A_VALUE : A_TEXT);
				put(VX, y, "[", A_VALUE);
				put(VX + 1, y, s_newpw[0] ? "Changed" : "Set...", sel ? A_SEL : A_VALUE);
				put(VX + 1 + (s_newpw[0] ? 7 : 6), y, "]", A_VALUE);
				break;
			}
			fill(LX - 1, y, 30, ' ', sel ? A_SEL : A_TEXT);
			put(LX, y, it->label, sel ? A_SEL : A_VALUE);
			break;
		case IT_INFO:
			put(LX, y, it->label, A_TEXT);
			draw_value(it, y, false);
			break;
		case IT_GAP:
			break;
		default:
			put(LX, y, it->label, sel ? A_VALUE : A_TEXT);
			draw_value(it, y, sel);
			break;
		}
	}
	draw_help(pg->items[s_sel].help);
}

static void draw_frame(void)
{
	/* title bar and menu bar */
	fill(0, 0, 80, ' ', A_BAR);
	center(0, 0, 80, "P4-DOS BIOS SETUP UTILITY", A_BAR);
	fill(0, 1, 80, ' ', A_BAR);
	int x = 2;
	for (int i = 0; i < NPAGES; i++) {
		char buf[16];
		snprintf(buf, sizeof(buf), " %s ", s_pages[i].name);
		put(x, 1, buf, i == s_page ? A_TAB : A_BAR);
		x += strlen(buf) + 2;
	}

	/* body: double frame split by the help panel */
	char row[80];
	memset(row, '\xCD', 80);
	row[0] = '\xC9';
	row[SPLIT] = '\xD1';
	row[79] = '\xBB';
	con_putcells(0, FY0, row, 80, A_FRAME);
	for (int y = FY0 + 1; y < FY1; y++) {
		fill(0, y, 80, ' ', A_TEXT);
		con_putcells(0, y, "\xBA", 1, A_FRAME);
		con_putcells(SPLIT, y, "\xB3", 1, A_FRAME);
		con_putcells(79, y, "\xBA", 1, A_FRAME);
	}
	row[0] = '\xC8';
	row[SPLIT] = '\xCF';
	row[79] = '\xBC';
	con_putcells(0, FY1, row, 80, A_FRAME);
	center(FY0 + 1, SPLIT + 1, 79, "Item Specific Help", A_VALUE);
	fill(SPLIT + 1, FY0 + 2, 79 - SPLIT - 1, S_H, A_FRAME);
	con_putcells(SPLIT, FY0 + 2, "\xC3", 1, A_FRAME);
	con_putcells(79, FY0 + 2, "\xB6", 1, A_FRAME);

	/* key legend */
	static const char *const legend[2][4][2] = {
		{ { "\x18\x19", "Select Item" }, { "+/-", "Change Value" }, { "F1", "General Help" }, { "F9", "Setup Defaults" } },
		{ { "\x1B\x1A", "Select Menu" }, { "Enter", "Select \x10Sub" }, { "Esc", "Exit" }, { "F10", "Save and Exit" } },
	};
	for (int r = 0; r < 2; r++) {
		fill(0, 23 + r, 80, ' ', A_BAR);
		for (int c = 0; c < 4; c++) {
			const int lx = 2 + c * 20;
			put(lx, 23 + r, legend[r][c][0], A_BAR_KEY);
			put(lx + strlen(legend[r][c][0]) + 1, 23 + r, legend[r][c][1], A_BAR);
		}
	}
}

static void redraw(void)
{
	draw_frame();
	draw_page();
}

/* ---------------- pop-ups ---------------- */

/* an option list for a choice item: returns the index chosen, or -1 */
static int popup_list(const item_t *it)
{
	int w = (int)strlen(it->label) + 4;
	for (int i = 0; i < it->nchoices; i++) {
		int n = (int)strlen(it->choices[i]) + 6;
		if (n > w)
			w = n;
	}
	const int h = it->nchoices + 4;
	const int x = (80 - w) / 2, y = (25 - h) / 2;
	int sel = *it->val;
	box(x, y, w, h, false, A_POP);
	center(y, x, x + w, it->label, A_POP);
	shadow(x, y, w, h);
	for (;;) {
		for (int i = 0; i < it->nchoices; i++) {
			fill(x + 2, y + 2 + i, w - 4, ' ', i == sel ? A_POP_SEL : A_POP);
			put(x + 3, y + 2 + i, it->choices[i], i == sel ? A_POP_SEL : A_POP);
		}
		int k = con_getkey();
		if (k == P4DOS_KEY_UP && sel > 0) sel--;
		else if (k == P4DOS_KEY_DOWN && sel < it->nchoices - 1) sel++;
		else if (k == P4DOS_KEY_HOME || k == P4DOS_KEY_PGUP) sel = 0;
		else if (k == P4DOS_KEY_END || k == P4DOS_KEY_PGDN) sel = it->nchoices - 1;
		else if (k == P4DOS_KEY_ENTER) return sel;
		else if (k == P4DOS_KEY_ESC) return -1;
	}
}

/* a Y/N question in a red dialog; Enter takes the button shown */
static bool confirm(const char *question)
{
	int w = (int)strlen(question) + 8;
	if (w < 40)
		w = 40;
	const int h = 7;
	const int x = (80 - w) / 2, y = 8;
	bool yes = true;
	box(x, y, w, h, true, A_DLG);
	shadow(x, y, w, h);
	center(y + 2, x, x + w, question, A_DLG);
	for (;;) {
		const int bx = x + w / 2 - 10;
		put(bx, y + 4, "  Yes  ", yes ? A_DLG_BTN : A_DLG);
		put(bx + 13, y + 4, "  No  ", yes ? A_DLG : A_DLG_BTN);
		int k = con_getkey();
		if (k == 'y' || k == 'Y') return true;
		if (k == 'n' || k == 'N' || k == P4DOS_KEY_ESC) return false;
		if (k == P4DOS_KEY_LEFT || k == P4DOS_KEY_RIGHT || k == P4DOS_KEY_TAB) yes = !yes;
		if (k == P4DOS_KEY_ENTER) return yes;
	}
}

/* a line of text typed in a dialog, shown as '*'; returns its length, or -1 on Esc */
static int input_secret(const char *title, char *out, int max)
{
	const int w = 44, h = 7;
	const int x = (80 - w) / 2, y = 8;
	int n = 0;
	box(x, y, w, h, true, A_POP);
	shadow(x, y, w, h);
	center(y, x, x + w, title, A_POP);
	center(y + 5, x, x + w, "Enter: OK   Esc: cancel", A_POP);
	for (;;) {
		char shown[40];
		memset(shown, '*', n);
		shown[n] = 0;
		fill(x + 4, y + 3, w - 8, ' ', A_POP_SEL);
		put(x + 5, y + 3, shown, A_POP_SEL);
		int k = con_getkey();
		if (k == P4DOS_KEY_ESC)
			return -1;
		if (k == P4DOS_KEY_ENTER) {
			out[n] = 0;
			return n;
		}
		if (k == P4DOS_KEY_BACKSPACE && n > 0)
			n--;
		else if (k >= 0x20 && k < 0x7F && n < max - 1 && n < w - 11)
			out[n++] = (char)k;
	}
}

static void message(const char *text)
{
	const int w = (int)strlen(text) + 8;
	const int x = (80 - w) / 2, y = 10;
	box(x, y, w, 3, true, A_DLG);
	shadow(x, y, w, 3);
	center(y + 1, x, x + w, text, A_DLG);
}

static void general_help(void)
{
	static const char *const lines[] = {
		"\x18 \x19          Select an item",
		"\x1B \x1A          Select a menu page",
		"Tab          Next field of the date or time",
		"+ - PgUp PgDn  Change the value",
		"Enter        Option list, or do the action",
		"F9           Load the default settings",
		"F10          Save and exit",
		"Esc          Exit without saving",
	};
	const int w = 52, h = N(lines) + 5;
	const int x = (80 - w) / 2, y = (25 - h) / 2;
	box(x, y, w, h, true, A_POP);
	shadow(x, y, w, h);
	center(y, x, x + w, " General Help ", A_POP);
	for (int i = 0; i < N(lines); i++)
		put(x + 3, y + 2 + i, lines[i], A_POP);
	center(y + h - 2, x, x + w, "Press any key to continue", A_POP);
	con_getkey();
}

/* ---------------- the utility ---------------- */

static int layout_index(void)
{
	const char *n = kbd_layout_name();
	for (int i = 0; i < N(s_layout_code); i++)
		if (!strcasecmp(n, s_layout_code[i]))
			return i;
	return 2;
}

static void load_edit(void)
{
	s_edit = g_setup;
	s_layout = layout_index();
	s_tdelta = 0;
	s_time_changed = false;
	s_newpw[0] = 0;
}

static void first_selectable(void)
{
	const page_t *pg = &s_pages[s_page];
	s_sel = 0;
	while (s_sel < pg->n - 1 && !selectable(&pg->items[s_sel]))
		s_sel++;
	s_field = 0;
}

static void move_sel(int d)
{
	const page_t *pg = &s_pages[s_page];
	int i = s_sel;
	do {
		i = (i + d + pg->n) % pg->n;
	} while (!selectable(&pg->items[i]) && i != s_sel);
	s_sel = i;
	s_field = 0;
	s_typed = 0;
}

static void save_and_restart(void)
{
	s_edit.version = SETUP_VERSION;
	if (s_time_changed) {
		struct timeval tv = { .tv_sec = time(NULL) + s_tdelta, .tv_usec = 0 };
		settimeofday(&tv, NULL);
	}
	if (s_layout != layout_index())
		kbd_set_layout(s_layout_code[s_layout]);
	g_setup = s_edit;
	bool ok = setup_save(&s_edit);
	if (s_newpw[0] && ssh_server_set_password(s_newpw) != 0)
		ok = false;
	message(ok ? "Settings saved. Restarting..." : "Cannot save the settings!");
	vTaskDelay(pdMS_TO_TICKS(1200));
	esp_restart();
}

void setup_run(void)
{
	const uint8_t old_attr = con_getattr();
	const int old_mode = con_get_mode();
	if (old_mode != 0)
		con_set_mode(0);
	con_cursor(0);
	con_flush_keys();
	load_edit();
	s_page = 0;
	first_selectable();
	redraw();

	for (;;) {
		int k = con_getkey_timeout(250);
		const page_t *pg = &s_pages[s_page];
		const item_t *it = &pg->items[s_sel];
		if (k < 0) {
			/* the clock goes on while Setup is shown, the network status changes */
			for (int i = 0; i < pg->n; i++)
				if (pg->items[i].type == IT_DATE || pg->items[i].type == IT_TIME ||
				    (pg->items[i].type == IT_INFO && pg == &s_pages[3]))
					draw_value(&pg->items[i], IY + i, i == s_sel);
			continue;
		}
		int change = 0;
		switch (k) {
		case P4DOS_KEY_UP:
			move_sel(-1);
			break;
		case P4DOS_KEY_DOWN:
			move_sel(1);
			break;
		case P4DOS_KEY_LEFT:
			s_page = (s_page + NPAGES - 1) % NPAGES;
			first_selectable();
			redraw();
			continue;
		case P4DOS_KEY_RIGHT:
			s_page = (s_page + 1) % NPAGES;
			first_selectable();
			redraw();
			continue;
		case P4DOS_KEY_HOME:
			first_selectable();
			break;
		case P4DOS_KEY_END:
			s_sel = 0;
			move_sel(-1);
			break;
		case P4DOS_KEY_TAB:
			if (it->type == IT_DATE || it->type == IT_TIME)
				s_field = (s_field + 1) % 3;
			else if (it->type == IT_IPADDR)
				s_field = (s_field + 1) % 4, s_typed = 0;
			break;
		case '.':
			if (it->type == IT_IPADDR)
				s_field = (s_field + 1) % 4, s_typed = 0;
			break;
		case P4DOS_KEY_BACKSPACE:
			if (it->type == IT_IPADDR)
				it->val[s_field] /= 10, s_typed = 1;
			break;
		case '0': case '1': case '2': case '3': case '4':
		case '5': case '6': case '7': case '8': case '9':
			if (it->type == IT_IPADDR) {
				/* typed digits make the number; a fourth digit, or one over 255, starts it again */
				const int d = k - '0';
				const int v = s_typed ? it->val[s_field] * 10 + d : d;
				it->val[s_field] = (uint8_t)(v > 255 || s_typed >= 3 ? d : v);
				s_typed = v > 255 || s_typed >= 3 ? 1 : s_typed + 1;
				if (s_typed == 3 && s_field < 3)
					s_field++, s_typed = 0;   /* three digits: the next number */
			}
			break;
		case '+':
		case '=':
		case P4DOS_KEY_PGUP:
			change = 1;
			break;
		case '-':
		case P4DOS_KEY_PGDN:
			change = -1;
			break;
		case P4DOS_KEY_ENTER:
			if (it->type == IT_DATE || it->type == IT_TIME) {
				s_field = (s_field + 1) % 3;
			} else if (it->type == IT_IPADDR) {
				s_field = (s_field + 1) % 4, s_typed = 0;
			} else if (it->type == IT_CHOICE) {
				int r = popup_list(it);
				if (r >= 0)
					*it->val = r;
				redraw();
				continue;
			} else if (it->type == IT_ACTION) {
				switch (it->action) {
				case ACT_SAVE_EXIT:
					if (confirm("Save configuration and exit (Y/N)?"))
						save_and_restart();
					break;
				case ACT_DISCARD_EXIT:
					if (confirm("Quit without saving (Y/N)?"))
						goto out;
					break;
				case ACT_DISCARD:
					if (confirm("Discard the changes (Y/N)?"))
						load_edit();
					break;
				case ACT_DEFAULTS:
					if (confirm("Load setup defaults (Y/N)?")) {
						s_edit = s_defaults;
						s_layout = 2;
					}
					break;
				case ACT_PASSWORD: {
					char a[32], b[32];
					if (input_secret(" New SSH password ", a, sizeof(a)) > 0) {
						redraw();
						if (input_secret(" Type it again ", b, sizeof(b)) >= 0 && !strcmp(a, b))
							snprintf(s_newpw, sizeof(s_newpw), "%s", a);
						else {
							redraw();
							message("The two passwords differ: not changed");
							con_getkey_timeout(1500);
						}
					}
					break;
				}
				}
				redraw();
				continue;
			}
			break;
		case P4DOS_KEY_F1:
			general_help();
			redraw();
			continue;
		case P4DOS_KEY_F9:
			if (confirm("Load setup defaults (Y/N)?")) {
				s_edit = s_defaults;
				s_layout = 2;
			}
			redraw();
			continue;
		case P4DOS_KEY_F10:
			if (confirm("Save configuration and exit (Y/N)?"))
				save_and_restart();
			redraw();
			continue;
		case P4DOS_KEY_ESC:
			if (confirm("Quit without saving (Y/N)?"))
				goto out;
			redraw();
			continue;
		default:
			continue;
		}
		if (change) {
			if (it->type == IT_CHOICE)
				*it->val = (*it->val + change + it->nchoices) % it->nchoices;
			else if (it->type == IT_DATE || it->type == IT_TIME)
				change_datetime(it->type == IT_DATE, s_field, change);
			else if (it->type == IT_IPADDR)
				it->val[s_field] = (uint8_t)(it->val[s_field] + change), s_typed = 0;
		}
		draw_page();
	}
out:
	con_setattr(old_attr);
	con_clear();
	if (old_mode != 0)
		con_set_mode(old_mode);
	con_cursor(1);
}
