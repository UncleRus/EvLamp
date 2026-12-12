#ifndef EVLAMP_SETTINGS_H_
#define EVLAMP_SETTINGS_H_

#include "common.h"

typedef enum {
    SURFACE_ROTATION_0 = 0,
    SURFACE_ROTATION_90,
    SURFACE_ROTATION_180,
    SURFACE_ROTATION_270
} surface_rotation_t;

typedef struct
{
    struct {
        uint32_t mode;
        bool fallback;
        struct {
            bool dhcp;
            char ip[16];
            char netmask[16];
            char gateway[16];
            char dns[16];
        } ip;
        wifi_ap_config_t ap;
        wifi_sta_config_t sta;
    } wifi;
    struct {
        uint8_t block_width;
        uint8_t block_height;
        uint8_t horizontal_blocks_count;
        uint8_t vertical_blocks_count;
        uint8_t type;
        uint8_t surface_rotation;
        // Current consumed by a single LED at full brightness, mA. The total
        // limit below is divided by it to get the hardware brightness cap.
        uint8_t led_current;
        uint32_t current_limit;
    } leds;
} system_settings_t;

extern system_settings_t sys_settings;

typedef struct
{
    uint8_t fps;
    uint8_t brightness;
    size_t effect;
} volatile_settings_t;

extern volatile_settings_t vol_settings;

esp_err_t settings_init();

esp_err_t sys_settings_reset();

esp_err_t sys_settings_load();

esp_err_t sys_settings_save();

esp_err_t vol_settings_reset();

esp_err_t vol_settings_load();

esp_err_t vol_settings_save();

#endif /* EVLAMP_SETTINGS_H_ */
