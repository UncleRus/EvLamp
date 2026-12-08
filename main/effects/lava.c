/**
 * Perlin noise effect
 *
 * Author: Chuck Sommerville
 */
#include "effects/lava.h"

#include <noise.h>
#include <lib8tion.h>
#include "palettes.h"

#define MODE_RAINBOW 0
#define MODE_PALETTE 1

#define P_SCALE 0
#define P_SPEED 1
#define P_MODE 2
#define P_PALETTE 3

// inoise16 uses 65536 units per lattice cell, inoise8 uses 256
#define NOISE_SHIFT 8

// Speed is a nonlinear scale: the step per frame grows by 21% with every point
// of the parameter, so neighbouring values really look different (5 -> 1.08,
// 10 -> 2.80, 20 -> 19.0 of the old linear units) while the low half of the
// slider stays in the slow, calm range.
#define SPEED_MIN_STEP 128
#define SPEED_GROWTH 310

static const char *const lava_modes[] = { "Rainbow", "Palette" };

EFFECT_PARAMS(lava, 4) = {
    DECL_PARAM_RANGE(P_SCALE, "Scale", 5, 100, 40),
    DECL_PARAM_RANGE(P_SPEED, "Speed", 0, 20, 7),
    DECL_PARAM_ENUM(P_MODE, "Mode", MODE_PALETTE, lava_modes),
    DECL_PARAM_ENUM(P_PALETTE, "Palette", PALETTE_LAVA_CLASSIC, palette_names),
};

static uint32_t z_pos;
static uint8_t hue;

// The palette position is interpolated with the full 16-bit resolution of the
// noise. With an 8-bit index the picture froze for a few frames and then jumped
// by several colour steps, which looks jerky at a low speed.
static rgb_t palette_color(const rgb_t *palette, uint8_t size, uint16_t noise)
{
    uint32_t pos = (uint32_t) noise * size;
    uint16_t entry = pos >> 16;
    uint8_t frac = (pos >> 8) & 0xFF;

    const rgb_t *from = &palette[entry];
    const rgb_t *to = &palette[(entry + 1) % size];

    return (rgb_t){
        .red = lerp8by8(from->red, to->red, frac),
        .green = lerp8by8(from->green, to->green, frac),
        .blue = lerp8by8(from->blue, to->blue, frac),
    };
}

// Step of the noise position for one point of the Speed parameter, in the same
// 1/256 units as the old integer step: 1 -> 0.50, 5 -> 1.08, 10 -> 2.80,
// 20 -> 19.0.
static uint32_t speed_step(uint8_t speed)
{
    uint32_t step = SPEED_MIN_STEP;

    for (uint8_t i = 1; i < speed; i++)
        step = (step * SPEED_GROWTH + 128) >> 8;

    return step;
}

esp_err_t effect_lava_run(framebuffer_t *fb)
{
    CHECK(fb_begin(fb));

    uint8_t mode = PARAM_VAL(lava, P_MODE);
    uint8_t palette_index = PARAM_VAL(lava, P_PALETTE);
    uint32_t scale = (uint32_t) PARAM_VAL(lava, P_SCALE) << NOISE_SHIFT;
    uint8_t speed = PARAM_VAL(lava, P_SPEED);

    z_pos += speed ? speed_step(speed) : 0;
    hue++;

    const rgb_t *palette = palettes[palette_index].palette;
    uint8_t palette_size = palettes[palette_index].size;

    for (int x = 0; x < fb->width; x++)
        for (int y = 0; y < fb->height; y++)
        {
            uint16_t noise = inoise16_3d((uint32_t) x * scale, (uint32_t) y * scale, z_pos);

            if (mode == MODE_RAINBOW)
                fb_set_pixel_hsv(fb, x, y, hsv_from_values(hue + (noise >> 8), 255, 255));
            else
                fb_set_pixel_rgb(fb, x, y, palette_color(palette, palette_size, noise));
        }

    return fb_end(fb);
}
