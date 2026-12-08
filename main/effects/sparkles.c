/**
 * Colored sparkles effect
 */
#include "effects/sparkles.h"

#include <math.h>

#include <esp_timer.h>
#include <lib8tion.h>

#define P_COUNT   0
#define P_SPEED   1
#define P_FADEOUT 2

// The whole effect is driven by the elapsed time, not by the frame count, so
// that its pace does not change with the frame rate. The rates below are
// specified for the reference frame rate and scaled by the Speed parameter:
// the original defaults were tuned for 25 fps, so that is what Speed 10 means.
#define REFERENCE_FPS 25

EFFECT_PARAMS(sparkles, 3) = {
    DECL_PARAM_RANGE(P_COUNT, "Number of sparkles", 1, 50, 10),
    DECL_PARAM_RANGE(P_SPEED, "Speed", 1, 20, 10),
    DECL_PARAM_RANGE(P_FADEOUT, "Fadeout speed", 10, 150, 80),
};

static int64_t last_time;
static int64_t spawn_acc;

esp_err_t effect_sparkles_prepare(framebuffer_t *fb)
{
    (void) fb;

    last_time = esp_timer_get_time();
    spawn_acc = 0;

    return ESP_OK;
}

esp_err_t effect_sparkles_run(framebuffer_t *fb)
{
    CHECK(fb_begin(fb));

    int64_t now = esp_timer_get_time();
    int64_t dt = now - last_time;
    last_time = now;

    // A pause or a stalled frame must not dump a pile of sparkles at once
    if (dt <= 0)
        return fb_end(fb);
    if (dt > 250000)
        dt = 250000;

    float dt_s = (float) dt / 1000000.0f;
    float speed = (float) PARAM_VAL(sparkles, P_SPEED) / 10.0f;

    // Sparkles per second, one per reference frame at Speed 10
    int64_t per_second = (int64_t) PARAM_VAL(sparkles, P_COUNT) * REFERENCE_FPS * speed;
    spawn_acc += dt * per_second;
    unsigned spawns = (unsigned) (spawn_acc / 1000000);
    spawn_acc %= 1000000;
    if (spawns > 100)
        spawns = 100;

    fb_blur2d(fb, 8);
    for (unsigned i = 0; i < spawns; i++)
    {
        uint16_t x = random16_to(fb->width);
        uint16_t y = random16_to(fb->height);

        rgb_t c;
        fb_get_pixel_rgb(fb, x, y, &c);
        if (rgb_luma(c) < 5)
            fb_set_pixel_hsv(fb, x, y, hsv_from_values(random8(), 255, 255));
    }

    // fb_fade() multiplies the pixels every frame, so the per-frame step is
    // derived from the wanted decay per second to keep the trail length
    // independent of the frame rate.
    float fade = (float) PARAM_VAL(sparkles, P_FADEOUT) / 256.0f;
    float decay = -logf(1.0f - fade) * REFERENCE_FPS * speed;
    int fade_amount = (int) lroundf(256.0f * (1.0f - expf(-decay * dt_s)));
    if (fade_amount > 255)
        fade_amount = 255;
    if (fade_amount > 0)
        fb_fade(fb, (uint8_t) fade_amount);

    return fb_end(fb);
}
