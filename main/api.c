#include "api.h"
#include <cJSON.h>
#include <lwip/ip_addr.h>
#include <esp_ota_ops.h>
#include <esp_timer.h>
#include <math.h>
#include <inttypes.h>
#include "settings.h"
#include "storage.h"
#include "effect.h"
#include "effects/gif.h"
#include "surface.h"
#include "wifi.h"
#include "ota.h"

#define GIF_UPLOAD_CHUNK 4096

// How long to wait for the rest of a POST body that has already started to arrive
#define MAX_POST_READ_TIMEOUT_US (5 * 1000 * 1000)

static esp_err_t respond_json(httpd_req_t *req, cJSON *resp)
{
    httpd_resp_set_type(req, "application/json");

    char *txt = cJSON_Print(resp);
    esp_err_t res = httpd_resp_sendstr(req, txt);
    free(txt);

    cJSON_Delete(resp);

    return res;
}

static esp_err_t respond_api(httpd_req_t *req, esp_err_t err, const char *message)
{
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddNumberToObject(resp, "result", err);
    cJSON_AddStringToObject(resp, "name", esp_err_to_name(err));
    cJSON_AddStringToObject(resp, "message", message ? message : "");

    return respond_json(req, resp);
}

static bool is_gif_effect(size_t effect)
{
    return effect < effects_count && effects[effect].run == effect_gif_run;
}

static cJSON *effect_params_json(size_t effect)
{
    cJSON *params = cJSON_CreateArray();
    for (size_t c = 0; c < effects[effect].params_count; c++)
    {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddItemToArray(params, p);
        cJSON_AddStringToObject(p, "name", effects[effect].params[c].name);
        cJSON_AddNumberToObject(p, "min", effects[effect].params[c].min);
        cJSON_AddNumberToObject(p, "max", effects[effect].params[c].max);
        cJSON_AddNumberToObject(p, "default", effects[effect].params[c].def);
        cJSON_AddNumberToObject(p, "value", effects[effect].params[c].value);
        cJSON_AddNumberToObject(p, "type", effects[effect].params[c].type);

        // The GIF effect lets the user pick between the GIF files in storage
        if (is_gif_effect(effect) && !strcmp(effects[effect].params[c].name, "File"))
        {
            cJSON *items = cJSON_AddArrayToObject(p, "items");
            for (size_t i = 0; i < effect_gif_count(); i++)
                cJSON_AddItemToArray(items, cJSON_CreateString(effect_gif_name(i)));
        }
        else if (effects[effect].params[c].type == PARAM_TYPE_ENUM && effects[effect].params[c].items)
        {
            cJSON *items = cJSON_AddArrayToObject(p, "items");
            for (size_t i = 0; i <= effects[effect].params[c].max; i++)
                cJSON_AddItemToArray(items, cJSON_CreateString(effects[effect].params[c].items[i]));
        }
    }
    return params;
}

// Rejects requests sent by other sites (CSRF). A browser always adds `Origin`
// to cross-origin POST requests, so a mismatch with `Host` means the request
// was not made by our own web UI.
static esp_err_t check_origin(httpd_req_t *req, const char **msg)
{
    *msg = NULL;

    char origin[64];
    if (httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin)) == ESP_OK)
    {
        const char *origin_host = strstr(origin, "://");
        origin_host = origin_host ? origin_host + 3 : origin;

        char host[64];
        if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK
            || strcmp(origin_host, host))
        {
            *msg = "Cross-origin requests are not allowed";
            return ESP_ERR_INVALID_ARG;
        }
    }

    return ESP_OK;
}

static esp_err_t check_request(httpd_req_t *req, const char **msg)
{
    esp_err_t err = check_origin(req, msg);
    if (err != ESP_OK)
        return err;

    // Cross-origin JSON requests need a CORS preflight, which we never approve
    char type[40];
    if (httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type)) != ESP_OK
        || strncmp(type, "application/json", sizeof("application/json") - 1))
    {
        *msg = "Content-Type must be application/json";
        return ESP_ERR_INVALID_ARG;
    }

    return ESP_OK;
}

// Reads an integer field and checks it against [min, max] before it is narrowed
// to a C integer type: casting first would turn 257 into 1 and hide the mistake.
static bool json_uint(cJSON *item, uint32_t min, uint32_t max, uint32_t *out)
{
    if (!cJSON_IsNumber(item))
        return false;

    double value = cJSON_GetNumberValue(item);

    // Rejects NaN as well, because every comparison with NaN is false
    if (!(value >= (double) min && value <= (double) max))
        return false;

    if (value != floor(value))
        return false;

    *out = (uint32_t) value;
    return true;
}

static esp_err_t read_uint(cJSON *item, const char *what, uint32_t min, uint32_t max,
        uint32_t *out, char *err, size_t err_size)
{
    if (json_uint(item, min, max, out))
        return ESP_OK;

    snprintf(err, err_size, "%s must be an integer in %" PRIu32 "..%" PRIu32, what, min, max);
    return ESP_ERR_INVALID_ARG;
}

