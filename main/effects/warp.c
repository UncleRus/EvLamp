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

#define P_SPEED   0
#define P_STARS   1
#define P_HUE     2
#define P_STREAK  3

EFFECT_PARAMS(warp, 4) = {
    DECL_PARAM_RANGE(P_SPEED, "Speed", 1, 20, 8),
    DECL_PARAM_RANGE(P_STARS, "Stars", 4, 48, 20),
    DECL_PARAM_RANGE(P_HUE, "Hue", 0, 255, 160),
    DECL_PARAM_RANGE(P_STREAK, "Streak", 1, 8, 3),
};

#define WARP_MAX_STARS 48
#define WARP_NEAR      0.05f  // closer than that a star is respawned
#define WARP_FAR       2.0f   // respawn depth
#define WARP_FULL_SPEED (1.2f) // depth units per second at the maximum speed

typedef struct
{
    float x; // -1..1, across the field
    float y; // -1..1, across the field
    float z; // WARP_NEAR..WARP_FAR, distance from the viewer
} warp_star_t;

static warp_star_t stars[WARP_MAX_STARS];
static size_t stars_count;
static rgb_t palette[256];
static int64_t last_us;

static void respawn(warp_star_t *star, bool anywhere)
{
    star->x = (random8() - 127.5f) / 127.5f;
    star->y = (random8() - 127.5f) / 127.5f;
    star->z = anywhere ? WARP_NEAR + (WARP_FAR - WARP_NEAR) * random8() / 255.0f : WARP_FAR;
}

esp_err_t effect_warp_prepare(framebuffer_t *fb)
{
    for (size_t i = 0; i < 256; i++)
        palette[i] = hsv2rgb_rainbow(hsv_from_values(PARAM_VAL(warp, P_HUE), 96, i));

    stars_count = PARAM_VAL(warp, P_STARS);
    if (stars_count > WARP_MAX_STARS)
        stars_count = WARP_MAX_STARS;

    for (size_t i = 0; i < stars_count; i++)
        respawn(&stars[i], true);

    last_us = esp_timer_get_time();
    return ESP_OK;
}

static void add_pixel(framebuffer_t *fb, int x, int y, uint8_t value)
{
    if (!value || x < 0 || y < 0 || x >= (int) fb->width || y >= (int) fb->height)
        return;

    rgb_t pixel;
    if (fb_get_pixel_rgb(fb, (size_t) x, (size_t) y, &pixel) == ESP_OK)
        fb_set_pixel_rgb(fb, (size_t) x, (size_t) y, rgb_add_rgb(pixel, palette[value]));
}

static void draw_star(framebuffer_t *fb, const warp_star_t *star, float k, uint8_t value)
{
    if (!value)
        return;

    float u = (float) (fb->width - 1) / 2.0f + star->x * k / star->z;
    float v = (float) (fb->height - 1) / 2.0f + star->y * k / star->z;

    // A star is smaller than a pixel, and far away it moves by a fraction of a
    // pixel per frame: spreading it over the four nearest pixels keeps the
    // motion smooth instead of letting it hop from pixel to pixel.
    int x = (int) floorf(u);
    int y = (int) floorf(v);
    float fx = u - (float) x;
    float fy = v - (float) y;

    add_pixel(fb, x, y, scale8(value, (uint8_t) ((1.0f - fx) * (1.0f - fy) * 255.0f)));
    add_pixel(fb, x + 1, y, scale8(value, (uint8_t) (fx * (1.0f - fy) * 255.0f)));
    add_pixel(fb, x, y + 1, scale8(value, (uint8_t) ((1.0f - fx) * fy * 255.0f)));
    add_pixel(fb, x + 1, y + 1, scale8(value, (uint8_t) (fx * fy * 255.0f)));
}

esp_err_t effect_warp_run(framebuffer_t *fb)
{
    CHECK(fb_begin(fb));

    int64_t now = esp_timer_get_time();
    float dt = (now - last_us) / 1000000.0f;
    last_us = now;

    if (dt > 0.25f)
        dt = 0.25f;

    float speed = PARAM_VAL(warp, P_SPEED) * WARP_FULL_SPEED / 20.0f;
    float dz = speed * dt;
    // the star field keeps the field of view of the smaller side, so the
    // streaks stay round on a non-square surface
    float k = (float) (fb->width < fb->height ? fb->width : fb->height) / 2.0f;
    size_t streak = PARAM_VAL(warp, P_STREAK);

    CHECK(fb_clear(fb));

    for (size_t i = 0; i < stars_count; i++)
    {
        warp_star_t *star = &stars[i];

        // the tail hangs in the depth behind the star
        for (size_t s = streak; s > 0; s--)
        {
            float z = star->z + dz * (float) s;
            if (z > WARP_FAR)
                continue;

            float brightness = 1.0f - z / WARP_FAR;
            uint8_t value = (uint8_t) (brightness * brightness * 255.0f);
            // the tail fades out towards its far end
            value = scale8(value, 255 - (s - 1) * 255 / streak);

            warp_star_t tail = *star;
            tail.z = z;
            draw_star(fb, &tail, k, value);
        }

        float brightness = 1.0f - star->z / WARP_FAR;
        draw_star(fb, star, k, (uint8_t) (brightness * brightness * 255.0f));

        star->z -= dz;
        if (star->z <= WARP_NEAR)
            respawn(star, false);
    }

    return fb_end(fb);
}
