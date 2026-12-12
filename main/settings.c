#include "settings.h"
#include <string.h>
#include <nvs_flash.h>
#include <nvs.h>
#include "surface.h"

static const char *STORAGE_SYSTEM_NAME   = "system";
static const char *STORAGE_VOLATILE_NAME = "volatile";

static const char *OPT_MAGIC    = "magic";
static const char *OPT_SETTINGS = "settings";

system_settings_t sys_settings = { 0 };
volatile_settings_t vol_settings = { 0 };

static const system_settings_t sys_defaults = {
    .wifi = {
        .mode     = DEFAULT_WIFI_MODE,
        .fallback = CONFIG_EL_WIFI_FALLBACK,
        .ip = {
            .dhcp    = DEFAULT_WIFI_DHCP,
            .ip      = CONFIG_EL_WIFI_IP,
            .netmask = CONFIG_EL_WIFI_NETMASK,
            .gateway = CONFIG_EL_WIFI_GATEWAY,
            .dns     = CONFIG_EL_WIFI_DNS,
        },
        .ap = {
            .ssid           = CONFIG_EL_WIFI_AP_SSID,
            .channel        = CONFIG_EL_WIFI_AP_CHANNEL,
            .password       = CONFIG_EL_WIFI_AP_PASSWD,
            .max_connection = DEFAULT_WIFI_AP_MAXCONN,
            .authmode       = WIFI_AUTH_WPA_WPA2_PSK
        },
        .sta = {
            .ssid               = CONFIG_EL_WIFI_STA_SSID,
            .password           = CONFIG_EL_WIFI_STA_PASSWD,
            .threshold.authmode = WIFI_AUTH_WPA2_PSK,
        },
    },
    .leds = {
        .block_width             = CONFIG_EL_MATRIX_WIDTH,
        .block_height            = CONFIG_EL_MATRIX_HEIGHT,
        .horizontal_blocks_count = CONFIG_EL_MATRIX_HORIZONTAL_BLOCKS,
        .vertical_blocks_count   = CONFIG_EL_MATRIX_VERTICAL_BLOCKS,
        .type                    = DEFAULT_LED_TYPE,
        .surface_rotation        = DEFAULT_SURFACE_ROTATION,
        .led_current             = CONFIG_EL_SINGLE_LED_CURRENT_MA,
        .current_limit           = CONFIG_EL_MATRIX_MAX_CURRENT,
    },
};

static const volatile_settings_t vol_defaults = {
    .fps        = CONFIG_EL_FPS_DEFAULT,
    .brightness = CONFIG_EL_BRIGHTNESS_DEFAULT,
    .effect     = CONFIG_EL_EFFECT_DEFAULT,
};

// Bring LED settings loaded from NVS (or the build defaults) into the range
// supported by the hardware: uniform block size within limits, at most
// MAX_SURFACE_BLOCKS blocks and at most MAX_BLOCK_LEDS per block.
static bool sys_settings_fix_leds()
{
    bool fixed = false;

    if (sys_settings.leds.block_width < MIN_BLOCK_SIZE || sys_settings.leds.block_width > MAX_BLOCK_SIZE)
    {
        sys_settings.leds.block_width = sys_defaults.leds.block_width;
        fixed = true;
    }
    if (sys_settings.leds.block_height < MIN_BLOCK_SIZE || sys_settings.leds.block_height > MAX_BLOCK_SIZE)
    {
        sys_settings.leds.block_height = sys_defaults.leds.block_height;
        fixed = true;
    }
    if (sys_settings.leds.block_width * sys_settings.leds.block_height > MAX_BLOCK_LEDS)
    {
        sys_settings.leds.block_width = MAX_BLOCK_LEDS / sys_settings.leds.block_height;
        fixed = true;
    }
    if (sys_settings.leds.horizontal_blocks_count < 1 || sys_settings.leds.vertical_blocks_count < 1 ||
        sys_settings.leds.horizontal_blocks_count * sys_settings.leds.vertical_blocks_count > MAX_SURFACE_BLOCKS)
    {
        sys_settings.leds.horizontal_blocks_count = sys_defaults.leds.horizontal_blocks_count;
        sys_settings.leds.vertical_blocks_count = sys_defaults.leds.vertical_blocks_count;
        fixed = true;
    }
    if (sys_settings.leds.type >= LED_TYPE_MAX)
    {
        sys_settings.leds.type = sys_defaults.leds.type;
        fixed = true;
    }
    if (sys_settings.leds.surface_rotation > SURFACE_ROTATION_270)
    {
        sys_settings.leds.surface_rotation = sys_defaults.leds.surface_rotation;
        fixed = true;
    }
    if (sys_settings.leds.current_limit < 1 ||
        sys_settings.leds.current_limit > CONFIG_EL_MATRIX_MAX_CURRENT)
    {
        sys_settings.leds.current_limit = sys_defaults.leds.current_limit;
        fixed = true;
    }
    // The field is a uint8_t, so only the lower bound can be violated
    if (!sys_settings.leds.led_current)
    {
        sys_settings.leds.led_current = sys_defaults.leds.led_current;
        fixed = true;
    }

    return fixed;
}