static esp_err_t parse_post_json(httpd_req_t *req, const char **msg, cJSON **json)
{
    *msg = NULL;
    *json = NULL;
    esp_err_t err = ESP_OK;

    char *buf = NULL;

    err = check_request(req, msg);
    if (err != ESP_OK)
        goto exit;

    if (!req->content_len)
    {
        err = ESP_ERR_INVALID_ARG;
        *msg = "No POST data";
        goto exit;
    }

    if (req->content_len >= MAX_POST_SIZE)
    {
        err = ESP_ERR_NO_MEM;
        *msg = "POST data too big";
        goto exit;
    }

    buf = malloc(req->content_len + 1);
    if (!buf)
    {
        err = ESP_ERR_NO_MEM;
        *msg = "Out of memory";
        goto exit;
    }

    // The body may arrive in several pieces: httpd_req_recv() returns only what
    // is already in the socket, so keep reading until content_len is collected.
    size_t received = 0;
    const int64_t deadline = esp_timer_get_time() + MAX_POST_READ_TIMEOUT_US;

    while (received < (size_t) req->content_len)
    {
        int res = httpd_req_recv(req, buf + received, (size_t) req->content_len - received);
        if (res == HTTPD_SOCK_ERR_TIMEOUT)
        {
            if (esp_timer_get_time() > deadline)
            {
                err = ESP_FAIL;
                *msg = "Timed out reading the request body";
                goto exit;
            }
            continue;
        }

        if (res <= 0)
        {
            err = ESP_FAIL;
            *msg = res ? "Socket error" : "Connection closed by peer";
            goto exit;
        }

        received += (size_t) res;
    }
    buf[req->content_len] = 0;

    *json = cJSON_Parse(buf);
    if (!*json)
    {
        err = ESP_ERR_INVALID_ARG;
        *msg = "Invalid JSON";
    }

exit:
    if (buf)
        free(buf);
    return err;
}

////////////////////////////////////////////////////////////////////////////////

static esp_err_t get_info(httpd_req_t *req)
{
    const esp_app_desc_t *app_desc = esp_app_get_description();

    cJSON *res = cJSON_CreateObject();
    cJSON_AddStringToObject(res, "app_name", app_desc->project_name);
    cJSON_AddStringToObject(res, "app_version", app_desc->version);
    cJSON_AddStringToObject(res, "build_date", app_desc->date);
    cJSON_AddStringToObject(res, "idf_ver", app_desc->idf_ver);
    cJSON_AddBoolToObject(res, "ota", ota_supported());

    wifi_status_t net;
    wifi_get_status(&net);
    cJSON *network = cJSON_AddObjectToObject(res, "network");
    cJSON_AddStringToObject(network, "mode", net.mode);
    cJSON_AddBoolToObject(network, "connected", net.connected);
    cJSON_AddBoolToObject(network, "rescue_ap", net.rescue_ap);
    cJSON_AddStringToObject(network, "ip", net.ip);
    if (net.ssid[0])
        cJSON_AddStringToObject(network, "ssid", net.ssid);
    if (net.connected)
        cJSON_AddNumberToObject(network, "rssi", net.rssi);
    cJSON_AddNumberToObject(network, "attempts", net.attempts);
    if (net.rescue_ap)
    {
        cJSON_AddStringToObject(network, "rescue_ap_ssid", net.ap_ssid);
        cJSON_AddStringToObject(network, "rescue_ap_ip", net.ap_ip);
    }

    return respond_json(req, res);
}

static const httpd_uri_t route_get_info = {
    .uri = "/api/info",
    .method = HTTP_GET,
    .handler = get_info
};

////////////////////////////////////////////////////////////////////////////////

static esp_err_t post_settings_reset(httpd_req_t *req)
{
    const char *msg = NULL;
    esp_err_t res = check_request(req, &msg);
    if (res != ESP_OK)
        return respond_api(req, res, msg);

    res = sys_settings_reset();
    if (res == ESP_OK)
        res = vol_settings_reset();
    return respond_api(req, res, res == ESP_OK ? "Reboot to apply" : NULL);
}

static const httpd_uri_t route_post_settings_reset = {
    .uri = "/api/settings/reset",
    .method = HTTP_POST,
    .handler = post_settings_reset
};

////////////////////////////////////////////////////////////////////////////////

static esp_err_t get_settings_wifi(httpd_req_t *req)
{
    cJSON *res = cJSON_CreateObject();
    cJSON_AddNumberToObject(res, "mode", sys_settings.wifi.mode);
    cJSON_AddBoolToObject(res, "fallback", sys_settings.wifi.fallback);

    cJSON *ip = cJSON_CreateObject();
    cJSON_AddItemToObject(res, "ip", ip);
    cJSON_AddBoolToObject(ip, "dhcp", sys_settings.wifi.ip.dhcp);
    cJSON_AddStringToObject(ip, "ip", sys_settings.wifi.ip.ip);
    cJSON_AddStringToObject(ip, "netmask", sys_settings.wifi.ip.netmask);
    cJSON_AddStringToObject(ip, "gateway", sys_settings.wifi.ip.gateway);
    cJSON_AddStringToObject(ip, "dns", sys_settings.wifi.ip.dns);

    cJSON *ap = cJSON_CreateObject();
    cJSON_AddItemToObject(res, "ap", ap);
    cJSON_AddStringToObject(ap, "ssid", (char *)sys_settings.wifi.ap.ssid);
    cJSON_AddNumberToObject(ap, "channel", sys_settings.wifi.ap.channel);
    cJSON_AddBoolToObject(ap, "password_set", sys_settings.wifi.ap.password[0] != 0);

    cJSON *sta = cJSON_CreateObject();
    cJSON_AddItemToObject(res, "sta", sta);
    cJSON_AddStringToObject(sta, "ssid", (char *)sys_settings.wifi.sta.ssid);
    cJSON_AddBoolToObject(sta, "password_set", sys_settings.wifi.sta.password[0] != 0);

    return respond_json(req, res);
}

static const httpd_uri_t route_get_settings_wifi = {
    .uri = "/api/settings/wifi",
    .method = HTTP_GET,
    .handler = get_settings_wifi
};

////////////////////////////////////////////////////////////////////////////////

