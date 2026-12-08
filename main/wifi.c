#include "wifi.h"

#include <string.h>
#include <esp_netif.h>
#include <esp_timer.h>
#include <esp_random.h>
#include <lwip/ip_addr.h>
#include "sdkconfig.h"
#include "settings.h"
#include "bus.h"

static esp_netif_t *iface = NULL;
static esp_netif_t *ap_iface = NULL;
static esp_timer_handle_t retry_timer;
static esp_timer_handle_t fallback_timer;
static esp_timer_handle_t grace_timer;
static uint32_t connect_attempts;
static bool sta_has_ip;
static bool rescue_ap_active;
static char rescue_ap_ssid[33];

static size_t buffer_strlen(const uint8_t *buffer, size_t size);
static void connect_now(void *arg);
static void start_rescue_ap(void *arg);
static void stop_rescue_ap(void *arg);

static void log_ip_info(esp_netif_t *netif)
{
    if (!netif) return;

    esp_netif_ip_info_t ip_info;
    esp_netif_get_ip_info(netif, &ip_info);

    ESP_LOGI(TAG, "--------------------------------------------------");
    ESP_LOGI(TAG, "IP address: " IPSTR, IP2STR(&ip_info.ip));
    ESP_LOGI(TAG, "Netmask:    " IPSTR, IP2STR(&ip_info.netmask));
    ESP_LOGI(TAG, "Gateway:    " IPSTR, IP2STR(&ip_info.gw));
    ESP_LOGI(TAG, "--------------------------------------------------");

    esp_netif_dns_info_t dns;
    for (esp_netif_dns_type_t t = ESP_NETIF_DNS_MAIN; t < ESP_NETIF_DNS_MAX; t++)
    {
        esp_netif_get_dns_info(netif, t, &dns);
        ESP_LOGI(TAG, "DNS %d:      " IPSTR, t, IP2STR(&dns.ip.u_addr.ip4));
    }
    ESP_LOGI(TAG, "--------------------------------------------------");
}

static void build_ap_config(wifi_config_t *wifi_cfg)
{
    memset(wifi_cfg, 0, sizeof(*wifi_cfg));
    memcpy(wifi_cfg->ap.ssid, sys_settings.wifi.ap.ssid, sizeof(wifi_cfg->ap.ssid));
    wifi_cfg->ap.ssid_len = buffer_strlen(wifi_cfg->ap.ssid, sizeof(wifi_cfg->ap.ssid));
    memcpy(wifi_cfg->ap.password, sys_settings.wifi.ap.password, sizeof(wifi_cfg->ap.password));
    wifi_cfg->ap.max_connection = sys_settings.wifi.ap.max_connection;
    // The auth mode is derived from the password, it is not stored separately:
    // the user may set a password that WPA2 cannot use, in which case the
    // access point stays open and the password is ignored.
    wifi_cfg->ap.authmode = buffer_strlen(wifi_cfg->ap.password, sizeof(wifi_cfg->ap.password))
        ? WIFI_AUTH_WPA2_PSK
        : WIFI_AUTH_OPEN;
    wifi_cfg->ap.channel = sys_settings.wifi.ap.channel;
}

static void log_ap_config(const wifi_config_t *wifi_cfg)
{
    ESP_LOGI(TAG, "WiFi access point settings:");
    ESP_LOGI(TAG, "--------------------------------------------------");
    ESP_LOGI(TAG, "SSID: %s", wifi_cfg->ap.ssid);
    ESP_LOGI(TAG, "Channel: %d", wifi_cfg->ap.channel);
    ESP_LOGI(TAG, "Auth mode: %s", wifi_cfg->ap.authmode == WIFI_AUTH_OPEN ? "Open" : "WPA2/PSK");
    ESP_LOGI(TAG, "--------------------------------------------------");
}

static esp_err_t apply_ap_config(wifi_config_t *wifi_cfg)
{
    esp_err_t res = esp_wifi_set_config(WIFI_IF_AP, wifi_cfg);
    if (res == ESP_ERR_WIFI_PASSWORD)
    {
        // WPA2 needs 8..63 characters, anything else cannot be used
        ESP_LOGE(TAG, "Password does not fit WPA2, starting an open network");
        memset(wifi_cfg->ap.password, 0, sizeof(wifi_cfg->ap.password));
        wifi_cfg->ap.authmode = WIFI_AUTH_OPEN;
        res = esp_wifi_set_config(WIFI_IF_AP, wifi_cfg);
    }
    return res;
}

