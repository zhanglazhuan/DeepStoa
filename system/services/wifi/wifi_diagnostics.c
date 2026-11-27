#include "wifi_diagnostics.h"
#include "sdkconfig.h"

#ifdef CONFIG_DEEPSTOA_WIFI_DIAGNOSTICS
#include <inttypes.h>
#include <stdatomic.h>
#include "esp_log.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "ping/ping_sock.h"

static const char *TAG = "wifi_diag";
static atomic_bool s_started;

static void ping_reply(esp_ping_handle_t handle, void *args)
{
    uint16_t seq = 0;
    uint32_t elapsed = 0;
    ip_addr_t address;
    esp_ping_get_profile(handle, ESP_PING_PROF_SEQNO, &seq, sizeof(seq));
    esp_ping_get_profile(handle, ESP_PING_PROF_TIMEGAP, &elapsed, sizeof(elapsed));
    esp_ping_get_profile(handle, ESP_PING_PROF_IPADDR, &address, sizeof(address));
    ESP_LOGI(TAG, "%s reply from %s seq=%u time=%" PRIu32 "ms",
             (const char *)args, ipaddr_ntoa(&address), seq, elapsed);
}

static void ping_timeout(esp_ping_handle_t handle, void *args)
{
    uint16_t seq = 0;
    esp_ping_get_profile(handle, ESP_PING_PROF_SEQNO, &seq, sizeof(seq));
    ESP_LOGW(TAG, "%s ping timeout seq=%u", (const char *)args, seq);
}

static void ping_end(esp_ping_handle_t handle, void *args)
{
    uint32_t sent = 0, received = 0;
    esp_ping_get_profile(handle, ESP_PING_PROF_REQUEST, &sent, sizeof(sent));
    esp_ping_get_profile(handle, ESP_PING_PROF_REPLY, &received, sizeof(received));
    ESP_LOGI(TAG, "%s summary: sent=%" PRIu32 " received=%" PRIu32 " loss=%" PRIu32 "%%",
             (const char *)args, sent, received, sent ? (sent - received) * 100 / sent : 0);
    esp_ping_delete_session(handle);
}

static void start_ping(const char *name, const ip_addr_t *address)
{
    esp_ping_config_t config = ESP_PING_DEFAULT_CONFIG();
    config.target_addr = *address;
    config.count = 5;
    config.timeout_ms = 1000;
    config.interval_ms = 1000;
    esp_ping_callbacks_t callbacks = {
        .cb_args = (void *)name,
        .on_ping_success = ping_reply,
        .on_ping_timeout = ping_timeout,
        .on_ping_end = ping_end,
    };
    esp_ping_handle_t handle;
    esp_err_t err = esp_ping_new_session(&config, &callbacks, &handle);
    if (err == ESP_OK) {
        err = esp_ping_start(handle);
        if (err != ESP_OK) esp_ping_delete_session(handle);
    }
    if (err != ESP_OK) ESP_LOGE(TAG, "%s could not start ping: %s", name, esp_err_to_name(err));
}

static void diagnostics_task(void *arg)
{
    (void)arg;
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t info;
    if (netif && esp_netif_get_ip_info(netif, &info) == ESP_OK) {
        ESP_LOGI(TAG, "Station IP=" IPSTR " gateway=" IPSTR, IP2STR(&info.ip), IP2STR(&info.gw));
        esp_netif_dns_info_t dns;
        if (esp_netif_get_dns_info(netif, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK)
            ESP_LOGI(TAG, "DNS server: " IPSTR, IP2STR(&dns.ip.u_addr.ip4));
        ip_addr_t gateway;
        IP_ADDR4(&gateway, esp_ip4_addr1(&info.gw), esp_ip4_addr2(&info.gw),
                 esp_ip4_addr3(&info.gw), esp_ip4_addr4(&info.gw));
        start_ping("gateway", &gateway);
    }
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM};
    struct addrinfo *result = NULL;
    int err = getaddrinfo("www.baidu.com", NULL, &hints, &result);
    if (err == 0 && result) {
        const struct sockaddr_in *resolved = (const struct sockaddr_in *)result->ai_addr;
        ip_addr_t address;
        ip4_addr_t ipv4 = {.addr = resolved->sin_addr.s_addr};
        IP_ADDR4(&address, ip4_addr1(&ipv4), ip4_addr2(&ipv4), ip4_addr3(&ipv4), ip4_addr4(&ipv4));
        ESP_LOGI(TAG, "DNS www.baidu.com -> %s", ipaddr_ntoa(&address));
        freeaddrinfo(result);
        start_ping("www.baidu.com", &address);
    } else {
        if (result) freeaddrinfo(result);
        ESP_LOGE(TAG, "DNS www.baidu.com failed: %d", err);
    }
    ESP_LOGI(TAG, "ICMP replies prove IP reachability; missing replies alone do not prove Internet is unavailable");
    vTaskDelete(NULL);
}

void wifi_diagnostics_start(void)
{
    if (atomic_exchange(&s_started, true)) return;
    if (xTaskCreate(diagnostics_task, "wifi_diag", 4096, NULL, 2, NULL) != pdPASS) {
        atomic_store(&s_started, false);
        ESP_LOGE(TAG, "Cannot create diagnostic task");
    }
}
#else
void wifi_diagnostics_start(void) {}
#endif
