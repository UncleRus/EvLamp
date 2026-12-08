/**
 * Crazy Bees effect
 *
 * Author: Stepko
 */
#include "effects/crazybees.h"

#include <math.h>

#include <esp_timer.h>
#include <lib8tion.h>

#define MAX_BEES 10

// The bees moved one pixel per frame and the picture was tuned for 60 fps,
// so the movement and the fade are now derived from the elapsed time with that
// frame rate as the reference. Speed 10 means the old 60 pixels per second,
// which puts the original look exactly in the middle of the range.
#define REFERENCE_FPS 60
#define FADE_PER_FRAME 8
#define SPEED_UNIT 6

#define P_NUM_BEES 0
#define P_BEE_HUE  1
#define P_BEE_SAT  2
#define P_SPEED    3

EFFECT_PARAMS(crazybees, 4) = {
    DECL_PARAM_RANGE(P_NUM_BEES, "Number of bees", 1, MAX_BEES, 3),
    DECL_PARAM_RANGE(P_BEE_HUE, "Bee hue", 0, 255, 100),
    DECL_PARAM_RANGE(P_BEE_SAT, "Bee saturation", 0, 255, 0),
    DECL_PARAM_RANGE(P_SPEED, "Speed", 1, 20, 10),
};

typedef struct
{
    size_t x, y;
    size_t flower_x, flower_y;
    uint8_t flower_hue;
} bee_t;

static bee_t bees[MAX_BEES];

static rgb_t bee_color;

static int64_t last_us;
static float move_acc;

static void change_flower(framebuffer_t *fb, uint8_t bee)
{
    bees[bee].flower_x = random16_to(fb->width);
    bees[bee].flower_y = random16_to(fb->height);
    bees[bee].flower_hue = random8();
}

esp_err_t effect_crazybees_prepare(framebuffer_t *fb)
{
    for (uint8_t i = 0; i < PARAM_VAL(crazybees, P_NUM_BEES); i++)
    {
        // set bee
        bees[i].x = random16_to(fb->width);
        bees[i].y = random16_to(fb->height);
        // set flower
        change_flower(fb, i);
    }
    bee_color = hsv2rgb_rainbow(hsv_from_values(PARAM_VAL(crazybees, P_BEE_HUE), PARAM_VAL(crazybees, P_BEE_SAT), 255));
    last_us = esp_timer_get_time();
    move_acc = 0.0f;
    return ESP_OK;
}

esp_err_t effect_crazybees_run(framebuffer_t *fb)
{
    int64_t now = esp_timer_get_time();
    int64_t delta_us = now - last_us;
    last_us = now;
    if (delta_us < 0 || delta_us > 250000)
        delta_us = 250000;
    float dt = delta_us / 1000000.0f;

    move_acc += dt * PARAM_VAL(crazybees, P_SPEED) * SPEED_UNIT;
    int steps = (int) move_acc;
    move_acc -= steps;

    CHECK(fb_begin(fb));

    // fb_fade() multiplies the pixels every frame, so the per-frame step comes
    // from the wanted decay per second to keep the trail length independent of
    // the frame rate
    int fade = (int) lroundf(256.0f * (1.0f - powf(1.0f - FADE_PER_FRAME / 256.0f, REFERENCE_FPS * dt)));
    if (fade > 255)
        fade = 255;
    if (fade > 0)
        fb_fade(fb, (uint8_t) fade);

    for (uint8_t i = 0; i < PARAM_VAL(crazybees, P_NUM_BEES); i++)
    {
        // move bee
        for (int step = 0; step < steps; step++)
        {
            if (bees[i].x > bees[i].flower_x) bees[i].x--;
            if (bees[i].y > bees[i].flower_y) bees[i].y--;
            if (bees[i].x < bees[i].flower_x) bees[i].x++;
            if (bees[i].y < bees[i].flower_y) bees[i].y++;

            // bingo, change flower
            if (bees[i].x == bees[i].flower_x && bees[i].y == bees[i].flower_y)
            {
                change_flower(fb, i);
                break;
            }
        }

        // draw bee
        fb_set_pixel_rgb(fb, bees[i].x, bees[i].y, bee_color);

        // draw flower
        hsv_t c = { .h = bees[i].flower_hue, .s = 255, .v = 255 };
        fb_set_pixel_hsv(fb, bees[i].flower_x - 1, bees[i].flower_y, c);
        fb_set_pixel_hsv(fb, bees[i].flower_x, bees[i].flower_y - 1, c);
        fb_set_pixel_hsv(fb, bees[i].flower_x + 1, bees[i].flower_y, c);
        fb_set_pixel_hsv(fb, bees[i].flower_x, bees[i].flower_y + 1, c);
    }
    fb_blur2d(fb, 16);

    return fb_end(fb);
}