static void cancel_timer(esp_timer_handle_t timer)
{
    if (timer && esp_timer_is_active(timer))
        esp_timer_stop(timer);
}

static void start_timer(esp_timer_handle_t timer, uint64_t ms)
{
    if (!timer) return;

    cancel_timer(timer);

    esp_err_t res = esp_timer_start_once(timer, ms * 1000);
    if (res != ESP_OK)
        ESP_LOGE(TAG, "Could not start a timer: %d (%s)", res, esp_err_to_name(res));
}

// Retries start at one second and double up to the configured limit, with a
// fifth of the delay added or subtracted at random so that several lamps that
// lost the same network do not hammer the access point in lockstep.
static uint32_t retry_delay_s(void)
{
    uint32_t shift = connect_attempts > 5 ? 5 : (connect_attempts ? connect_attempts - 1 : 0);
    uint32_t delay = 1u << shift;
    uint32_t jitter;

    if (delay > CONFIG_EL_WIFI_RETRY_MAX_DELAY)
        delay = CONFIG_EL_WIFI_RETRY_MAX_DELAY;

    jitter = delay / 5;
    if (jitter)
        delay += (esp_random() % (2 * jitter + 1)) - jitter;

    return delay ? delay : 1;
}

static void connect_now(void *arg)
{
    esp_err_t res;

    connect_attempts++;
    ESP_LOGI(TAG, "Connecting to '%s', attempt %u", sys_settings.wifi.sta.ssid, (unsigned) connect_attempts);

    res = esp_wifi_connect();
    if (res != ESP_OK && res != ESP_ERR_WIFI_CONN)
        ESP_LOGE(TAG, "WiFi error %d (%s)", res, esp_err_to_name(res));
}

// The rescue access point gives the user a way back into a lamp that cannot
// join the configured network: the wrong password, a changed SSID or a router
// that is simply off no longer require a serial cable.
static void arm_fallback(void)
{
#if CONFIG_EL_WIFI_FALLBACK
    if (!sys_settings.wifi.fallback || sys_settings.wifi.mode != WIFI_MODE_STA || rescue_ap_active)
        return;

    if (esp_timer_is_active(fallback_timer))
        return;

    ESP_LOGW(TAG, "No network yet, the rescue access point will start in %d seconds",
             CONFIG_EL_WIFI_FALLBACK_TIMEOUT);
    start_timer(fallback_timer, (uint64_t) CONFIG_EL_WIFI_FALLBACK_TIMEOUT * 1000);
#endif
}

// The rescue access point must not look like the normal one: the user has to
// see at a glance that the lamp could not join the network.
static void fill_rescue_ssid(char *buffer, size_t size)
{
    // Leave room for the suffix, the SSID field is 32 bytes long.
    snprintf(buffer, size, "%.*s-Rescue", (int) size - 8, (const char *) sys_settings.wifi.ap.ssid);
}