// The channel is a uint8_t, so a stale blob can hold any value. The driver
// rejects everything outside 0..13 and then the access point never starts,
// which leaves a device without a web interface unreachable.
static bool sys_settings_fix_wifi()
{
    bool fixed = false;

    if (sys_settings.wifi.ap.channel > WIFI_AP_CHANNEL_MAX)
    {
        sys_settings.wifi.ap.channel = sys_defaults.wifi.ap.channel;
        fixed = true;
    }

    return fixed;
}

// The strings are stored in fixed size arrays without their length, so a blob
// written by a different build or by a partial write may leave them without
// the trailing zero. Cut them at the field boundary and replace the access
// point SSID: the interface cannot be started with an empty SSID.
static bool fix_string(void *buffer, size_t size)
{
    char *value = buffer;

    if (value[size - 1] != '\0')
    {
        value[size - 1] = '\0';
        return true;
    }

    return false;
}

static bool sys_settings_fix_strings()
{
    bool fixed = false;

    if (fix_string(sys_settings.wifi.ip.ip, sizeof(sys_settings.wifi.ip.ip)))
        fixed = true;
    if (fix_string(sys_settings.wifi.ip.netmask, sizeof(sys_settings.wifi.ip.netmask)))
        fixed = true;
    if (fix_string(sys_settings.wifi.ip.gateway, sizeof(sys_settings.wifi.ip.gateway)))
        fixed = true;
    if (fix_string(sys_settings.wifi.ip.dns, sizeof(sys_settings.wifi.ip.dns)))
        fixed = true;
    if (fix_string(sys_settings.wifi.ap.ssid, sizeof(sys_settings.wifi.ap.ssid)))
        fixed = true;
    if (fix_string(sys_settings.wifi.ap.password, sizeof(sys_settings.wifi.ap.password)))
        fixed = true;
    if (fix_string(sys_settings.wifi.sta.ssid, sizeof(sys_settings.wifi.sta.ssid)))
        fixed = true;
    if (fix_string(sys_settings.wifi.sta.password, sizeof(sys_settings.wifi.sta.password)))
        fixed = true;

    if (!sys_settings.wifi.ap.ssid[0])
    {
        memcpy(sys_settings.wifi.ap.ssid, sys_defaults.wifi.ap.ssid, sizeof(sys_settings.wifi.ap.ssid));
        fixed = true;
    }

    return fixed;
}

// Clamp FPS to what the current LED geometry can physically refresh.
static bool vol_settings_fix_fps()
{
    size_t leds = (size_t)sys_settings.leds.block_width * sys_settings.leds.block_height;
    uint8_t limit = max_fps_for_leds(leds);
    uint8_t fps = vol_settings.fps < 1 ? 1 : vol_settings.fps;

    if (fps > limit)
    {
        ESP_LOGW(TAG, "FPS %d is too high for %d LEDs per block, limiting to %d", fps, (int)leds, limit);
        fps = limit;
    }

    if (fps == vol_settings.fps)
        return false;

    vol_settings.fps = fps;
    return true;
}

static esp_err_t storage_load(const char *storage_name, void *target, size_t size)
{
    nvs_handle_t nvs;
    esp_err_t res;

    ESP_LOGD(TAG, "Reading settings from '%s'...", storage_name);

    CHECK(nvs_open(storage_name, NVS_READONLY, &nvs));

    uint32_t magic = 0;
    res = nvs_get_u32(nvs, OPT_MAGIC, &magic);
    if (magic != SETTINGS_MAGIC)
    {
        ESP_LOGW(TAG, "Invalid magic 0x%08lx, expected 0x%08x", magic, SETTINGS_MAGIC);
        res = ESP_FAIL;
    }
    if (res != ESP_OK)
    {
        nvs_close(nvs);
        return res;
    }

    size_t tmp = size;
    res = nvs_get_blob(nvs, OPT_SETTINGS, target, &tmp);
    if (tmp != size) // NOLINT
    {
        ESP_LOGW(TAG, "Invalid settings size");
        res = ESP_FAIL;
    }
    if (res != ESP_OK)
    {
        ESP_LOGE(TAG, "Error reading settings %d (%s)", res, esp_err_to_name(res));
        nvs_close(nvs);
        return res;
    }

    nvs_close(nvs);

    ESP_LOGD(TAG, "Settings read from '%s'", storage_name);

    return ESP_OK;
}

