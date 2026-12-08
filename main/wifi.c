#include "wifi.h"

#include <string.h>
#include <esp_netif.h>
#include <lwip/ip_addr.h>
#include "sdkconfig.h"
#include "settings.h"
#include "bus.h"

static esp_netif_t *iface = NULL;

static void log_ip_info()
{
    if (!iface) return;

    esp_netif_ip_info_t ip_info;
    esp_netif_get_ip_info(iface, &ip_info);

    ESP_LOGI(TAG, "--------------------------------------------------");
    ESP_LOGI(TAG, "IP address: " IPSTR, IP2STR(&ip_info.ip));
    ESP_LOGI(TAG, "Netmask:    " IPSTR, IP2STR(&ip_info.netmask));
    ESP_LOGI(TAG, "Gateway:    " IPSTR, IP2STR(&ip_info.gw));
    ESP_LOGI(TAG, "--------------------------------------------------");

    esp_netif_dns_info_t dns;
    for (esp_netif_dns_type_t t = ESP_NETIF_DNS_MAIN; t < ESP_NETIF_DNS_MAX; t++)
    {
        esp_netif_get_dns_info(iface, t, &dns);
        ESP_LOGI(TAG, "DNS %d:      " IPSTR, t, IP2STR(&dns.ip.u_addr.ip4));
    }
    ESP_LOGI(TAG, "--------------------------------------------------");
}

static void set_ip_info()
{
    esp_err_t res;

    if (!sys_settings.wifi.ip.dhcp || sys_settings.wifi.mode == WIFI_MODE_AP)
    {
        if (sys_settings.wifi.mode == WIFI_MODE_AP)
            esp_netif_dhcps_stop(iface);
        else
            esp_netif_dhcpc_stop(iface);

        esp_netif_ip_info_t ip_info;
        ip_info.ip.addr      = ipaddr_addr(sys_settings.wifi.ip.ip);
        ip_info.netmask.addr = ipaddr_addr(sys_settings.wifi.ip.netmask);
        ip_info.gw.addr      = ipaddr_addr(sys_settings.wifi.ip.gateway);
        res = esp_netif_set_ip_info(iface, &ip_info);
        if (res != ESP_OK)
            ESP_LOGW(TAG, "Error setting IP address %d (%s)", res, esp_err_to_name(res));

        if (sys_settings.wifi.mode == WIFI_MODE_AP)
            esp_netif_dhcps_start(iface);
    }

    esp_netif_dns_info_t dns;
    dns.ip.type = IPADDR_TYPE_V4;
    dns.ip.u_addr.ip4.addr = ipaddr_addr(sys_settings.wifi.ip.dns);
    res = esp_netif_set_dns_info(iface,
            sys_settings.wifi.mode != WIFI_MODE_AP && sys_settings.wifi.ip.dhcp
                ? ESP_NETIF_DNS_FALLBACK
                : ESP_NETIF_DNS_MAIN,
            &dns);
    if (res != ESP_OK)
        ESP_LOGW(TAG, "Error setting DNS address %d (%s)", res, esp_err_to_name(res));
}

static void wifi_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    esp_err_t res = ESP_OK;
    switch (event_id)
    {
        case WIFI_EVENT_AP_START:
            ESP_LOGI(TAG, "WiFi started in access point mode");
            set_ip_info();
            log_ip_info();
            if (bus_send_event(EVENT_NETWORK_UP, NULL, 0) != ESP_OK)
                ESP_LOGW(TAG, "Could not queue network up event");
            break;
        case WIFI_EVENT_STA_START:
            ESP_LOGI(TAG, "WiFi started in station mode, connecting...");
            if ( (res = esp_wifi_connect()) != ESP_OK )
                ESP_LOGE(TAG, "WiFi error %d [%s]", res, esp_err_to_name(res));
            break;
        case WIFI_EVENT_STA_CONNECTED:
            ESP_LOGI(TAG, "WiFi connected to '%s'", sys_settings.wifi.sta.ssid);
            set_ip_info();
            break;
        case WIFI_EVENT_STA_DISCONNECTED:
            ESP_LOGI(TAG, "WiFi disconnected, reconnecting...");
            if (bus_send_event(EVENT_NETWORK_DOWN, NULL, 0) != ESP_OK)
                ESP_LOGW(TAG, "Could not queue network down event");
            if ( (res = esp_wifi_connect()) != ESP_OK )
                ESP_LOGE(TAG, "WiFi error %d [%s]", res, esp_err_to_name(res));
            break;
        default:
            break;
    }
}

static void ip_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    switch (event_id)
    {
        case IP_EVENT_STA_GOT_IP:
            ESP_LOGI(TAG, "WiFi got IP address");
            log_ip_info();
            if (bus_send_event(EVENT_NETWORK_UP, NULL, 0) != ESP_OK)
                ESP_LOGW(TAG, "Could not queue network up event");
            break;
        case IP_EVENT_STA_LOST_IP:
            // The address can go away without the connection being lost (DHCP
            // lease renewal, applying a static address). Reconnecting here is
            // both useless and wrong: the station is still associated, and
            // esp_wifi_connect() would only report ESP_ERR_WIFI_CONN.
            ESP_LOGW(TAG, "WiFi lost IP address");
            if (bus_send_event(EVENT_NETWORK_DOWN, NULL, 0) != ESP_OK)
                ESP_LOGW(TAG, "Could not queue network down event");
            break;
        default:
            break;
    }
}