static void start_rescue_ap(void *arg)
{
    esp_err_t res;
    wifi_config_t wifi_cfg;

    if (rescue_ap_active)
        return;

    ESP_LOGW(TAG, "Could not reach the network in %d seconds, starting the rescue access point",
             CONFIG_EL_WIFI_FALLBACK_TIMEOUT);

    build_ap_config(&wifi_cfg);
    fill_rescue_ssid((char *) wifi_cfg.ap.ssid, sizeof(wifi_cfg.ap.ssid));
    wifi_cfg.ap.ssid_len = buffer_strlen(wifi_cfg.ap.ssid, sizeof(wifi_cfg.ap.ssid));
    snprintf(rescue_ap_ssid, sizeof(rescue_ap_ssid), "%s", (const char *) wifi_cfg.ap.ssid);
    log_ap_config(&wifi_cfg);

    res = esp_wifi_stop();
    if (res != ESP_OK && res != ESP_ERR_WIFI_NOT_STARTED)
        ESP_LOGW(TAG, "Could not stop WiFi: %d (%s)", res, esp_err_to_name(res));

    res = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (res != ESP_OK)
    {
        ESP_LOGE(TAG, "Could not switch to AP+STA mode: %d (%s)", res, esp_err_to_name(res));
        return;
    }

    res = apply_ap_config(&wifi_cfg);
    if (res != ESP_OK)
    {
        ESP_LOGE(TAG, "Could not configure the rescue access point: %d (%s)", res, esp_err_to_name(res));
        return;
    }

    res = esp_wifi_start();
    if (res != ESP_OK)
    {
        ESP_LOGE(TAG, "Could not start the rescue access point: %d (%s)", res, esp_err_to_name(res));
        return;
    }

    rescue_ap_active = true;
    ESP_LOGI(TAG, "Rescue access point '%s' is up, connect to it to fix the settings", wifi_cfg.ap.ssid);
}

static void stop_rescue_ap(void *arg)
{
    esp_err_t res;
    wifi_sta_list_t clients;

    if (!rescue_ap_active)
        return;

    // Somebody may be using the lamp right now: do not yank the page from
    // under them, look again in half a minute.
    if (esp_wifi_ap_get_sta_list(&clients) == ESP_OK && clients.num)
    {
        ESP_LOGI(TAG, "%d client(s) are still connected to the rescue access point, keeping it", clients.num);
        start_timer(grace_timer, 30000);
        return;
    }

    ESP_LOGI(TAG, "The station is back, stopping the rescue access point");

    res = esp_wifi_stop();
    if (res != ESP_OK && res != ESP_ERR_WIFI_NOT_STARTED)
        ESP_LOGW(TAG, "Could not stop WiFi: %d (%s)", res, esp_err_to_name(res));

    res = esp_wifi_set_mode(WIFI_MODE_STA);
    if (res != ESP_OK)
    {
        ESP_LOGE(TAG, "Could not switch back to station mode: %d (%s)", res, esp_err_to_name(res));
        return;
    }

    res = esp_wifi_start();
    if (res != ESP_OK)
        ESP_LOGE(TAG, "Could not restart WiFi: %d (%s)", res, esp_err_to_name(res));

    rescue_ap_active = false;
    connect_attempts = 0;
}

#if CONFIG_EL_WIFI_FALLBACK
// The rescue access point uses the address from the driver, 192.168.4.1. A
// station with a static address in that subnet would route its own traffic to
// the lamp itself, so move the access point out of the way when needed.
static void configure_rescue_ap_ip(void)
{
    esp_err_t res;
    esp_netif_ip_info_t ip;

    if (!ap_iface || sys_settings.wifi.ip.dhcp)
        return;

    if ((ntohl(ipaddr_addr(sys_settings.wifi.ip.ip)) & 0x00ffffffu) != 0x00c0a804u)
        return;

    memset(&ip, 0, sizeof(ip));
    ip.ip.addr      = ipaddr_addr("192.168.5.1");
    ip.netmask.addr = ipaddr_addr("255.255.255.0");
    ip.gw.addr      = ip.ip.addr;

    esp_netif_dhcps_stop(ap_iface);
    res = esp_netif_set_ip_info(ap_iface, &ip);
    if (res == ESP_OK)
        ESP_LOGW(TAG, "The station address is in 192.168.4.0/24, the rescue access point will use 192.168.5.1");
    else
        ESP_LOGE(TAG, "Could not set the rescue access point address: %d (%s)", res, esp_err_to_name(res));
    esp_netif_dhcps_start(ap_iface);
}
#endif

