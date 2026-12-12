#ifndef EVLAMP_CONFIG_H_
#define EVLAMP_CONFIG_H_

#include <stddef.h>
#include <stdint.h>

////////////////////////////////////////////////////////////////////////////////
/// System

#if !defined(CONFIG_IDF_TARGET_ESP32) && !defined(CONFIG_IDF_TARGET_ESP32S3)
    #error Unsupported target
#endif

#define APP_NAME "EvLamp"

////////////////////////////////////////////////////////////////////////////////
/// LED types

typedef enum {
    LED_TYPE_WS2812 = 0,
    LED_TYPE_SK6812,
    LED_TYPE_APA106,
    LED_TYPE_SM16703,
    LED_TYPE_MAX
} led_type_t;

////////////////////////////////////////////////////////////////////////////////
/// Settings

// The magic doubles as the settings layout version: settings_magic.h is
// generated from the declarations of system_settings_t, so a stored blob of an
// older layout is discarded instead of being reinterpreted.
// A mismatch resets the settings to the build defaults (including Wi-Fi ones).
// Constraints that change without touching the layout (an allowed channel
// range, for example) are handled by the checks in settings.c.
#include "settings_magic.h"

#ifdef CONFIG_EL_WIFI_MODE_AP
    #define DEFAULT_WIFI_MODE WIFI_MODE_AP
#else
    #define DEFAULT_WIFI_MODE WIFI_MODE_STA
#endif

#if CONFIG_EL_WIFI_DHCP
    #define DEFAULT_WIFI_DHCP true
#else
    #define DEFAULT_WIFI_DHCP false
#endif

#define DEFAULT_WIFI_AP_MAXCONN 5

// ESP32 and ESP32-S3 are 2.4 GHz only, so the access point channel is either
// 0 (let the driver pick one) or an explicit channel. The driver starts with
// the world country code (01), which allows only 1..11: a higher value makes
// the access point refuse to start and leaves the device without a web UI.
#define WIFI_AP_CHANNEL_AUTO    0
#define WIFI_AP_CHANNEL_MAX     11

#if CONFIG_EL_LED_TYPE_APA106
    #define DEFAULT_LED_TYPE LED_TYPE_APA106
#elif CONFIG_EL_LED_TYPE_SK6812
    #define DEFAULT_LED_TYPE LED_TYPE_SK6812
#elif CONFIG_EL_LED_TYPE_SM16703
    #define DEFAULT_LED_TYPE LED_TYPE_SM16703
#else
    #define DEFAULT_LED_TYPE LED_TYPE_WS2812
#endif

#if CONFIG_EL_SURFACE_ROTATION_90
    #define DEFAULT_SURFACE_ROTATION SURFACE_ROTATION_90
#elif CONFIG_EL_SURFACE_ROTATION_180
    #define DEFAULT_SURFACE_ROTATION SURFACE_ROTATION_180
#elif CONFIG_EL_SURFACE_ROTATION_270
    #define DEFAULT_SURFACE_ROTATION SURFACE_ROTATION_270
#else
    #define DEFAULT_SURFACE_ROTATION SURFACE_ROTATION_0
#endif

////////////////////////////////////////////////////////////////////////////////
/// Bus

#define BUS_QUEUE_LEN 10
#define BUS_TIMEOUT_MS 500
#define BUS_EVENT_DATA_SIZE 64

////////////////////////////////////////////////////////////////////////////////
/// Main task

#define MAIN_TASK_STACK_SIZE 8192
#define MAIN_TASK_PRIORITY 5

////////////////////////////////////////////////////////////////////////////////
/// Surface

#define FPS_MAX 120
#define SURFACE_TASK_STACK_SIZE 8192
#define MAX_SURFACE_BLOCKS 8 // RMT_CHANNEL_MAX
#define MAX_BLOCK_LEDS 1024
#define MIN_BLOCK_SIZE 8
#define MAX_BLOCK_SIZE 128

// Current consumed by a single LED at full brightness, mA. WS2812B draws up to
// 60 mA, SK6812 RGBW up to 80 mA; the upper bound of the setting keeps a typo
// from making the brightness cap meaningless.
#define LED_CURRENT_MAX 255

// espressif/led_strip transmits a '1' bit in 1.5 us (worst case for WS2812
// and SK6812), i.e. 36 us per LED, plus a 280 us reset. The limit keeps a 5%
// margin for effect rendering: 25 FPS at 1024 LEDs, 50 FPS at 512 LEDs.
#define FPS_LIMIT_NUM 950000
#define LED_FRAME_WORST_US(leds) ((leds) * 36 + 280)

static inline uint8_t max_fps_for_leds(size_t leds)
{
    uint32_t limit = FPS_LIMIT_NUM / LED_FRAME_WORST_US(leds);
    return limit > FPS_MAX ? FPS_MAX : (uint8_t)limit;
}

#if CONFIG_EL_MATRIX_HORIZONTAL_BLOCKS * CONFIG_EL_MATRIX_VERTICAL_BLOCKS > MAX_SURFACE_BLOCKS
    #error Too much LED blocks!
#endif

////////////////////////////////////////////////////////////////////////////////
/// Webserver

#define HTTPD_STACK_SIZE 32768
#define MAX_POST_SIZE 4096

#endif /* EVLAMP_CONFIG_H_ */
