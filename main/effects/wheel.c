/**
 * Radiant wheel effect
 */
#include <color.h>
#include <lib8tion.h>
#include <math.h>
#include "wheel.h"

#define P_SPEED 0
#define P_HUE1  1
#define P_SAT1  2
#define P_HUE2  3
#define P_SAT2  4
#define P_RAYS  5

EFFECT_PARAMS(wheel, 6) = {
    DECL_PARAM_RANGE(P_SPEED, "Rotation speed", 0, 255, 60),
    DECL_PARAM_RANGE(P_HUE1, "Hue 1", 0, 255, 0),
    DECL_PARAM_RANGE(P_SAT1, "Saturation 1", 0, 255, 255),
    DECL_PARAM_RANGE(P_HUE2, "Hue 2", 0, 255, 150),
    DECL_PARAM_RANGE(P_SAT2, "Saturation 2", 0, 255, 0),
    DECL_PARAM_RANGE(P_RAYS, "Number of rays", 2, 6, 3),
};

#define BLACK_TH 40
#define BRIGHT_TH 200

#define TWO_PI 6.2831853f

// Both ray colors are converted to RGB once per parameter change instead of
// once per pixel: the brightness curve does not depend on the position
static rgb_t palette1[256];
static rgb_t palette2[256];

static void build_palette(rgb_t *palette, uint8_t hue, uint8_t sat)
{
    for (size_t i = 0; i < 256; i++)
    {
        uint8_t val = (uint8_t) i;
        val = val > BRIGHT_TH ? val : val / 2;
        val = val < BLACK_TH ? 0 : val;
        palette[i] = hsv2rgb_rainbow(hsv_from_values(hue, sat, val));
    }
}

/// atan2 approximation without a library call, error is below 0.07 degrees
static inline float fast_atan2f(float y, float x)
{
    float ax = fabsf(x);
    float ay = fabsf(y);
    float a = ax > ay ? ay / (ax + 1e-6f) : ax / (ay + 1e-6f);
    float s = a * a;
    float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
    if (ay > ax)
        r = 1.57079637f - r;
    if (x < 0.0f)
        r = 3.14159274f - r;
    if (y < 0.0f)
        r = -r;
    return r;
}

esp_err_t effect_wheel_prepare(framebuffer_t *fb)
{
    (void) fb;

    build_palette(palette1, PARAM_VAL(wheel, P_HUE1), PARAM_VAL(wheel, P_SAT1));
    build_palette(palette2, PARAM_VAL(wheel, P_HUE2), PARAM_VAL(wheel, P_SAT2));

    return ESP_OK;
}

esp_err_t effect_wheel_run(framebuffer_t *fb)
{
    CHECK(fb_begin(fb));

    float t = (float)esp_timer_get_time() / 1000000.0f;

    size_t cx = fb->width / 2;
    size_t cy = fb->height / 2;
    float speed = (float)(PARAM_VAL(wheel, P_SPEED)) / 20.0f;

    float offs_y = sinf(t / 2) * fb->height / 3;
    float offs_x = sinf(t / 3) * fb->width / 3;

    // 16-bit phase keeps the quantisation error of a whole turn below 1/256
    uint16_t phase = (uint16_t)(t * speed * (65536.0f / TWO_PI));
    float ray_step = (float)PARAM_VAL(wheel, P_RAYS) * (65536.0f / TWO_PI);

    for (int x = 0; x < fb->width; x++)
        for (int y = 0; y < fb->height; y++)
        {
            float angle = fast_atan2f((float)x - cx + offs_x, (float)y - cy + offs_y);
            uint16_t th = (uint16_t)(angle * ray_step + (float)phase);
            int16_t s = sin16(th);
            uint16_t val = (uint16_t)((int32_t)abs(s) * 255 / 32767);

            fb_set_pixel_rgb(fb, x, fb->height - 1 - y,
                    (s > 0 ? palette1 : palette2)[val > 255 ? 255 : val]);
        }

    return fb_end(fb);
}
