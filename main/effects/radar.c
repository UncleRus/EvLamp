/**
 * Radar effect
 *
 * Every frame the previous picture is faded by fb_fade(), the bright sweep line
 * is drawn at its new angle, and a contact the beam has just crossed is left as
 * a soft dot of the beam brightness that fades out on its own.
 *
 * The Trail parameter is the length of the wedge in degrees: the beam covers
 * that much angle during the fade, so the trail stays the same wedge at any
 * speed and any frame rate.
 */
#include "effects/radar.h"

#include <math.h>

#include <esp_timer.h>
#include <lib8tion.h>

#define P_SPEED   0
#define P_HUE     1
#define P_TRAIL   2
#define P_TARGETS 3

EFFECT_PARAMS(radar, 4) = {
    DECL_PARAM_RANGE(P_SPEED, "Speed", 1, 20, 10),
    DECL_PARAM_RANGE(P_HUE, "Hue", 0, 255, 96),
    DECL_PARAM_RANGE(P_TRAIL, "Trail, degrees", 0, 90, 10),
    DECL_PARAM_RANGE(P_TARGETS, "Targets", 0, 8, 4),
};

#define TWO_PI 6.2831853f

// A full turn takes about 7 seconds at speed 1 and a third of a second at 20
#define RADAR_SWEEP_RATE 0.15f

// Trail is the length of the tail in degrees of the dial, not a time: the beam
// covers that much angle, whatever the speed, so doubling the value doubles the
// wedge on the screen. The fade is exponential, and the tail ends where the
// picture is down to RADAR_TRAIL_CUTOFF of the beam brightness.
#define RADAR_TRAIL_CUTOFF 0.05f

// The dot left by the beam fades out with that time constant, seconds
#define RADAR_TARGET_TAU 0.5f

// A dot is drawn a bit wider than one pixel, so it stays a round blob while it
// shrinks and dims instead of stepping from pixel to pixel
#define RADAR_TARGET_RADIUS_MAX 1.8f

// Below that brightness the dot is no longer drawn: it has already faded away
#define RADAR_TARGET_VISIBLE_MIN 12



// Targets sit in a ring around the middle of the surface: close to the centre
// the trail covers every direction at once, and a dot there would drown in it
#define RADAR_TARGET_RIM_MIN 0.40f
#define RADAR_TARGET_RIM_MAX 0.90f

typedef struct
{
    float x, y;    // position in pixels
    float angle;   // azimuth, 0..TWO_PI
    float age;     // seconds since the beam hit it, negative while it is dark
    bool placed;   // the target has a spot on the surface
} radar_target_t;

static radar_target_t targets[8];
static float sweep_angle;   // monotonic, grows without wrapping
static int64_t last_us;

static void place_target(radar_target_t *t, framebuffer_t *fb)
{
    // a point in the ring, uniformly by area
    float size = (fb->width < fb->height ? fb->width : fb->height) / 2.0f;
    float k = sqrtf((float) random16() / 65535.0f);
    float r = size * (RADAR_TARGET_RIM_MIN
        + (RADAR_TARGET_RIM_MAX - RADAR_TARGET_RIM_MIN) * k);
    float a = (float) random16() / 65535.0f * TWO_PI;
    t->x = fb->width / 2.0f + r * cosf(a);
    t->y = fb->height / 2.0f + r * sinf(a);
    t->angle = a;
    t->age = -1.0f;
    t->placed = true;
}

// The target is drawn with the framebuffer's subpixel write, so it is a smooth
// round dot of the same shape at any surface size and any brightness
static void draw_target(framebuffer_t *fb, float x, float y, uint8_t hue, uint8_t v)
{
    float radius = RADAR_TARGET_RADIUS_MAX * (0.35f + 0.65f * (float) v / 255.0f);

    for (float dy = -radius; dy <= radius; dy += 0.5f)
    {
        for (float dx = -radius; dx <= radius; dx += 0.5f)
        {
            float d2 = (dx * dx + dy * dy) / (radius * radius);
            if (d2 >= 1.0f)
                continue;

            // a soft edge: the middle of the dot is full, the rim fades out
            float w = 1.0f - d2;
            float k = w * w * (float) v / 255.0f;
            fb_set_pixelf_hsv(fb, x + dx, y + dy,
                hsv_from_values(hue, 255, (uint8_t) (255.0f * k)));
        }
    }
}

