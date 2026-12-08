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

// The bar never keeps a constant pace: the pace itself wanders, so the bar
// drifts faster or slower, sometimes stalls for a moment and then goes again
#define ROLL_ACCEL   3.0f   // how fast the pace reaches a new value, 1/s
#define ROLL_MIN_MS  600    // how long a pace value lives, ms
#define ROLL_MAX_MS  3000

static rgb_t palette[256];
static int64_t start_us;
static int64_t last_us;
static float roll_pos;
static int8_t roll_dir;
static float roll_pace;
static float roll_target;
static int64_t next_pace_us;

static float pick_pace(void)
{
    // squared random to spend most of the time in the slow half, with pauses
    // down to almost a standstill and short bursts up to the full speed
    float r = random8() / 255.0f;
    return r * r * 2.4f;
}

esp_err_t effect_tvstatic_prepare(framebuffer_t *fb)
{
    // the snow itself is grey with a slight tint, so a lookup table spares the
    // per-pixel HSV conversion
    for (size_t i = 0; i < 256; i++)
        palette[i] = hsv2rgb_rainbow(hsv_from_values(PARAM_VAL(tvstatic, P_TINT), PARAM_VAL(tvstatic, P_SAT), i));
    start_us = esp_timer_get_time();
    last_us = start_us;
    roll_pos = 0.0f;
    roll_dir = 1;
    roll_pace = 1.0f;
    roll_target = 1.0f;
    next_pace_us = start_us;
    return ESP_OK;
}

esp_err_t effect_tvstatic_run(framebuffer_t *fb)
{
    CHECK(fb_begin(fb));

    int64_t now = esp_timer_get_time();
    float dt = (now - last_us) / 1000000.0f;
    last_us = now;

    if (dt > 0.25f)
        dt = 0.25f;

    uint8_t noise = PARAM_VAL(tvstatic, P_NOISE);

    if (now >= next_pace_us)
    {
        roll_target = pick_pace();
        // now and then the bar gives up and crawls back the other way
        if (!random8_to(5))
            roll_dir = -roll_dir;
        next_pace_us = now + (int64_t)(ROLL_MIN_MS + random16_to(ROLL_MAX_MS - ROLL_MIN_MS)) * 1000;
    }

    // the pace eases towards the picked value instead of jumping to it
    roll_pace += (roll_target - roll_pace) * (dt * ROLL_ACCEL > 1.0f ? 1.0f : dt * ROLL_ACCEL);
    roll_pos += (float) roll_dir * roll_pace * PARAM_VAL(tvstatic, P_SPEED) * 2.0f * dt;

    // the hum bar rolls along the screen and wraps around
    float span = fb->height + 4.0f;
    float pos = fmodf(roll_pos, span);
    if (pos < 0.0f)
        pos += span;
    float roll = pos - 2.0f;
    // now and then the sync drops out for a whole line
    size_t drop_row = fb->height;
    if (!random8_to(8))
        drop_row = random16_to(fb->height);

    for (size_t y = 0; y < fb->height; y++)
    {
        // The bar keeps its full brightness for a row around the centre and
        // fades out within the neighbouring ones: the edges fall between rows,
        // so the bar glides instead of hopping row by row at low speeds.
        float d = (float) y - roll;
        float bright = 1.0f - (fabsf(d) - 1.0f) / 1.0f;
        // the dark zone always trails the bar, whichever way it goes
        float shade = 1.0f - (fabsf(d + 3.0f * roll_dir) - 1.0f) / 1.0f;
        if (bright < 0.0f)
            bright = 0.0f;
        if (shade < 0.0f)
            shade = 0.0f;
        if (bright > 1.0f)
            bright = 1.0f;
        if (shade > 1.0f)
            shade = 1.0f;
        uint8_t add = (uint8_t)(bright * 96.0f);
        uint8_t sub = (uint8_t)(shade * 32.0f);

        for (size_t x = 0; x < fb->width; x++)
        {
            uint8_t v = scale8_video(random8(), noise);
            v = qadd8(v, add);
            v = qsub8(v, sub);
            if (y == drop_row)
                v = qsub8(v, 160);
            fb_set_pixel_rgb(fb, x, y, palette[v]);
        }
    }

    return fb_end(fb);
}
