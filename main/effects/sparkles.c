/**
 * Colored sparkles effect
 */
#include "effects/sparkles.h"

#include <esp_timer.h>
#include <lib8tion.h>

#define P_SPEED   0
#define P_FADEOUT 1

// Sparkles are spawned at a rate that does not depend on the frame rate: one
// unit of Speed means 200 attempts per second, so the default 5 gives the same
// ten sparkles per frame as before at 100 fps, and half as many at 50 fps.
#define SPAWN_PER_SPEED  200
#define SPAWN_PERIOD_US  (1000000 / SPAWN_PER_SPEED)

EFFECT_PARAMS(sparkles, 2) = {
    DECL_PARAM_RANGE(P_SPEED, "Spawn speed", 1, 20, 5),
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
    if (dt < 0 || dt > 250000)
        dt = 250000;

    spawn_acc += dt * PARAM_VAL(sparkles, P_SPEED);
    unsigned spawns = (unsigned) (spawn_acc / SPAWN_PERIOD_US);
    spawn_acc %= SPAWN_PERIOD_US;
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
    fb_fade(fb, PARAM_VAL(sparkles, P_FADEOUT));

    return fb_end(fb);
}
