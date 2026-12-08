/**
 * Warp effect
 *
 * A flight through a star field: the stars come out of the depth, speed up as
 * they approach the viewer and leave streaks behind.
 */
#include "effects/warp.h"

#include <math.h>

#include <esp_timer.h>
#include <lib8tion.h>

#define P_SPEED  0
#define P_STARS  1
#define P_HUE    2
#define P_STREAK 3
#define P_SAT    4

EFFECT_PARAMS(warp, 5) = {
    DECL_PARAM_RANGE(P_SPEED, "Speed", 1, 50, 20),
    DECL_PARAM_RANGE(P_STARS, "Stars", 4, 255, 20),
    DECL_PARAM_RANGE(P_HUE, "Hue", 0, 255, 160),
    DECL_PARAM_RANGE(P_STREAK, "Streak", 1, 8, 3),
    DECL_PARAM_RANGE(P_SAT, "Saturation", 0, 255, 96),
};

#define WARP_MAX_STARS 255
#define WARP_NEAR      0.05f  // closer than that a star is respawned
#define WARP_FAR       2.0f   // respawn depth
#define WARP_SPEED_UNIT 0.105f  // depth units per second per speed unit
#define WARP_TAIL_UNIT  0.08f   // depth units of the tail per streak unit
#define WARP_HUE_SPREAD 20     // the stars are tinted around the base hue by that much
#define WARP_SAT_SPREAD 16     // and their saturation wanders that far around the set one

typedef struct
{
    float x;      // -1..1, across the field
    float y;      // -1..1, across the field
    float z;      // WARP_NEAR..WARP_FAR, distance from the viewer
    int8_t tint;  // hue offset, so the stars are not all of the same colour
    uint8_t sat;
    rgb_t color;  // full brightness colour, scaled down per point
} warp_star_t;

static warp_star_t stars[WARP_MAX_STARS];
static size_t stars_count;
static int64_t last_us;

// The colour is picked once per star, not per point: it depends only on the
// base hue, the tint and the saturation, so there is nothing to recompute
// every frame.
static void update_color(warp_star_t *star)
{
    star->color = hsv2rgb_rainbow(hsv_from_values(PARAM_VAL(warp, P_HUE) + star->tint, star->sat, 255));
}

static void respawn(warp_star_t *star, bool anywhere)
{
    star->x = (random8() - 127.5f) / 127.5f;
    star->y = (random8() - 127.5f) / 127.5f;
    star->z = anywhere ? WARP_NEAR + (WARP_FAR - WARP_NEAR) * random8() / 255.0f : WARP_FAR;
    star->tint = (int8_t) random8_to(2 * WARP_HUE_SPREAD + 1) - WARP_HUE_SPREAD;
    int sat = (int) PARAM_VAL(warp, P_SAT) + (int) random8_to(2 * WARP_SAT_SPREAD + 1) - WARP_SAT_SPREAD;
    star->sat = sat < 0 ? 0 : (sat > 255 ? 255 : (uint8_t) sat);
    update_color(star);
}

esp_err_t effect_warp_prepare(framebuffer_t *fb)
{
    stars_count = PARAM_VAL(warp, P_STARS);
    if (stars_count > WARP_MAX_STARS)
        stars_count = WARP_MAX_STARS;

    for (size_t i = 0; i < stars_count; i++)
        respawn(&stars[i], true);

    last_us = esp_timer_get_time();
    return ESP_OK;
}

static void draw_star(framebuffer_t *fb, const warp_star_t *star, float k, uint8_t value)
{
    if (!value)
        return;

    float u = (float) (fb->width - 1) / 2.0f + star->x * k / star->z;
    float v = (float) (fb->height - 1) / 2.0f + star->y * k / star->z;

    // A star is smaller than a pixel, and far away it moves by a fraction of a
    // pixel per frame: the subpixel helper spreads it over the four nearest
    // pixels, so the motion stays smooth. Negative coordinates would wrap its
    // fractional part around, hence the check.
    if (u < 0.0f || v < 0.0f)
        return;

    fb_set_pixelf_rgb(fb, u, v, rgb_scale_video(star->color, value));
}

esp_err_t effect_warp_run(framebuffer_t *fb)
{
    CHECK(fb_begin(fb));

    int64_t now = esp_timer_get_time();
    float dt = (now - last_us) / 1000000.0f;
    last_us = now;

    if (dt > 0.25f)
        dt = 0.25f;

    float speed = PARAM_VAL(warp, P_SPEED) * WARP_SPEED_UNIT;
    float dz = speed * dt;
    // the star field keeps the field of view of the smaller side, so the
    // streaks stay round on a non-square surface
    float k = (float) (fb->width < fb->height ? fb->width : fb->height) / 2.0f;
    size_t streak = PARAM_VAL(warp, P_STREAK);
    // the tail lies in the depth, not in the frame time: otherwise it would be
    // a fraction of a pixel long and the parameter would do nothing
    float tail = streak * WARP_TAIL_UNIT;
    size_t segments = streak * 3;

    CHECK(fb_clear(fb));

    for (size_t i = 0; i < stars_count; i++)
    {
        warp_star_t *star = &stars[i];

        // the tail hangs in the depth behind the star
        for (size_t s = 1; s <= segments; s++)
        {
            float frac = (float) s / (float) segments;
            float z = star->z + tail * frac;
            if (z > WARP_FAR)
                continue;

            float brightness = 1.0f - z / WARP_FAR;
            uint8_t value = (uint8_t) (brightness * brightness * 255.0f);
            // the tail fades out towards its far end
            value = scale8(value, (uint8_t) ((1.0f - frac) * 255.0f));

            warp_star_t tail_star = *star;
            tail_star.z = z;
            draw_star(fb, &tail_star, k, value);
        }

        float brightness = 1.0f - star->z / WARP_FAR;
        draw_star(fb, star, k, (uint8_t) (brightness * brightness * 255.0f));

        star->z -= dz;
        if (star->z <= WARP_NEAR)
            respawn(star, false);
    }

    return fb_end(fb);
}
