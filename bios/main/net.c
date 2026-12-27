/*
 * Ethernet of the Olimex ESP32-P4-PC (IP101 PHY, RMII) with DHCP, and the SSH file
 * server (SFTP/SCP, components/wolfssh_server) once an address is there.
 * Pins as in Olimex p4_production_test: MDC 31, MDIO 52, PHY reset 51, 50 MHz REF_CLK in
 * on GPIO 50. From MiniMAME-P4's p4_net.c.
 */
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_eth.h"
#include "esp_eth_mac_esp.h"
#include "esp_eth_phy.h"
#include "esp_netif_sntp.h"
#include <sys/time.h>
#include "lwip/inet.h"
#include "ssh_server.h"
#include "bios.h"

static const char *TAG = "net";

static esp_eth_handle_t s_eth;
static esp_netif_t *s_netif;
static volatile bool s_link, s_have_ip, s_ssh;
static volatile uint32_t s_speed;
static char s_ip[16], s_mask[16], s_gw[16];
static uint8_t s_mac[6];
static bool s_sntp;
static volatile bool s_time_ok;
static volatile time_t s_time_when;

static void on_time(struct timeval *tv)
{
	s_time_when = tv->tv_sec;
	if (!s_time_ok) {
		s_time_ok = true;
		struct tm tm;
		localtime_r(&tv->tv_sec, &tm);
		ESP_LOGI(TAG, "clock set from NTP: %04d-%02d-%02d %02d:%02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1,
		         tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
	}
}

bool net_time_synced(time_t *when)
{
	if (when)
		*when = s_time_when;
	return s_time_ok;
}

static void on_eth(void *arg, esp_event_base_t base, int32_t id, void *data)
{
	if (id == ETHERNET_EVENT_CONNECTED) {
		eth_speed_t speed = ETH_SPEED_10M;
		esp_eth_ioctl(s_eth, ETH_CMD_G_SPEED, &speed);
		s_speed = speed == ETH_SPEED_100M ? 100 : 10;
		s_link = true;
	} else if (id == ETHERNET_EVENT_DISCONNECTED) {
		s_link = false;
		s_have_ip = false;
		s_speed = 0;
	}
}

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
	const ip_event_got_ip_t *e = data;
	snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
	snprintf(s_mask, sizeof(s_mask), IPSTR, IP2STR(&e->ip_info.netmask));
	snprintf(s_gw, sizeof(s_gw), IPSTR, IP2STR(&e->ip_info.gw));
	s_have_ip = true;
	if (g_setup.ntp_enable && !s_sntp) {
		s_sntp = true;
		esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
		cfg.wait_for_sync = false;
		cfg.sync_cb = on_time;
		esp_netif_sntp_init(&cfg);
	}
	if (g_setup.ssh_enable && !s_ssh) {
		s_ssh = true;
		ssh_server_start();
	}
}

void net_init(void)
{
	if (!g_setup.net_enable)
		return;
	if (esp_netif_init() != ESP_OK)
		return;
	esp_err_t err = esp_event_loop_create_default();
	if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
		return;
	esp_netif_config_t ncfg = ESP_NETIF_DEFAULT_ETH();
	s_netif = esp_netif_new(&ncfg);

	eth_mac_config_t mac_cfg = ETH_MAC_DEFAULT_CONFIG();
	eth_esp32_emac_config_t emac_cfg = ETH_ESP32_EMAC_DEFAULT_CONFIG();
	emac_cfg.clock_config.rmii.clock_mode = EMAC_CLK_EXT_IN;
	emac_cfg.clock_config.rmii.clock_gpio = 50;
	esp_eth_mac_t *mac = esp_eth_mac_new_esp32(&emac_cfg, &mac_cfg);

	eth_phy_config_t phy_cfg = ETH_PHY_DEFAULT_CONFIG();
	phy_cfg.phy_addr = 1;
	phy_cfg.reset_gpio_num = 51;
	esp_eth_phy_t *phy = esp_eth_phy_new_generic(&phy_cfg);   /* IP101: standard 802.3 registers */

	esp_eth_config_t cfg = ETH_DEFAULT_CONFIG(mac, phy);
	if (!mac || !phy || esp_eth_driver_install(&cfg, &s_eth) != ESP_OK) {
		ESP_LOGE(TAG, "Ethernet driver install failed");
		s_eth = NULL;
		return;
	}
	esp_eth_ioctl(s_eth, ETH_CMD_G_MAC_ADDR, s_mac);
	esp_netif_attach(s_netif, esp_eth_new_netif_glue(s_eth));
	esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, on_eth, NULL);
	esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_ip, NULL);
	esp_eth_start(s_eth);
}

uint32_t net_dns_server(int i)
{
	esp_netif_dns_info_t dns;
	if (!s_netif || i < 0 || i > 1 ||
	    esp_netif_get_dns_info(s_netif, i ? ESP_NETIF_DNS_BACKUP : ESP_NETIF_DNS_MAIN, &dns) != ESP_OK)
		return 0;
	if (dns.ip.type != ESP_IPADDR_TYPE_V4)
		return 0;
	return ntohl(dns.ip.u_addr.ip4.addr);
}

int net_info(p4dos_net_info_t *ni)
{
	if (!ni || ni->size < sizeof(*ni))
		return -P4DOS_EINVAL;
	memset((uint8_t *)ni + sizeof(ni->size), 0, sizeof(*ni) - sizeof(ni->size));
	ni->flags = (g_setup.net_enable && s_eth ? P4DOS_NET_ENABLED : 0) | (s_link ? P4DOS_NET_LINK : 0) |
	            (s_have_ip ? P4DOS_NET_IP : 0) | (s_ssh ? P4DOS_NET_SSH : 0) |
	            (s_time_ok ? P4DOS_NET_TIME : 0);
	ni->speed_mbps = s_link ? s_speed : 0;
	if (s_have_ip) {
		memcpy(ni->ip, s_ip, sizeof(ni->ip));
		memcpy(ni->netmask, s_mask, sizeof(ni->netmask));
		memcpy(ni->gateway, s_gw, sizeof(ni->gateway));
	}
	if (s_eth)
		snprintf(ni->mac, sizeof(ni->mac), "%02x:%02x:%02x:%02x:%02x:%02x", s_mac[0], s_mac[1], s_mac[2],
		         s_mac[3], s_mac[4], s_mac[5]);
	ni->ssh_sessions = s_ssh ? ssh_server_sessions() : 0;
	return 0;
}
