/**
 * TV static effect
 *
 * An old analog TV tuned to an empty channel: constant snow, a rolling hum bar
 * and occasional dropout lines.
 */
#include "effects/tvstatic.h"

#include <math.h>

#include <esp_timer.h>
#include <lib8tion.h>

#define P_TINT  0
#define P_SAT   1
#define P_NOISE 2
#define P_SPEED 3

EFFECT_PARAMS(tvstatic, 4) = {
    DECL_PARAM_RANGE(P_TINT, "Tint", 0, 255, 150),
    DECL_PARAM_RANGE(P_SAT, "Saturation", 0, 255, 24),
    DECL_PARAM_RANGE(P_NOISE, "Noise level", 0, 255, 200),
    DECL_PARAM_RANGE(P_SPEED, "Roll speed", 1, 20, 10),
};

// The bar rolled with every frame tuned for 20 fps, so its position is now
// derived from the elapsed time with that frame rate as the reference
#define REFERENCE_FPS 20

static rgb_t palette[256];
static int64_t start_us;

esp_err_t effect_tvstatic_prepare(framebuffer_t *fb)
{
    // the snow itself is grey with a slight tint, so a lookup table spares the
    // per-pixel HSV conversion
    for (size_t i = 0; i < 256; i++)
        palette[i] = hsv2rgb_rainbow(hsv_from_values(PARAM_VAL(tvstatic, P_TINT), PARAM_VAL(tvstatic, P_SAT), i));
    start_us = esp_timer_get_time();
    return ESP_OK;
}

esp_err_t effect_tvstatic_run(framebuffer_t *fb)
{
    CHECK(fb_begin(fb));

    float t = (esp_timer_get_time() - start_us) / 1000000.0f;
    uint8_t noise = PARAM_VAL(tvstatic, P_NOISE);

    // the hum bar rolls down the screen and wraps around
    float roll = fmodf(t * PARAM_VAL(tvstatic, P_SPEED) * 2.0f, fb->height + 4.0f) - 2.0f;
    // now and then the sync drops out for a whole line
    size_t drop_row = fb->height;
    if (!random8_to(8))
        drop_row = random16_to(fb->height);

    for (size_t y = 0; y < fb->height; y++)
    {
        // 1 inside the bar, -1 in the darker zone behind it, 0 elsewhere
        float d = (float) y - roll;
        int band = 0;
        if (d > -1.5f && d < 1.5f)
            band = 1;
        else if (d >= 1.5f && d < 4.0f)
            band = -1;

        for (size_t x = 0; x < fb->width; x++)
        {
            uint8_t v = scale8_video(random8(), noise);
            if (band > 0)
                v = qadd8(v, 96);
            else if (band < 0)
                v = qsub8(v, 32);
            if (y == drop_row)
                v = qsub8(v, 160);
            fb_set_pixel_rgb(fb, x, y, palette[v]);
        }
    }

    return fb_end(fb);
}
