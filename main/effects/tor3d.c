/**
 * Tor 3D effect
 *
 * A dots-based Möbius torus rotating in three axes with perspective
 * projection.
 *
 * Original sketch: "Tor-3D dots-based, 2 sides, twist=1. Mobius realisation"
 * Author: coor@mail.ru (20.04.26)
 * Source: https://editor.soulmatelights.com/gallery/3611-tor-3d
 */
#include "effects/tor3d.h"
#include <color.h>
#include <lib8tion.h>
#include <math.h>

#define TOR_DOTS        72                  // 36 segments * 2 sides
#define TOR_SEGMENTS    36
#define TOR_SIDES       2

#define TOR_RADIUS      3.5f
#define TOR_THICKNESS   1.5f
#define TOR_PERSPECTIVE 60.0f

#define TOR_SCALE_MIN   1.5f
#define TOR_SCALE_MAX   2.5f
#define TOR_SCALE_STEP  0.01f

// The original sketch was tuned for 60 frames per second
#define TOR_NOMINAL_FPS 6

#define P_HUE   0
#define P_SPEED 1
#define P_TWIST 2
#define P_MODE  3

#define MODE_GRADIENT 0
#define MODE_SPARKLES 1

static const char *const tor3d_modes[] = { "Gradient", "Sparkles" };

EFFECT_PARAMS(tor3d, 4) = {
    DECL_PARAM_RANGE(P_HUE, "Hue", 0, 255, 160),
    DECL_PARAM_RANGE(P_SPEED, "Speed", 1, 20, 6),
    DECL_PARAM_RANGE(P_TWIST, "Twist", 0, 24, 8),
    DECL_PARAM_ENUM(P_MODE, "Mode", MODE_GRADIENT, tor3d_modes),
};

// Torus vertices in 3D space
static float vectors[TOR_DOTS][3];
static float scale3d;
static float scale_dir;
static int delta_x, delta_y, delta_z;
static int iter;
static uint8_t hue_offset;

static float speed_factor(void)
{
    return (float) PARAM_VAL(tor3d, P_SPEED) / TOR_NOMINAL_FPS;
}

static void init_points(void)
{
    const float pi2 = 2.0f * (float) M_PI;
    const float twist = (float) PARAM_VAL(tor3d, P_TWIST) / 8.0f;

    size_t idx = 0;
    for (size_t i = 0; i < TOR_SEGMENTS; i++)
    {
        float a = (float) i / TOR_SEGMENTS * pi2;
        float tw = a * twist;
        for (size_t j = 0; j < TOR_SIDES; j++)
        {
            float b = (float) j / TOR_SIDES * pi2 + tw;
            float cr = TOR_THICKNESS * cosf(b);
            float sr = TOR_THICKNESS * sinf(b);

            vectors[idx][0] = (TOR_RADIUS + cr) * cosf(a);
            vectors[idx][1] = sr;
            vectors[idx][2] = (TOR_RADIUS + cr) * sinf(a);
            idx++;
        }
    }
}

static void rotate_axis(size_t a, size_t b, float angle)
{
    float rad = angle * (float) M_PI / 180.0f;
    float cosa = cosf(rad);
    float sina = sinf(rad);

    for (size_t i = 0; i < TOR_DOTS; i++)
    {
        float va = vectors[i][a];
        float vb = vectors[i][b];
        vectors[i][a] = va * cosa - vb * sina;
        vectors[i][b] = va * sina + vb * cosa;
    }
}

static void scale_and_rotate(void)
{
    float speed = speed_factor();

    if (iter <= 0)
    {
        delta_x = (int) random8_to(6) - 4;
        delta_y = (int) random8_to(6) - 4;
        delta_z = (int) random8_to(6) - 4;
        if (abs(delta_x) < 2)
            delta_x = 2;
        if (abs(delta_y) < 2)
            delta_y = 2;
        if (abs(delta_z) < 2)
            delta_z = 2;
        iter = (int) random8_to(250) + 5;
    }

    scale3d += scale_dir * speed;
    if (scale3d >= TOR_SCALE_MAX)
    {
        scale3d = TOR_SCALE_MAX;
        scale_dir = -TOR_SCALE_STEP;
    }
    else if (scale3d <= TOR_SCALE_MIN)
    {
        scale3d = TOR_SCALE_MIN;
        scale_dir = TOR_SCALE_STEP;
    }

    rotate_axis(1, 2, (float) delta_x * speed);
    rotate_axis(0, 2, (float) delta_y * speed);
    rotate_axis(0, 1, (float) delta_z * speed);

    iter--;
}