static void set_ip_info(esp_netif_t *netif)
{
    esp_err_t res;

    if (!netif) return;

    if (!sys_settings.wifi.ip.dhcp || sys_settings.wifi.mode == WIFI_MODE_AP)
    {
        if (sys_settings.wifi.mode == WIFI_MODE_AP)
            esp_netif_dhcps_stop(netif);
        else
            esp_netif_dhcpc_stop(netif);

        esp_netif_ip_info_t ip_info;
        ip_info.ip.addr      = ipaddr_addr(sys_settings.wifi.ip.ip);
        ip_info.netmask.addr = ipaddr_addr(sys_settings.wifi.ip.netmask);
        ip_info.gw.addr      = ipaddr_addr(sys_settings.wifi.ip.gateway);
        res = esp_netif_set_ip_info(netif, &ip_info);
        if (res != ESP_OK)
            ESP_LOGW(TAG, "Error setting IP address %d (%s)", res, esp_err_to_name(res));

        if (sys_settings.wifi.mode == WIFI_MODE_AP)
            esp_netif_dhcps_start(netif);
    }

    esp_netif_dns_info_t dns;
    dns.ip.type = IPADDR_TYPE_V4;
    dns.ip.u_addr.ip4.addr = ipaddr_addr(sys_settings.wifi.ip.dns);
    res = esp_netif_set_dns_info(netif,
            sys_settings.wifi.mode != WIFI_MODE_AP && sys_settings.wifi.ip.dhcp
                ? ESP_NETIF_DNS_FALLBACK
                : ESP_NETIF_DNS_MAIN,
            &dns);
    if (res != ESP_OK)
        ESP_LOGW(TAG, "Error setting DNS address %d (%s)", res, esp_err_to_name(res));
}

static void wifi_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    switch (event_id)
    {
        case WIFI_EVENT_AP_START:
            if (rescue_ap_active)
            {
                ESP_LOGI(TAG, "Rescue access point is up");
                log_ip_info(ap_iface);
            }
            else
            {
                ESP_LOGI(TAG, "WiFi started in access point mode");
                set_ip_info(iface);
                log_ip_info(iface);
            }
            if (bus_send_event(EVENT_NETWORK_UP, NULL, 0) != ESP_OK)
                ESP_LOGW(TAG, "Could not queue network up event");
            break;
        case WIFI_EVENT_STA_START:
            ESP_LOGI(TAG, "WiFi started in station mode, connecting to '%s'", sys_settings.wifi.sta.ssid);
            arm_fallback();
            connect_now(NULL);
            break;
        case WIFI_EVENT_STA_CONNECTED:
            ESP_LOGI(TAG, "WiFi connected to '%s'", sys_settings.wifi.sta.ssid);
            set_ip_info(iface);
            break;
        case WIFI_EVENT_STA_DISCONNECTED:
        {
            const wifi_event_sta_disconnected_t *disconnected = event_data;
            uint32_t delay = retry_delay_s();
            sta_has_ip = false;
            ESP_LOGW(TAG, "Disconnected from '%s' (reason %d), retrying in %u seconds",
                     sys_settings.wifi.sta.ssid, disconnected ? disconnected->reason : -1, (unsigned) delay);
            cancel_timer(grace_timer);
            if (bus_send_event(EVENT_NETWORK_DOWN, NULL, 0) != ESP_OK)
                ESP_LOGW(TAG, "Could not queue network down event");
            arm_fallback();
            start_timer(retry_timer, (uint64_t) delay * 1000);
            break;
        }
        default:
            break;
    }
}

static void ip_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    switch (event_id)
    {
        case IP_EVENT_STA_GOT_IP:
            ESP_LOGI(TAG, "WiFi got IP address, connection attempt %u succeeded", (unsigned) connect_attempts);
            sta_has_ip = true;
            connect_attempts = 0;
            cancel_timer(retry_timer);
            cancel_timer(fallback_timer);
            log_ip_info(iface);
            if (bus_send_event(EVENT_NETWORK_UP, NULL, 0) != ESP_OK)
                ESP_LOGW(TAG, "Could not queue network up event");
            if (rescue_ap_active)
            {
#if CONFIG_EL_WIFI_FALLBACK_GRACE > 0
                ESP_LOGI(TAG, "Keeping the rescue access point for %d more seconds",
                         CONFIG_EL_WIFI_FALLBACK_GRACE);
                start_timer(grace_timer, (uint64_t) CONFIG_EL_WIFI_FALLBACK_GRACE * 1000);
#else
                stop_rescue_ap(NULL);
#endif
            }
            break;
        case IP_EVENT_STA_LOST_IP:
            // The address can go away without the connection being lost (DHCP
            // lease renewal, applying a static address). Reconnecting here is
            // both useless and wrong: the station is still associated, and
            // esp_wifi_connect() would only report ESP_ERR_WIFI_CONN.
            ESP_LOGW(TAG, "WiFi lost IP address");
            sta_has_ip = false;
            if (bus_send_event(EVENT_NETWORK_DOWN, NULL, 0) != ESP_OK)
                ESP_LOGW(TAG, "Could not queue network down event");
            arm_fallback();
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

    wifi_config_t wifi_cfg;
    build_ap_config(&wifi_cfg);
    log_ap_config(&wifi_cfg);

    CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    CHECK(apply_ap_config(&wifi_cfg));
    CHECK(esp_wifi_start());

    return ESP_OK;
}