// The Wi-Fi configuration declares its string fields as nonstring, so the
// compiler rejects strlen() on them: look for the terminator in a known buffer.
static size_t buffer_strlen(const uint8_t *buffer, size_t size)
{
    const uint8_t *end = memchr(buffer, 0, size);
    return end ? (size_t)(end - buffer) : size;
}

static esp_err_t init_ap()
{
    ESP_LOGI(TAG, "Starting WiFi in access point mode");

    // create default interface
    iface = esp_netif_create_default_wifi_ap();
    CHECK(esp_netif_set_hostname(iface, APP_NAME));

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    CHECK(esp_wifi_init(&init_cfg));

    CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_handler, NULL, NULL));

    wifi_config_t wifi_cfg = { 0 };
    memcpy(wifi_cfg.ap.ssid, sys_settings.wifi.ap.ssid, sizeof(wifi_cfg.ap.ssid));
    wifi_cfg.ap.ssid_len = buffer_strlen(wifi_cfg.ap.ssid, sizeof(wifi_cfg.ap.ssid));
    memcpy(wifi_cfg.ap.password, sys_settings.wifi.ap.password, sizeof(wifi_cfg.ap.password));
    wifi_cfg.ap.max_connection = sys_settings.wifi.ap.max_connection;
    // The auth mode is derived from the password, it is not stored separately:
    // the user may set a password that WPA2 cannot use, in which case the
    // access point stays open and the password is ignored.
    wifi_cfg.ap.authmode = buffer_strlen(wifi_cfg.ap.password, sizeof(wifi_cfg.ap.password))
        ? WIFI_AUTH_WPA2_PSK
        : WIFI_AUTH_OPEN;
    wifi_cfg.ap.channel = sys_settings.wifi.ap.channel;

    ESP_LOGI(TAG, "WiFi access point settings:");
    ESP_LOGI(TAG, "--------------------------------------------------");
    ESP_LOGI(TAG, "SSID: %s", wifi_cfg.ap.ssid);
    ESP_LOGI(TAG, "Channel: %d", wifi_cfg.ap.channel);
    ESP_LOGI(TAG, "Auth mode: %s", wifi_cfg.ap.authmode == WIFI_AUTH_OPEN ? "Open" : "WPA2/PSK");
    ESP_LOGI(TAG, "--------------------------------------------------");

    CHECK(esp_wifi_set_mode(WIFI_MODE_AP));

    esp_err_t res = esp_wifi_set_config(WIFI_IF_AP, &wifi_cfg);
    if (res == ESP_ERR_WIFI_PASSWORD)
    {
        // WPA2 needs 8..63 characters, anything else cannot be used
        ESP_LOGE(TAG, "Password does not fit WPA2, starting an open network");
        memset(wifi_cfg.ap.password, 0, sizeof(wifi_cfg.ap.password));
        wifi_cfg.ap.authmode = WIFI_AUTH_OPEN;
        res = esp_wifi_set_config(WIFI_IF_AP, &wifi_cfg);
    }
    CHECK(res);

    CHECK(esp_wifi_start());

    return ESP_OK;
}

static esp_err_t init_sta()
{
    ESP_LOGI(TAG, "Starting WiFi in station mode, connecting to '%s'", sys_settings.wifi.sta.ssid);

    iface = esp_netif_create_default_wifi_sta();
    CHECK(esp_netif_set_hostname(iface, APP_NAME));

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    CHECK(esp_wifi_init(&cfg));

    CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_handler, NULL, NULL));
    CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &ip_handler, NULL, NULL));
    CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_LOST_IP, &ip_handler, NULL, NULL));

    wifi_config_t wifi_cfg = { 0 };
    memcpy(wifi_cfg.sta.ssid, sys_settings.wifi.sta.ssid, sizeof(wifi_cfg.sta.ssid));
    memcpy(wifi_cfg.sta.password, sys_settings.wifi.sta.password, sizeof(wifi_cfg.sta.password));
    // Same as for the access point: the threshold follows the password instead
    // of a separately stored value.
    wifi_cfg.sta.threshold.authmode = buffer_strlen(wifi_cfg.sta.password, sizeof(wifi_cfg.sta.password))
        ? WIFI_AUTH_WPA2_PSK
        : WIFI_AUTH_OPEN;

    ESP_LOGI(TAG, "WiFi station settings:");
    ESP_LOGI(TAG, "--------------------------------------------------");
    ESP_LOGI(TAG, "SSID: %s", wifi_cfg.sta.ssid);
    ESP_LOGI(TAG, "--------------------------------------------------");

    CHECK(esp_wifi_set_mode(WIFI_MODE_STA));

    esp_err_t res = esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg);
    if (res == ESP_ERR_WIFI_PASSWORD)
    {
        ESP_LOGE(TAG, "Password does not fit WPA2, minimum security level disabled");
        wifi_cfg.sta.threshold.authmode = WIFI_AUTH_OPEN;
        res = esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg);
    }
    CHECK(res);

    CHECK(esp_wifi_start());

    return ESP_OK;
}

esp_err_t wifi_init()
{
    CHECK(esp_netif_init());
    CHECK(esp_event_loop_create_default());

    if (sys_settings.wifi.mode == WIFI_MODE_AP)
        CHECK(init_ap());
    else
        CHECK(init_sta());

    return ESP_OK;
}