static void project(const float *v, framebuffer_t *fb, int16_t *x, int16_t *y)
{
    // The original sketch was drawn for a 16x16 matrix, keep the same
    // proportions on bigger surfaces
    float unit = (float) (fb->width < fb->height ? fb->width : fb->height) / 16.0f;

    float sx = v[0] * scale3d * unit;
    float sy = v[1] * scale3d * unit;
    float sz = v[2] * scale3d * unit;

    *x = (int16_t) ((sx + (float) fb->width / 2.0f) + sz * (sx / TOR_PERSPECTIVE));
    *y = (int16_t) ((sy + (float) fb->height / 2.0f) + sz * (sy / TOR_PERSPECTIVE));
}

/// Draw a dot only if it is brighter than what is already there
static void put_max(framebuffer_t *fb, int16_t x, int16_t y, rgb_t color)
{
    if (x < 0 || y < 0 || (size_t) x >= fb->width || (size_t) y >= fb->height)
        return;

    rgb_t existing;
    if (fb_get_pixel_rgb(fb, (size_t) x, (size_t) y, &existing) != ESP_OK)
        return;

    if (rgb_is_zero(existing) || color.r + color.g + color.b > existing.r + existing.g + existing.b)
        fb_set_pixel_rgb(fb, (size_t) x, (size_t) y, color);
}

/// Blend a color into a neighbour pixel, used for the glow around the dots
static void blend_neighbour(framebuffer_t *fb, int16_t x, int16_t y, rgb_t color, fract8 amount)
{
    if (x < 0 || y < 0 || (size_t) x >= fb->width || (size_t) y >= fb->height)
        return;

    rgb_t existing;
    if (fb_get_pixel_rgb(fb, (size_t) x, (size_t) y, &existing) != ESP_OK)
        return;

    fb_set_pixel_rgb(fb, (size_t) x, (size_t) y, rgb_blend(existing, color, amount));
}

static void draw_gradient(framebuffer_t *fb)
{
    uint8_t hue = PARAM_VAL(tor3d, P_HUE);
    rgb_t far_color = hsv2rgb_rainbow(hsv_from_values(hue, 255, 255));
    rgb_t near_color = hsv2rgb_rainbow(hsv_from_values(hue + 43, 90, 255));

    for (size_t i = 0; i < TOR_DOTS; i++)
    {
        int16_t x, y;
        project(vectors[i], fb, &x, &y);
        if (x < 0 || y < 0 || (size_t) x >= fb->width || (size_t) y >= fb->height)
            continue;

        float t = (vectors[i][2] + 8.0f) / 10.0f;
        if (t < 0.0f)
            t = 0.0f;
        else if (t > 1.0f)
            t = 1.0f;

        put_max(fb, x, y, rgb_blend(far_color, near_color, (fract8) (t * 255.0f)));
    }
}

static void draw_sparkles(framebuffer_t *fb)
{
    hue_offset += 5;

    for (size_t i = 0; i < TOR_DOTS; i++)
    {
        int16_t x, y;
        project(vectors[i], fb, &x, &y);
        if (x < 0 || y < 0 || (size_t) x >= fb->width || (size_t) y >= fb->height)
            continue;

        uint8_t hue = (uint8_t) (x * 5 + y * 5 + hue_offset);
        rgb_t halo = hsv2rgb_rainbow(hsv_from_values(hue, 230, 200));

        if (vectors[i][2] > -10.0f)
        {
            if (random8_to(100) < 20)
                put_max(fb, x, y, rgb_from_values(255, 255, 255));
            else
                put_max(fb, x, y, hsv2rgb_rainbow(hsv_from_values(hue, 255, 255)));

            blend_neighbour(fb, x - 1, y, halo, 200);
            blend_neighbour(fb, x + 1, y, halo, 200);
            blend_neighbour(fb, x, y - 1, halo, 200);
            blend_neighbour(fb, x, y + 1, halo, 200);
        }
        else
            blend_neighbour(fb, x, y, hsv2rgb_rainbow(hsv_from_values(hue, 200, 100)), 200);
    }
}

esp_err_t effect_tor3d_prepare(framebuffer_t *fb)
{
    (void) fb;

    init_points();

    scale3d = (TOR_SCALE_MIN + TOR_SCALE_MAX) / 2.0f;
    scale_dir = TOR_SCALE_STEP;
    iter = 0;
    hue_offset = 0;

    return ESP_OK;
}

esp_err_t effect_tor3d_run(framebuffer_t *fb)
{
    CHECK(fb_begin(fb));

    scale_and_rotate();

    CHECK(fb_clear(fb));
    if (PARAM_VAL(tor3d, P_MODE) == MODE_SPARKLES)
        draw_sparkles(fb);
    else
        draw_gradient(fb);

    return fb_end(fb);
}