static esp_err_t storage_save(const char *storage_name, const void *source, size_t size)
{
    ESP_LOGD(TAG, "Saving settings to '%s'...", storage_name);

    nvs_handle_t nvs;
    esp_err_t res = nvs_open(storage_name, NVS_READWRITE, &nvs);
    if (res != ESP_OK)
    {
        ESP_LOGE(TAG, "Could not open NVS to write: %s", esp_err_to_name(res));
        return res;
    }

    res = nvs_set_u32(nvs, OPT_MAGIC, SETTINGS_MAGIC);
    if (res == ESP_OK)
        res = nvs_set_blob(nvs, OPT_SETTINGS, source, size);

    nvs_close(nvs);

    if (res != ESP_OK)
    {
        ESP_LOGE(TAG, "Error writing NVS settings: %s", esp_err_to_name(res));
        return res;
    }

    ESP_LOGD(TAG, "Settings saved to '%s'", storage_name);

    return ESP_OK;
}

////////////////////////////////////////////////////////////////////////////////

esp_err_t settings_init()
{
    esp_err_t res = nvs_flash_init();
    if (res == ESP_ERR_NVS_NO_FREE_PAGES || res == ESP_ERR_NVS_NEW_VERSION_FOUND)
    {
        ESP_LOGW(TAG, "NVS is unusable (%s), erasing it", esp_err_to_name(res));
        CHECK_LOGE(nvs_flash_erase(), "Could not erase NVS flash");
        CHECK_LOGE(nvs_flash_init(), "Could not init NVS flash");
        CHECK_LOGE(sys_settings_reset(), "Could not reset system settings");
        CHECK_LOGE(vol_settings_reset(), "Could not reset volatile settings");
        res = ESP_OK;
    }
    return res;
}

esp_err_t sys_settings_reset()
{
    memcpy(&sys_settings, &sys_defaults, sizeof(system_settings_t));
    if (sys_settings_fix_leds())
        ESP_LOGW(TAG, "Default LED settings do not fit hardware limits and were corrected");
    CHECK(sys_settings_save());

    ESP_LOGW(TAG, "System settings have been reset to defaults");

    return ESP_OK;
}

esp_err_t sys_settings_load()
{
    esp_err_t res = storage_load(STORAGE_SYSTEM_NAME, &sys_settings, sizeof(system_settings_t));
    if (res != ESP_OK)
        return sys_settings_reset();

    bool strings_fixed = sys_settings_fix_strings();
    bool wifi_fixed = sys_settings_fix_wifi();
    bool leds_fixed = sys_settings_fix_leds();

    if (strings_fixed)
        ESP_LOGW(TAG, "Stored strings are not valid, corrected values will be used");
    if (wifi_fixed)
        ESP_LOGW(TAG, "Stored Wi-Fi settings are not supported by the hardware, corrected values will be used");
    if (leds_fixed)
        ESP_LOGW(TAG, "LED settings are not supported by the hardware, corrected values will be used");

    if (strings_fixed || wifi_fixed || leds_fixed)
    {
        if (sys_settings_save() != ESP_OK)
            ESP_LOGW(TAG, "Could not save corrected settings");
    }

    return ESP_OK;
}

esp_err_t sys_settings_save()
{
    return storage_save(STORAGE_SYSTEM_NAME, &sys_settings, sizeof(system_settings_t));
}

esp_err_t vol_settings_reset()
{
    memcpy(&vol_settings, &vol_defaults, sizeof(volatile_settings_t));
    vol_settings_fix_fps();
    CHECK(vol_settings_save());

    ESP_LOGW(TAG, "Volatile settings have been reset to defaults");

    return ESP_OK;
}

esp_err_t vol_settings_load()
{
    esp_err_t res = storage_load(STORAGE_VOLATILE_NAME, &vol_settings, sizeof(volatile_settings_t));
    if (res != ESP_OK)
        return vol_settings_reset();

    if (vol_settings_fix_fps())
    {
        if (vol_settings_save() != ESP_OK)
            ESP_LOGW(TAG, "Could not save corrected FPS setting");
    }

    return ESP_OK;
}

esp_err_t vol_settings_save()
{
    return storage_save(STORAGE_VOLATILE_NAME, &vol_settings, sizeof(volatile_settings_t));
}