static esp_err_t init_sta()
{
    ESP_LOGI(TAG, "Starting WiFi in station mode, connecting to '%s'", sys_settings.wifi.sta.ssid);

    iface = esp_netif_create_default_wifi_sta();
    CHECK(esp_netif_set_hostname(iface, APP_NAME));

#if CONFIG_EL_WIFI_FALLBACK
    ap_iface = esp_netif_create_default_wifi_ap();
    CHECK(esp_netif_set_hostname(ap_iface, APP_NAME));
    configure_rescue_ap_ip();
#endif

    const esp_timer_create_args_t retry_args = { .callback = connect_now, .name = "wifi_retry" };
    CHECK(esp_timer_create(&retry_args, &retry_timer));

#if CONFIG_EL_WIFI_FALLBACK
    const esp_timer_create_args_t fallback_args = { .callback = start_rescue_ap, .name = "wifi_fallback" };
    CHECK(esp_timer_create(&fallback_args, &fallback_timer));
    const esp_timer_create_args_t grace_args = { .callback = stop_rescue_ap, .name = "wifi_grace" };
    CHECK(esp_timer_create(&grace_args, &grace_timer));
#endif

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
#if CONFIG_EL_WIFI_FALLBACK
    if (sys_settings.wifi.fallback)
        ESP_LOGI(TAG, "Rescue access point: after %d seconds without network", CONFIG_EL_WIFI_FALLBACK_TIMEOUT);
    else
        ESP_LOGI(TAG, "Rescue access point: disabled");
#endif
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

void wifi_get_status(wifi_status_t *status)
{
    memset(status, 0, sizeof(*status));

    if (sys_settings.wifi.mode == WIFI_MODE_AP)
        status->mode = "ap";
    else if (rescue_ap_active)
        status->mode = "apsta";
    else
        status->mode = "sta";

    status->rescue_ap = rescue_ap_active;
    status->connected = sta_has_ip;
    status->attempts = connect_attempts;

    if (iface && sys_settings.wifi.mode != WIFI_MODE_AP)
    {
        esp_netif_ip_info_t ip_info;
        if (esp_netif_get_ip_info(iface, &ip_info) == ESP_OK && ip_info.ip.addr)
            snprintf(status->ip, sizeof(status->ip), IPSTR, IP2STR(&ip_info.ip));

        snprintf(status->ssid, sizeof(status->ssid), "%s", (const char *) sys_settings.wifi.sta.ssid);

        wifi_ap_record_t ap_info;
        if (sta_has_ip && esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK)
            status->rssi = ap_info.rssi;
    }
    else if (iface)
    {
        esp_netif_ip_info_t ip_info;
        if (esp_netif_get_ip_info(iface, &ip_info) == ESP_OK && ip_info.ip.addr)
            snprintf(status->ip, sizeof(status->ip), IPSTR, IP2STR(&ip_info.ip));
    }

#if CONFIG_EL_WIFI_FALLBACK
    if (rescue_ap_active && ap_iface)
    {
        esp_netif_ip_info_t ip_info;
        if (esp_netif_get_ip_info(ap_iface, &ip_info) == ESP_OK)
            snprintf(status->ap_ip, sizeof(status->ap_ip), IPSTR, IP2STR(&ip_info.ip));
        snprintf(status->ap_ssid, sizeof(status->ap_ssid), "%s", rescue_ap_ssid);
    }
#endif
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