static esp_err_t post_settings_wifi(httpd_req_t *req)
{
    const char *msg = NULL;
    cJSON *json = NULL;
    char msg_buf[80];

    esp_err_t err = parse_post_json(req, &msg, &json);
    if (err != ESP_OK)
        goto exit;

    cJSON *mode_item = cJSON_GetObjectItem(json, "mode");
    if (!cJSON_IsNumber(mode_item))
    {
        msg = "Item `mode` not found or invalid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }

    // Optional: an omitted flag keeps the current value, which lets old clients
    // and hand-written scripts change other settings without knowing about it.
    cJSON *fallback_item = cJSON_GetObjectItem(json, "fallback");
    if (fallback_item && !cJSON_IsBool(fallback_item))
    {
        msg = "Item `fallback` not found or invalid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }

    cJSON *ip = cJSON_GetObjectItem(json, "ip");
    if (!ip)
    {
        msg = "Object `ip` not found or invalid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    cJSON *ip_dhcp_item = cJSON_GetObjectItem(ip, "dhcp");
    if (!cJSON_IsBool(ip_dhcp_item))
    {
        msg = "Object `ip.dhcp` not found or invalid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    cJSON *ip_ip_item = cJSON_GetObjectItem(ip, "ip");
    if (!cJSON_IsString(ip_ip_item) || ipaddr_addr(cJSON_GetStringValue(ip_ip_item)) == IPADDR_NONE)
    {
        msg = "Item `ip.ip` not found, invalid or not an IP address";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    cJSON *ip_netmask_item = cJSON_GetObjectItem(ip, "netmask");
    if (!cJSON_IsString(ip_netmask_item) || ipaddr_addr(cJSON_GetStringValue(ip_netmask_item)) == IPADDR_NONE)
    {
        msg = "Item `ip.netmask` not found, invalid or not an IP address";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    cJSON *ip_gateway_item = cJSON_GetObjectItem(ip, "gateway");
    if (!cJSON_IsString(ip_gateway_item) || ipaddr_addr(cJSON_GetStringValue(ip_gateway_item)) == IPADDR_NONE)
    {
        msg = "Item `ip.gateway` not found, invalid or not an IP address";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    cJSON *ip_dns_item = cJSON_GetObjectItem(ip, "dns");
    if (!cJSON_IsString(ip_dns_item) || ipaddr_addr(cJSON_GetStringValue(ip_dns_item)) == IPADDR_NONE)
    {
        msg = "Item `ip.dns` not found, invalid or not an IP address";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }

    cJSON *ap = cJSON_GetObjectItem(json, "ap");
    if (!ap)
    {
        msg = "Object `ap` not found or invalid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    cJSON *ap_ssid_item = cJSON_GetObjectItem(ap, "ssid");
    if (!cJSON_IsString(ap_ssid_item))
    {
        msg = "Item `ap.ssid` not found or invalid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    cJSON *ap_channel_item = cJSON_GetObjectItem(ap, "channel");
    if (!cJSON_IsNumber(ap_channel_item))
    {
        msg = "Item `ap.channel` not found or invalid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    cJSON *ap_password_item = cJSON_GetObjectItem(ap, "password");
    if (ap_password_item && !cJSON_IsString(ap_password_item))
    {
        msg = "Item `ap.password` not found or invalid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }

    cJSON *sta = cJSON_GetObjectItem(json, "sta");
    if (!sta)
    {
        msg = "Object `sta` not found or invalid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    cJSON *sta_ssid_item = cJSON_GetObjectItem(sta, "ssid");
    if (!cJSON_IsString(sta_ssid_item))
    {
        msg = "Item `sta.ssid` not found or invalid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    cJSON *sta_password_item = cJSON_GetObjectItem(sta, "password");
    if (sta_password_item && !cJSON_IsString(sta_password_item))
    {
        msg = "Item `sta.password` not found or invalid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }

    uint32_t mode_value = 0;
    err = read_uint(mode_item, "Item `mode`", 0, UINT8_MAX, &mode_value, msg_buf, sizeof(msg_buf));
    if (err != ESP_OK)
    {
        msg = msg_buf;
        goto exit;
    }
    uint8_t mode = (uint8_t) mode_value;
    if (mode != WIFI_MODE_AP && mode != WIFI_MODE_STA)
    {
        msg = "Invalid mode value";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    const char *ap_ssid = cJSON_GetStringValue(ap_ssid_item);
    size_t len = strlen(ap_ssid);
    if (!len || len >= sizeof(sys_settings.wifi.ap.ssid))
    {
        msg = "Invalid ap.ssid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    uint32_t ap_channel_value = 0;
    err = read_uint(ap_channel_item, "Item `ap.channel`", WIFI_AP_CHANNEL_AUTO, WIFI_AP_CHANNEL_MAX, &ap_channel_value, msg_buf, sizeof(msg_buf));
    if (err != ESP_OK)
    {
        msg = msg_buf;
        goto exit;
    }
    uint8_t ap_channel = (uint8_t) ap_channel_value;
    // An omitted password keeps the saved one, an empty string makes an open network
    const char *ap_password = ap_password_item ? cJSON_GetStringValue(ap_password_item) : NULL;
    if (ap_password)
    {
        len = strlen(ap_password);
        // WPA2 passphrase is 8..63 characters
        if (len && (len < 8 || len >= sizeof(sys_settings.wifi.ap.password)))
        {
            msg = "ap.password must be empty or 8..63 characters";
            err = ESP_ERR_INVALID_ARG;
            goto exit;
        }
    }
    const char *sta_ssid = cJSON_GetStringValue(sta_ssid_item);
    len = strlen(sta_ssid);
    if (!len || len >= sizeof(sys_settings.wifi.sta.ssid))
    {
        msg = "Invalid sta.ssid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    // An omitted password keeps the saved one, an empty string makes an open network
    const char *sta_password = sta_password_item ? cJSON_GetStringValue(sta_password_item) : NULL;
    if (sta_password)
    {
        len = strlen(sta_password);
        // WPA2 passphrase is 8..63 characters
        if (len && (len < 8 || len >= sizeof(sys_settings.wifi.sta.password)))
        {
            msg = "sta.password must be empty or 8..63 characters";
            err = ESP_ERR_INVALID_ARG;
            goto exit;
        }
    }

    sys_settings.wifi.mode = mode;
    if (fallback_item)
        sys_settings.wifi.fallback = cJSON_IsTrue(fallback_item);
    memset(&sys_settings.wifi.ip, 0, sizeof(sys_settings.wifi.ip));
    sys_settings.wifi.ip.dhcp = cJSON_IsTrue(ip_dhcp_item);
    strncpy(sys_settings.wifi.ip.ip, cJSON_GetStringValue(ip_ip_item), sizeof(sys_settings.wifi.ip.ip) - 1);
    strncpy(sys_settings.wifi.ip.netmask, cJSON_GetStringValue(ip_netmask_item), sizeof(sys_settings.wifi.ip.netmask) - 1);
    strncpy(sys_settings.wifi.ip.gateway, cJSON_GetStringValue(ip_gateway_item), sizeof(sys_settings.wifi.ip.gateway) - 1);
    strncpy(sys_settings.wifi.ip.dns, cJSON_GetStringValue(ip_dns_item), sizeof(sys_settings.wifi.ip.dns) - 1);
    sys_settings.wifi.ap.channel = ap_channel;
    memset(sys_settings.wifi.ap.ssid, 0, sizeof(sys_settings.wifi.ap.ssid));
    memset(sys_settings.wifi.sta.ssid, 0, sizeof(sys_settings.wifi.sta.ssid));
    strncpy((char *)sys_settings.wifi.ap.ssid, ap_ssid, sizeof(sys_settings.wifi.ap.ssid) - 1);
    strncpy((char *)sys_settings.wifi.sta.ssid, sta_ssid, sizeof(sys_settings.wifi.sta.ssid) - 1);
    if (ap_password)
    {
        memset(sys_settings.wifi.ap.password, 0, sizeof(sys_settings.wifi.ap.password));
        strncpy((char *)sys_settings.wifi.ap.password, ap_password, sizeof(sys_settings.wifi.ap.password) - 1);
    }
    if (sta_password)
    {
        memset(sys_settings.wifi.sta.password, 0, sizeof(sys_settings.wifi.sta.password));
        strncpy((char *)sys_settings.wifi.sta.password, sta_password, sizeof(sys_settings.wifi.sta.password) - 1);
    }

    err = sys_settings_save();
    msg = err != ESP_OK
            ? "Error saving system settings"
            : "Settings saved, reboot to apply";

exit:
    if (json) cJSON_Delete(json);
    return respond_api(req, err, msg);
}

static const httpd_uri_t route_post_settings_wifi = {
    .uri = "/api/settings/wifi",
    .method = HTTP_POST,
    .handler = post_settings_wifi
};

////////////////////////////////////////////////////////////////////////////////

static esp_err_t get_settings_leds(httpd_req_t *req)
{
    cJSON *res = cJSON_CreateObject();
    cJSON_AddNumberToObject(res, "block_width", sys_settings.leds.block_width);
    cJSON_AddNumberToObject(res, "block_height", sys_settings.leds.block_height);
    cJSON_AddNumberToObject(res, "horizontal_blocks_count", sys_settings.leds.horizontal_blocks_count);
    cJSON_AddNumberToObject(res, "vertical_blocks_count", sys_settings.leds.vertical_blocks_count);
    cJSON_AddNumberToObject(res, "type", sys_settings.leds.type);
    cJSON_AddNumberToObject(res, "surface_rotation", sys_settings.leds.surface_rotation);
    cJSON_AddNumberToObject(res, "led_current", sys_settings.leds.led_current);
    cJSON_AddNumberToObject(res, "current_limit", sys_settings.leds.current_limit);

    return respond_json(req, res);
}

static const httpd_uri_t route_get_settings_leds = {
    .uri = "/api/settings/leds",
    .method = HTTP_GET,
    .handler = get_settings_leds
};

////////////////////////////////////////////////////////////////////////////////

static esp_err_t post_settings_leds(httpd_req_t *req)
{
    const char *msg = NULL;
    cJSON *json = NULL;
    char msg_buf[80];

    esp_err_t err = parse_post_json(req, &msg, &json);
    if (err != ESP_OK)
        goto exit;

    cJSON *block_width_item = cJSON_GetObjectItem(json, "block_width");
    if (!cJSON_IsNumber(block_width_item))
    {
        msg = "Field `block_width` not found or invalid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    cJSON *block_height_item = cJSON_GetObjectItem(json, "block_height");
    if (!cJSON_IsNumber(block_height_item))
    {
        msg = "Field `block_height` not found or invalid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    cJSON *horizontal_blocks_count_item = cJSON_GetObjectItem(json, "horizontal_blocks_count");
    if (!cJSON_IsNumber(horizontal_blocks_count_item))
    {
        msg = "Field `horizontal_blocks_count` not found or invalid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    cJSON *vertical_blocks_count_item = cJSON_GetObjectItem(json, "vertical_blocks_count");
    if (!cJSON_IsNumber(vertical_blocks_count_item))
    {
        msg = "Field `vertical_blocks_count` not found or invalid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    cJSON *type_item = cJSON_GetObjectItem(json, "type");
    if (!cJSON_IsNumber(type_item))
    {
        msg = "Field `type` not found or invalid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    cJSON *surface_rotation_item = cJSON_GetObjectItem(json, "surface_rotation");
    if (!cJSON_IsNumber(surface_rotation_item))
    {
        msg = "Field `surface_rotation` not found or invalid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    cJSON *limit_item = cJSON_GetObjectItem(json, "current_limit");
    if (!cJSON_IsNumber(limit_item))
    {
        msg = "Field `current_limit` not found or invalid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    cJSON *led_current_item = cJSON_GetObjectItem(json, "led_current");
    if (!cJSON_IsNumber(led_current_item))
    {
        msg = "Field `led_current` not found or invalid";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }

    uint32_t block_width_value = 0;
    uint32_t block_height_value = 0;
    err = read_uint(block_width_item, "Field `block_width`", MIN_BLOCK_SIZE, MAX_BLOCK_SIZE,
            &block_width_value, msg_buf, sizeof(msg_buf));
    if (err == ESP_OK)
        err = read_uint(block_height_item, "Field `block_height`", MIN_BLOCK_SIZE, MAX_BLOCK_SIZE,
                &block_height_value, msg_buf, sizeof(msg_buf));
    if (err != ESP_OK)
    {
        msg = msg_buf;
        goto exit;
    }

    size_t block_width = block_width_value;
    size_t block_height = block_height_value;

    if (block_height * block_width > MAX_BLOCK_LEDS)
    {
        msg = "Too much LEDs in single block";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }

    uint32_t horizontal_blocks_value = 0;
    uint32_t vertical_blocks_value = 0;
    err = read_uint(horizontal_blocks_count_item, "Field `horizontal_blocks_count`", 1, MAX_SURFACE_BLOCKS,
            &horizontal_blocks_value, msg_buf, sizeof(msg_buf));
    if (err == ESP_OK)
        err = read_uint(vertical_blocks_count_item, "Field `vertical_blocks_count`", 1, MAX_SURFACE_BLOCKS,
                &vertical_blocks_value, msg_buf, sizeof(msg_buf));
    if (err != ESP_OK)
    {
        msg = msg_buf;
        goto exit;
    }

    uint8_t horizontal_blocks_count = (uint8_t) horizontal_blocks_value;
    uint8_t vertical_blocks_count = (uint8_t) vertical_blocks_value;

    if (horizontal_blocks_count * vertical_blocks_count > MAX_SURFACE_BLOCKS)
    {
        msg = "Invalid number of blocks";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }

    uint32_t surface_rotation_value = 0;
    err = read_uint(surface_rotation_item, "Field `surface_rotation`", SURFACE_ROTATION_0, SURFACE_ROTATION_270,
            &surface_rotation_value, msg_buf, sizeof(msg_buf));
    if (err != ESP_OK)
    {
        msg = msg_buf;
        goto exit;
    }

    uint32_t type_value = 0;
    err = read_uint(type_item, "Field `type`", 0, UINT8_MAX, &type_value, msg_buf, sizeof(msg_buf));
    if (err != ESP_OK)
    {
        msg = msg_buf;
        goto exit;
    }
    uint8_t type = (uint8_t) type_value;
    if (type >= LED_TYPE_MAX)
    {
        msg = "Invalid LED type";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }

    size_t leds = block_width * block_height * horizontal_blocks_count * vertical_blocks_count;
    uint32_t led_current = 0;
    err = read_uint(led_current_item, "Field `led_current`", 1, LED_CURRENT_MAX,
            &led_current, msg_buf, sizeof(msg_buf));
    if (err != ESP_OK)
    {
        msg = msg_buf;
        goto exit;
    }

    uint32_t limit = 0;
    err = read_uint(limit_item, "Field `current_limit`", 1, (uint32_t) CONFIG_EL_MATRIX_MAX_CURRENT,
            &limit, msg_buf, sizeof(msg_buf));
    if (err != ESP_OK)
    {
        msg = msg_buf;
        goto exit;
    }

    if (limit < leds * led_current / 50)
    {
        msg = "Current limit too low";
        err = ESP_ERR_INVALID_ARG;
        goto exit;
    }

    sys_settings.leds.block_width = block_width;
    sys_settings.leds.block_height = block_height;
    sys_settings.leds.horizontal_blocks_count = horizontal_blocks_count;
    sys_settings.leds.vertical_blocks_count = vertical_blocks_count;
    sys_settings.leds.type = type;
    sys_settings.leds.surface_rotation = (uint8_t) surface_rotation_value;
    sys_settings.leds.led_current = (uint8_t) led_current;
    sys_settings.leds.current_limit = limit;

    err = sys_settings_save();
    msg = err != ESP_OK
            ? "Error saving system settings"
            : "Settings saved, reboot to apply";

exit:
    if (json) cJSON_Delete(json);
    return respond_api(req, err, msg);
}

static const httpd_uri_t route_post_settings_leds = {
    .uri = "/api/settings/leds",
    .method = HTTP_POST,
    .handler = post_settings_leds
};

////////////////////////////////////////////////////////////////////////////////

static esp_err_t post_reboot(httpd_req_t *req)
{
    const char *msg = NULL;
    esp_err_t res = check_request(req, &msg);
    if (res != ESP_OK)
        return respond_api(req, res, msg);

    esp_restart();

    return ESP_OK; // dummy
}

static const httpd_uri_t route_post_reboot = {
    .uri = "/api/reboot",
    .method = HTTP_POST,
    .handler = post_reboot
};

////////////////////////////////////////////////////////////////////////////////

static esp_err_t get_effects(httpd_req_t *req)
{
    cJSON *res = cJSON_CreateArray();
    for (size_t i = 0; i < effects_count; i++)
    {
        cJSON *e = cJSON_CreateObject();
        cJSON_AddItemToArray(res, e);
        cJSON_AddStringToObject(e, "name", effects[i].name);
        cJSON_AddItemToObject(e, "params", effect_params_json(i));
    }

    return respond_json(req, res);
}

static const httpd_uri_t route_get_effects = {
    .uri = "/api/effects",
    .method = HTTP_GET,
    .handler = get_effects
};

////////////////////////////////////////////////////////////////////////////////

static esp_err_t post_effects_reset(httpd_req_t *req)
{
    const char *msg = NULL;
    esp_err_t res = check_request(req, &msg);
    if (res != ESP_OK)
        return respond_api(req, res, msg);

    res = effects_reset();
    return respond_api(req, res, res == ESP_OK ?
            "Effect settings reset" : "Error resetting effects");
}

static const httpd_uri_t route_post_effects_reset = {
    .uri = "/api/effects/reset",
    .method = HTTP_POST,
    .handler = post_effects_reset
};

////////////////////////////////////////////////////////////////////////////////

static esp_err_t get_lamp_state(httpd_req_t *req)
{
    cJSON *res = cJSON_CreateObject();
    cJSON_AddBoolToObject(res, "on", surface_is_playing());
    cJSON_AddNumberToObject(res, "effect", vol_settings.effect);
    cJSON_AddNumberToObject(res, "brightness", vol_settings.brightness);
    cJSON_AddNumberToObject(res, "fps", vol_settings.fps);
    cJSON_AddNumberToObject(res, "fps_limit", surface_fps_limit());

    return respond_json(req, res);
}

static const httpd_uri_t route_get_lamp_state = {
    .uri = "/api/lamp/state",
    .method = HTTP_GET,
    .handler = get_lamp_state
};

////////////////////////////////////////////////////////////////////////////////

static esp_err_t post_lamp_state(httpd_req_t *req)
{
    const char *msg = NULL;
    cJSON *json = NULL;
    char msg_buf[80];

    esp_err_t err = parse_post_json(req, &msg, &json);
    if (err != ESP_OK)
        goto exit;

    cJSON *on_item = cJSON_GetObjectItem(json, "on");
    if (on_item && !cJSON_IsBool(on_item))
    {
        err = ESP_ERR_INVALID_ARG;
        msg = "Invalid `on` item";
        goto exit;
    }
    cJSON *effect_item = cJSON_GetObjectItem(json, "effect");
    if (effect_item && !cJSON_IsNumber(effect_item))
    {
        err = ESP_ERR_INVALID_ARG;
        msg = "Invalid `effect` item";
        goto exit;
    }
    cJSON *brightness_item = cJSON_GetObjectItem(json, "brightness");
    if (brightness_item && !cJSON_IsNumber(brightness_item))
    {
        err = ESP_ERR_INVALID_ARG;
        msg = "Invalid `brightness` item";
        goto exit;
    }
    cJSON *fps_item = cJSON_GetObjectItem(json, "fps");
    if (fps_item && !cJSON_IsNumber(fps_item))
    {
        err = ESP_ERR_INVALID_ARG;
        msg = "Invalid `fps` item";
        goto exit;
    }

    if (effect_item)
    {
        uint32_t effect_value = 0;
        err = read_uint(effect_item, "Item `effect`", 0, (uint32_t) effects_count - 1,
                &effect_value, msg_buf, sizeof(msg_buf));
        if (err != ESP_OK)
        {
            msg = msg_buf;
            goto exit;
        }
        err = surface_set_effect(effect_value);
        if (err != ESP_OK)
        {
            msg = "Effect setting error";
            goto exit;
        }
    }
    if (on_item)
    {
        err = cJSON_IsTrue(on_item) ? surface_play() : surface_stop();
        if (err != ESP_OK)
        {
            msg = "On/off lamp error";
            goto exit;
        }
    }
    if (brightness_item)
    {
        uint32_t brightness_value = 0;
        err = read_uint(brightness_item, "Item `brightness`", 0, 255,
                &brightness_value, msg_buf, sizeof(msg_buf));
        if (err != ESP_OK)
        {
            msg = msg_buf;
            goto exit;
        }
        err = surface_set_brightness((uint8_t) brightness_value);
        if (err != ESP_OK)
        {
            msg = "Brightness setting error";
            goto exit;
        }
    }
    if (fps_item)
    {
        uint32_t fps_value = 0;
        err = read_uint(fps_item, "Item `fps`", 1, FPS_MAX, &fps_value, msg_buf, sizeof(msg_buf));
        if (err != ESP_OK)
        {
            msg = msg_buf;
            goto exit;
        }
        uint8_t fps = (uint8_t) fps_value;
        uint8_t limit = surface_fps_limit();
        if (fps > limit)
        {
            ESP_LOGW(TAG, "Requested FPS %d is too high for the current block size, limiting to %d", fps, limit);
            fps = limit;
            msg = "FPS limited to the maximum value supported by the current block size";
        }

        err = surface_set_fps(fps);
        if (err != ESP_OK)
        {
            msg = "FPS setting error";
            goto exit;
        }
    }

exit:
    if (json) cJSON_Delete(json);
    return respond_api(req, err, msg);
}

static const httpd_uri_t route_post_lamp_state = {
    .uri = "/api/lamp/state",
    .method = HTTP_POST,
    .handler = post_lamp_state
};

////////////////////////////////////////////////////////////////////////////////

static size_t gif_index_of_current_effect(void)
{
    return vol_settings.effect;
}

// Re-prepares the GIF effect when it is the active one, so a new or deleted
// file shows up immediately instead of on the next effect change
static void refresh_active_gif(size_t effect)
{
    if (!is_gif_effect(effect) || vol_settings.effect != effect)
        return;

    esp_err_t err = surface_prepare_effect(effect);
    if (err != ESP_OK)
        ESP_LOGW(TAG, "Could not reload the GIF effect (%s)", esp_err_to_name(err));
}

static esp_err_t get_gifs(httpd_req_t *req)
{
    effect_gif_reload_list();

    cJSON *res = cJSON_CreateObject();
    cJSON *gifs = cJSON_AddArrayToObject(res, "gifs");
    for (size_t i = 0; i < effect_gif_count(); i++)
    {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddItemToArray(gifs, item);
        cJSON_AddStringToObject(item, "name", effect_gif_name(i));
        cJSON_AddNumberToObject(item, "size", (double) effect_gif_size(i));
    }

    cJSON_AddNumberToObject(res, "max_file_size", GIF_MAX_FILE_SIZE);
    cJSON_AddNumberToObject(res, "max_files", GIF_MAX_FILES);

    return respond_json(req, res);
}

static const httpd_uri_t route_get_gifs = {
    .uri = "/api/gifs",
    .method = HTTP_GET,
    .handler = get_gifs
};

static esp_err_t post_gif(httpd_req_t *req)
{
    const char *msg = NULL;
    esp_err_t err = check_origin(req, &msg);
    if (err != ESP_OK)
        return respond_api(req, err, msg);

    char type[40];
    if (httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type)) != ESP_OK
        || strncmp(type, "image/gif", sizeof("image/gif") - 1))
        return respond_api(req, ESP_ERR_INVALID_ARG, "Content-Type must be image/gif");

    if (req->content_len <= 0)
        return respond_api(req, ESP_ERR_INVALID_ARG, "Empty request body");

    if ((size_t) req->content_len > GIF_MAX_FILE_SIZE)
        return respond_api(req, ESP_ERR_INVALID_SIZE, "GIF is larger than 64 KiB");

    int slot = storage_gif_free_slot();
    if (slot < 0)
        return respond_api(req, ESP_ERR_NO_MEM, "No free GIF slots, delete a GIF first");

    char name[16];
    storage_gif_slot_name((unsigned) slot, name, sizeof(name));

    err = storage_gif_upload_open(name);
    if (err != ESP_OK)
        return respond_api(req, err, err == ESP_ERR_NO_MEM ? "No free GIF slots, delete a GIF first"
                                                          : "Failed to start the upload");

    // The body goes straight to the temporary file, chunk by chunk, so the
    // device does not need a buffer as large as the GIF itself.
    char *chunk = malloc(GIF_UPLOAD_CHUNK);
    if (!chunk)
    {
        storage_gif_upload_abort();
        return respond_api(req, ESP_ERR_NO_MEM, "Not enough memory for the upload buffer");
    }

    size_t received = 0;
    while (received < (size_t) req->content_len)
    {
        size_t left = (size_t) req->content_len - received;
        if (left > GIF_UPLOAD_CHUNK)
            left = GIF_UPLOAD_CHUNK;

        int r = httpd_req_recv(req, chunk, left);
        if (r == HTTPD_SOCK_ERR_TIMEOUT)
            continue;
        if (r <= 0)
        {
            free(chunk);
            storage_gif_upload_abort();
            return respond_api(req, ESP_FAIL, "Failed to receive the request body");
        }

        err = storage_gif_upload_write(chunk, (size_t) r);
        if (err != ESP_OK)
        {
            free(chunk);
            storage_gif_upload_abort();
            return respond_api(req, err, err == ESP_ERR_INVALID_SIZE ? "GIF is larger than 64 KiB"
                                                                     : "No space left for another GIF");
        }

        received += (size_t) r;
    }
    free(chunk);

    FILE *check = storage_gif_upload_reader();
    if (!check)
    {
        storage_gif_upload_abort();
        return respond_api(req, ESP_FAIL, "Failed to read back the uploaded GIF");
    }

    err = effect_gif_validate(check, &msg);
    fclose(check);

    if (err != ESP_OK)
    {
        storage_gif_upload_abort();
        return respond_api(req, err, msg);
    }

    err = storage_gif_upload_commit();
    if (err != ESP_OK)
        return respond_api(req, err, "Failed to save the GIF");

    effect_gif_reload_list();
    refresh_active_gif(gif_index_of_current_effect());

    ESP_LOGI(TAG, "GIF '%s' uploaded (%u bytes)", name, (unsigned) received);
    return respond_api(req, ESP_OK, NULL);
}

static const httpd_uri_t route_post_gif = {
    .uri = "/api/gifs",
    .method = HTTP_POST,
    .handler = post_gif
};

static esp_err_t get_gif_file(httpd_req_t *req)
{
    char name[GIF_MAX_NAME_LEN + 1] = {0};
    char query[96];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK
        || httpd_query_key_value(query, "name", name, sizeof(name)) != ESP_OK)
        return respond_api(req, ESP_ERR_INVALID_ARG, "Query parameter `name` is required");

    if (!storage_gif_valid_name(name))
        return respond_api(req, ESP_ERR_INVALID_ARG, "Invalid GIF name");

    uint8_t *data = NULL;
    size_t size = 0;
    esp_err_t err = storage_gif_read(name, &data, &size);
    if (err != ESP_OK)
        return respond_api(req, err, "GIF not found");

    httpd_resp_set_type(req, "image/gif");
    char disp[64];
    snprintf(disp, sizeof(disp), "inline; filename=\"%s\"", name);
    httpd_resp_set_hdr(req, "Content-Disposition", disp);

    err = ESP_OK;
    size_t sent = 0;
    while (sent < size)
    {
        size_t chunk = MIN(size - sent, (size_t) 4096);
        esp_err_t r = httpd_resp_send_chunk(req, (const char *) data + sent, chunk);
        if (r != ESP_OK)
        {
            err = r;
            break;
        }
        sent += chunk;
    }
    if (err == ESP_OK)
        err = httpd_resp_send_chunk(req, NULL, 0);

    free(data);
    return err;
}

static const httpd_uri_t route_get_gif_file = {
    .uri = "/api/gifs/file",
    .method = HTTP_GET,
    .handler = get_gif_file
};

static esp_err_t post_gif_delete(httpd_req_t *req)
{
    const char *msg = NULL;
    cJSON *json = NULL;

    esp_err_t err = parse_post_json(req, &msg, &json);
    if (err != ESP_OK)
        goto exit;

    cJSON *name_item = cJSON_GetObjectItem(json, "name");
    if (!cJSON_IsString(name_item))
    {
        err = ESP_ERR_INVALID_ARG;
        msg = "Field `name` not found or invalid";
        goto exit;
    }

    err = storage_gif_delete(cJSON_GetStringValue(name_item));
    if (err != ESP_OK)
    {
        msg = err == ESP_ERR_NOT_FOUND ? "GIF not found" : "Failed to delete the GIF";
        goto exit;
    }

    effect_gif_reload_list();
    refresh_active_gif(gif_index_of_current_effect());

exit:
    if (json) cJSON_Delete(json);
    return respond_api(req, err, msg);
}

static const httpd_uri_t route_post_gif_delete = {
    .uri = "/api/gifs/delete",
    .method = HTTP_POST,
    .handler = post_gif_delete
};

////////////////////////////////////////////////////////////////////////////////

static esp_err_t post_ota(httpd_req_t *req)
{
    const char *msg = NULL;
    esp_err_t err = check_origin(req, &msg);
    if (err != ESP_OK)
        return respond_api(req, err, msg);

    char type[40];
    if (httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type)) != ESP_OK
        || strncmp(type, "application/octet-stream", sizeof("application/octet-stream") - 1))
        return respond_api(req, ESP_ERR_INVALID_ARG, "Content-Type must be application/octet-stream");

    err = ota_upload(req, &msg);
    return respond_api(req, err, err == ESP_OK ? "The firmware is uploaded, the lamp is restarting" : msg);
}

static const httpd_uri_t route_post_ota = {
    .uri = "/api/ota",
    .method = HTTP_POST,
    .handler = post_ota
};

////////////////////////////////////////////////////////////////////////////////

static esp_err_t get_lamp_effect(httpd_req_t *req)
{
    cJSON *res = cJSON_CreateObject();
    cJSON_AddNumberToObject(res, "effect", vol_settings.effect);
    cJSON_AddBoolToObject(res, "has_files", is_gif_effect(vol_settings.effect));
    cJSON_AddItemToObject(res, "params", effect_params_json(vol_settings.effect));
    return respond_json(req, res);
}

static const httpd_uri_t route_get_lamp_effect = {
    .uri = "/api/lamp/effect",
    .method = HTTP_GET,
    .handler = get_lamp_effect
};

////////////////////////////////////////////////////////////////////////////////

static esp_err_t post_lamp_effect(httpd_req_t *req)
{
    const char *msg = NULL;
    cJSON *json = NULL;
    char msg_buf[80];

    esp_err_t err = parse_post_json(req, &msg, &json);
    if (err != ESP_OK)
        goto exit;

    size_t effect = vol_settings.effect;

    cJSON *effect_item = cJSON_GetObjectItem(json, "effect");
    if (effect_item)
    {
        uint32_t effect_value = 0;
        err = read_uint(effect_item, "Item `effect`", 0, (uint32_t) effects_count - 1,
                &effect_value, msg_buf, sizeof(msg_buf));
        if (err != ESP_OK)
        {
            msg = msg_buf;
            goto exit;
        }
        effect = effect_value;
    }

    cJSON *params = cJSON_GetObjectItem(json, "params");
    if (!cJSON_IsArray(params))
    {
        err = ESP_ERR_INVALID_ARG;
        msg = "Invalid JSON, `params` must be array";
        goto exit;
    }

    if (cJSON_GetArraySize(params) != effects[effect].params_count)
    {
        err = ESP_ERR_INVALID_ARG;
        msg = "Invalid JSON, array size is not equal to effect params count";
        goto exit;
    }

    if (effects[effect].params_count > EFFECT_PARAMS_MAX)
    {
        err = ESP_ERR_INVALID_STATE;
        msg = "Effect has too many parameters";
        goto exit;
    }

    uint8_t values[EFFECT_PARAMS_MAX];

    for (size_t p = 0; p < effects[effect].params_count; p++)
    {
        cJSON *item = cJSON_GetArrayItem(params, (int)p);
        char what[48];
        snprintf(what, sizeof(what), "Parameter `%s`", effects[effect].params[p].name);

        uint32_t value = 0;
        err = read_uint(item, what, effects[effect].params[p].min, effects[effect].params[p].max,
                &value, msg_buf, sizeof(msg_buf));
        if (err != ESP_OK)
        {
            msg = msg_buf;
            goto exit;
        }

        values[p] = (uint8_t) value;
    }

    // The whole set goes in at once, so the effect is restarted once and never
    // sees a mix of old and new parameters.
    err = effect_params_set(effect, values, effects[effect].params_count);
    if (err != ESP_OK)
    {
        msg = "Error set parameter";
        goto exit;
    }

exit:
    if (json) cJSON_Delete(json);
    return respond_api(req, err, msg);
}

static const httpd_uri_t route_post_lamp_effect = {
    .uri = "/api/lamp/effect",
    .method = HTTP_POST,
    .handler = post_lamp_effect
};

////////////////////////////////////////////////////////////////////////////////

esp_err_t api_init(httpd_handle_t server)
{
    CHECK(httpd_register_uri_handler(server, &route_get_info));
    CHECK(httpd_register_uri_handler(server, &route_post_settings_reset));
    CHECK(httpd_register_uri_handler(server, &route_get_settings_wifi));
    CHECK(httpd_register_uri_handler(server, &route_post_settings_wifi));
    CHECK(httpd_register_uri_handler(server, &route_get_settings_leds));
    CHECK(httpd_register_uri_handler(server, &route_post_settings_leds));
    CHECK(httpd_register_uri_handler(server, &route_post_reboot));
    CHECK(httpd_register_uri_handler(server, &route_get_effects));
    CHECK(httpd_register_uri_handler(server, &route_post_effects_reset));
    CHECK(httpd_register_uri_handler(server, &route_get_lamp_state));
    CHECK(httpd_register_uri_handler(server, &route_post_lamp_state));
    CHECK(httpd_register_uri_handler(server, &route_get_lamp_effect));
    CHECK(httpd_register_uri_handler(server, &route_post_lamp_effect));
    CHECK(httpd_register_uri_handler(server, &route_get_gifs));
    CHECK(httpd_register_uri_handler(server, &route_post_gif));
    CHECK(httpd_register_uri_handler(server, &route_get_gif_file));
    CHECK(httpd_register_uri_handler(server, &route_post_gif_delete));
    CHECK(httpd_register_uri_handler(server, &route_post_ota));

    return ESP_OK;
}