esp_err_t effect_radar_prepare(framebuffer_t *fb)
{
    (void) fb;

    sweep_angle = 0.0f;
    last_us = esp_timer_get_time();
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++)
        targets[i].placed = false;

    return ESP_OK;
}

esp_err_t effect_radar_run(framebuffer_t *fb)
{
    CHECK(fb_begin(fb));

    int64_t now = esp_timer_get_time();
    float dt = (now - last_us) / 1000000.0f;
    last_us = now;

    if (dt > 0.25f)
        dt = 0.25f;

    uint8_t hue = PARAM_VAL(radar, P_HUE);
    size_t target_count = PARAM_VAL(radar, P_TARGETS);
    float speed = (float) PARAM_VAL(radar, P_SPEED);

    // the sweep advances by delta radians this frame; an angle inside that arc
    // has just been crossed by the beam
    float prev = sweep_angle;
    float delta = dt * speed * RADAR_SWEEP_RATE;
    sweep_angle += delta;
    // the beam only needs the position inside the turn
    float prev_turn = prev - TWO_PI * floorf(prev / TWO_PI);

    float cx = fb->width / 2.0f;
    float cy = fb->height / 2.0f;

    // the previous picture is faded by fb_fade(): the tail is as long as the
    // beam travels during the fade, so the Trail parameter in degrees is turned
    // into a fade time constant for the current speed and frame rate
    int fade = 255;
    float trail_deg = (float) PARAM_VAL(radar, P_TRAIL);
    if (trail_deg > 0.5f)
    {
        float tau = trail_deg * (TWO_PI / 360.0f)
            / (-logf(RADAR_TRAIL_CUTOFF)) / (speed * RADAR_SWEEP_RATE);
        fade = (int) lroundf(255.0f * (1.0f - expf(-dt / tau)));
        if (fade < 1)
            fade = 1;
        if (fade > 255)
            fade = 255;
    }
    CHECK(fb_fade(fb, (uint8_t) fade));

    // the beam itself: a straight line from the centre to the rim, drawn with
    // subpixel precision so it is equally thick on any surface size
    float radius = (fb->width > fb->height ? fb->width : fb->height) * 0.62f;
    float ex = cosf(prev_turn + delta);
    float ey = sinf(prev_turn + delta);
    for (float r = 0.0f; r < radius; r += 0.35f)
        fb_set_pixelf_hsv(fb, cx + ex * r, cy + ey * r, hsv_from_values(hue, 255, 255));

    // a target the beam has just crossed lights up at the beam brightness and
    // then fades out with its own time constant
    for (size_t i = 0; i < target_count; i++)
    {
        radar_target_t *t = &targets[i];
        if (!t->placed)
            place_target(t, fb);

        // a target that has already been lit stays dark until its dot burns
        // out, otherwise a fast sweep would relight it again and again and it
        // would hang in one spot forever
        if (t->age < 0.0f)
        {
            float d = t->angle - prev_turn;
            if (d < 0.0f)
                d += TWO_PI;
            if (d < delta)
                t->age = 0.0f;
        }

        if (t->age < 0.0f)
            continue;

        uint8_t v = (uint8_t) (255.0f * expf(-t->age / RADAR_TARGET_TAU));
        if (v >= RADAR_TARGET_VISIBLE_MIN)
            draw_target(fb, t->x, t->y, hue, v);

        t->age += dt;
        if (t->age <= 5.0f * RADAR_TARGET_TAU)
            continue;

        // the burnt out contact moves to a new spot
        place_target(t, fb);
    }

    for (size_t i = target_count; i < sizeof(targets) / sizeof(targets[0]); i++)
        targets[i].placed = false;

    return fb_end(fb);
}
