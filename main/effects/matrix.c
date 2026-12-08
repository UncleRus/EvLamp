/**
 * Matrix rain effect
 *
 * Columns of falling drops with a fading tail, like the rain of digits from
 * the movies. Every drop gets its own start time, speed and tail length, so
 * the picture never repeats itself.
 */
#include "effects/matrix.h"

#include <math.h>

#include <lib8tion.h>
#include <esp_timer.h>

#define P_HUE     0
#define P_SPEED   1
#define P_DENSITY 2
#define P_TRAIL   3

// Longer gaps (after a pause or a slow frame) must not turn into a jump
#define MAX_FRAME_US 100000

// The tail ends where the drop brightness drops to this fraction of the head
#define TAIL_LEVEL 0.05f

// Spread of the per drop speed and tail length, in percents of the setting
#define SPEED_SPREAD_MIN 50
#define SPEED_SPREAD_MAX 170
#define TRAIL_SPREAD_MIN 40
#define TRAIL_SPREAD_MAX 180

EFFECT_PARAMS(matrix, 4) = {
    DECL_PARAM_RANGE(P_HUE, "Hue", 0, 255, 96),
    DECL_PARAM_RANGE(P_SPEED, "Speed", 1, 20, 10),
    DECL_PARAM_RANGE(P_DENSITY, "Density", 1, 255, 128),
    DECL_PARAM_RANGE(P_TRAIL, "Trail", 10, 100, 50),
};

typedef struct
{
    float pos;      // head position in rows, counted from the bottom edge
    float speed;    // rows per second
    float trail;    // tail length in rows
    float wait;     // seconds left before the drop appears
    bool active;
} matrix_drop_t;

static matrix_drop_t *columns;
static size_t columns_count;
static int64_t last_us;
static rgb_t head_color;

// Rows per second for the Speed setting. The movie rain is about a second per
// screen height, which is Speed 10, so leave room to make it both slower and
// faster than that.
static float matrix_speed(void)
{
    return PARAM_VAL(matrix, P_SPEED) * 1.8f;
}

// A column stays idle for a while after the previous drop has left the screen.
// Density 255 spawns the next drop almost at once, Density 1 waits for seconds,
// and the middle of the range gives the busy screen of the movie.
static float matrix_spawn_delay(void)
{
    float sparse = (255 - PARAM_VAL(matrix, P_DENSITY)) / 255.0f;
    float base = 0.05f + 6.0f * powf(sparse, 4.0f);

    return base * (0.5f + random8() / 255.0f);
}

static float matrix_spread(uint8_t min, uint8_t max)
{
    return (min + random8() * (max - min) / 255.0f) / 100.0f;
}

// The framebuffer fades exponentially, so pick the fade factor that brings the
// head down to TAIL_LEVEL exactly at the end of the tail
static int matrix_fade_factor(float speed, float trail, float dt)
{
    if (speed <= 0.0f || trail < 1.0f || dt <= 0.0f)
        return 0;

    int fade = (int) (255.0f * (1.0f - powf(TAIL_LEVEL, speed * dt / trail)) + 0.5f);

    return fade > 0 ? (fade > 255 ? 255 : fade) : 1;
}

// Every column fades at its own rate, so the tail length differs between drops
static void matrix_fade_column(framebuffer_t *fb, size_t x, int fade)
{
    if (fade == 0)
        return;

    rgb_t *pixel = &fb->data[x];
    for (size_t y = 0; y < fb->height; y++, pixel += fb->width)
    {
        if ((pixel->r | pixel->g | pixel->b) == 0)
            continue;
        *pixel = rgb_fade(*pixel, fade);
    }
}

esp_err_t effect_matrix_prepare(framebuffer_t *fb)
{
    if (columns && columns_count != fb->width)
    {
        free(columns);
        columns = NULL;
    }

    if (!columns)
    {
        columns = calloc(fb->width, sizeof(matrix_drop_t));
        if (!columns)
        {
            columns_count = 0;
            ESP_LOGE(TAG, "Could not allocate %u drops", (unsigned) fb->width);
            return ESP_ERR_NO_MEM;
        }
        columns_count = fb->width;
    }

    // Pale head, the tail gets its color from the faded head pixels
    head_color = hsv2rgb_rainbow(hsv_from_values(PARAM_VAL(matrix, P_HUE), 140, 255));
    last_us = esp_timer_get_time();

    // Spread the first drops in time, otherwise the whole screen starts at once
    for (size_t x = 0; x < columns_count; x++)
    {
        columns[x].active = false;
        columns[x].pos = 0.0f;
        columns[x].speed = 0.0f;
        columns[x].trail = 0.0f;
        columns[x].wait = 6.0f * random8() / 255.0f;
    }

    return ESP_OK;
}

esp_err_t effect_matrix_run(framebuffer_t *fb)
{
    if (!columns || columns_count != fb->width)
        CHECK(effect_matrix_prepare(fb));

    int64_t now_us = esp_timer_get_time();
    int64_t delta_us = now_us - last_us;
    last_us = now_us;
    if (delta_us < 0 || delta_us > MAX_FRAME_US)
        delta_us = 0;
    float dt = delta_us / 1000000.0f;

    float speed = matrix_speed();
    float trail = fb->height * PARAM_VAL(matrix, P_TRAIL) / 100.0f;
    if (trail < 1.0f)
        trail = 1.0f;

    CHECK(fb_begin(fb));

    for (size_t x = 0; x < columns_count; x++)
    {
        matrix_drop_t *drop = &columns[x];

        // fade the tail left by the previous drop, then move the current one
        matrix_fade_column(fb, x, matrix_fade_factor(drop->speed, drop->trail, dt));

        if (!drop->active)
        {
            drop->wait -= dt;
            if (drop->wait > 0)
                continue;

            drop->active = true;
            drop->pos = fb->height + random8_to(4);
            drop->speed = speed * matrix_spread(SPEED_SPREAD_MIN, SPEED_SPREAD_MAX);
            drop->trail = trail * matrix_spread(TRAIL_SPREAD_MIN, TRAIL_SPREAD_MAX);
        }

        drop->pos -= drop->speed * dt;
        int row = (int) drop->pos;

        if (row >= 0 && row < (int) fb->height)
            fb_set_pixel_rgb(fb, x, row, head_color);

        if (drop->pos < -1.0f)
        {
            drop->active = false;
            drop->wait = matrix_spawn_delay();
        }
    }

    return fb_end(fb);
}
