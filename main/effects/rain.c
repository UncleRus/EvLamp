/**
 * Rain effect by Shaitan
 */
#include "effects/rain.h"

#include <esp_timer.h>
#include <lib8tion.h>

#define MODE_SINGLE_COLOR 0

#define P_MODE    0
#define P_HUE     1
#define P_DENSITY 2
#define P_TAIL    3
#define P_SPEED   4

EFFECT_PARAMS(rain, 5) = {
    DECL_PARAM_BOOL(P_MODE, "Colored", 0),
    DECL_PARAM_RANGE(P_HUE, "Hue", 0, 255, HUE_AQUA),
    DECL_PARAM_RANGE(P_DENSITY, "Density", 0, 100, 50),
    DECL_PARAM_RANGE(P_TAIL, "Tail length", 100, 200, 150),
    DECL_PARAM_RANGE(P_SPEED, "Speed", 1, 20, 10),
};

// The drops used to fall one row per frame and the picture was tuned for
// 20 fps, so the fall is now driven by the elapsed time with that frame rate
// as the reference. Speed 10 means the old 20 rows per second, which puts the
// original look exactly in the middle of the range.
#define REFERENCE_FPS 20
#define SPEED_UNIT 2

static uint8_t density;

static int64_t last_us;
static float shift_acc;

esp_err_t effect_rain_prepare(framebuffer_t *fb)
{
    density = 255 - qadd8(PARAM_VAL(rain, P_DENSITY), 155);
    last_us = esp_timer_get_time();
    shift_acc = 0.0f;
    return ESP_OK;
}

esp_err_t effect_rain_run(framebuffer_t *fb)
{
    int64_t now = esp_timer_get_time();
    int64_t delta_us = now - last_us;
    last_us = now;
    if (delta_us < 0 || delta_us > 250000)
        delta_us = 250000;
    float dt = delta_us / 1000000.0f;

    shift_acc += dt * PARAM_VAL(rain, P_SPEED) * SPEED_UNIT;
    int rows = (int) shift_acc;
    shift_acc -= rows;
    if ((size_t) rows > fb->height)
        rows = (int) fb->height;

    CHECK(fb_begin(fb));

    // Each shifted row is one old frame of rain: the drops spawn, lose a bit of
    // brightness and fall a row, so a tail keeps its length in pixels when the
    // speed changes
    for (int row = 0; row < rows; row++)
    {
        for (size_t x = 0; x < fb->width; x++)
        {
            rgb_t c;
            fb_get_pixel_rgb(fb, x, fb->height - 1, &c);
            if (!rgb_luma(c) && random8_to(density) == 0)
                fb_set_pixel_hsv(fb, x, fb->height - 1,
                        hsv_from_values(PARAM_VAL(rain, P_MODE) == MODE_SINGLE_COLOR ? PARAM_VAL(rain, P_HUE) : random8(), 255, 255));
            else
            {
                c = rgb_scale(c, PARAM_VAL(rain, P_TAIL) + random8_to(100) - 50);
                fb_set_pixel_rgb(fb, x, fb->height - 1, rgb_luma(c) < 3 ? rgb_from_values(0, 0, 0) : c);
            }
        }
        fb_shift(fb, 1, FB_SHIFT_DOWN);
    }

    return fb_end(fb);
}
