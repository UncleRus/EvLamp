#include "effects/gif.h"
#include <nsgif.h>
#include <esp_random.h>

#define EMBED_GIF(name) \
    extern const uint8_t embed_##name##_start[] asm("_binary_"#name"_gif_start"); \
    extern const uint8_t embed_##name##_end[] asm("_binary_"#name"_gif_end")

#define USE_EMBED_GIF(name) { .start = embed_##name##_start, .end = embed_##name##_end }

EMBED_GIF(coin);
EMBED_GIF(disk);
EMBED_GIF(hero);
EMBED_GIF(torch);

typedef struct
{
    const uint8_t *start;
    const uint8_t *end;
} embed_gif_t;

static const embed_gif_t gifs[] = {
    USE_EMBED_GIF(coin),
    USE_EMBED_GIF(disk),
    USE_EMBED_GIF(hero),
    USE_EMBED_GIF(torch),
};

static const size_t gifs_count = sizeof(gifs) / sizeof(embed_gif_t);

#define P_FILE         0
#define P_AUTO         1
#define P_RANDOM_ORDER 2
#define P_PERIOD       3
#define P_RANDOM_TIME  4

EFFECT_PARAMS(gif, 5) = {
    DECL_PARAM_RANGE(P_FILE, "File", 0, sizeof(gifs) / sizeof(embed_gif_t) - 1, 0),
    DECL_PARAM_BOOL(P_AUTO, "Auto switch", 0),
    DECL_PARAM_BOOL(P_RANDOM_ORDER, "Random order", 0),
    DECL_PARAM_RANGE(P_PERIOD, "Period, s", 1, 120, 30),
    DECL_PARAM_BOOL(P_RANDOM_TIME, "Random period", 0),
};

static nsgif_t *gif = NULL;
static const nsgif_info_t *gif_info;
static uint32_t next_frame_time = 0;
static uint32_t next_switch_time = 0;
static uint32_t last_frame = UINT32_MAX;
static size_t current_gif = 0;
static int32_t pos_x = 0, pos_y = 0;

static nsgif_bitmap_t *bitmap_create(int width, int height)
{
    return calloc(width * height, 4);
}

static void bitmap_destroy(nsgif_bitmap_t *bitmap)
{
    free(bitmap);
}

static uint8_t *bitmap_get_buffer(nsgif_bitmap_t *bitmap)
{
    return (uint8_t *)bitmap;
}

static void bitmap_set_opaque(void *bitmap, bool opaque) {}

static bool bitmap_test_opaque(void *bitmap)
{
    return false;
}

static void bitmap_mark_modified(void *bitmap) {}

static nsgif_bitmap_cb_vt bitmap_callbacks = {
    .create = bitmap_create,
    .destroy = bitmap_destroy,
    .get_buffer = bitmap_get_buffer,
    .set_opaque = bitmap_set_opaque,
    .test_opaque = bitmap_test_opaque,
    .modified = bitmap_mark_modified,
    .get_rowspan = NULL
};

static uint32_t pick_switch_delay_cs(void)
{
    uint32_t period_cs = (uint32_t) PARAM_VAL(gif, P_PERIOD) * 100;
    if (!PARAM_VAL(gif, P_RANDOM_TIME))
        return period_cs;

    uint32_t half = period_cs / 2;
    uint32_t delay = half + (esp_random() % (period_cs + 1));
    return MAX(100u, delay);
}

static size_t pick_next_gif(size_t current, size_t count)
{
    if (count <= 1)
        return current;

    if (PARAM_VAL(gif, P_RANDOM_ORDER))
    {
        size_t r = esp_random() % (count - 1);
        return r >= current ? r + 1 : r;
    }

    return (current + 1) % count;
}

static esp_err_t load_gif(framebuffer_t *fb, size_t idx)
{
    if (gif)
    {
        nsgif_destroy(gif);
        gif = NULL;
    }

    if (idx >= gifs_count)
        idx = 0;

    nsgif_error res = nsgif_create(&bitmap_callbacks, NSGIF_BITMAP_FMT_ABGR8888, &gif);
    if (res != NSGIF_OK)
    {
        ESP_LOGE(TAG, "Error creating GIF handler: %d (%s)", res, nsgif_strerror(res));
        return ESP_FAIL;
    }

    size_t size = gifs[idx].end - gifs[idx].start;
    res = nsgif_data_scan(gif, size, (uint8_t *)gifs[idx].start);
    nsgif_data_complete(gif);

    if (res != NSGIF_OK)
    {
        nsgif_destroy(gif);
        gif = NULL;
        ESP_LOGE(TAG, "Error loading GIF %u: %d (%s)", (unsigned) idx, res, nsgif_strerror(res));
        return ESP_FAIL;
    }

    gif_info = nsgif_get_info(gif);
    ESP_LOGI(TAG, "GIF #%u: frame_count=%lu, width=%lu, height=%lu",
            (unsigned) idx, gif_info->frame_count, gif_info->width, gif_info->height);

    pos_x = (int32_t) fb->width / 2 - (int32_t) gif_info->width / 2;
    pos_y = (int32_t) fb->height / 2 - (int32_t) gif_info->height / 2;

    CHECK(fb_begin(fb));
    fb_clear(fb);
    CHECK(fb_end(fb));

    current_gif = idx;
    next_frame_time = 0;
    last_frame = UINT32_MAX;
    next_switch_time = (uint32_t) (esp_timer_get_time() / 10000) + pick_switch_delay_cs();

    return ESP_OK;
}

static bool should_switch(uint32_t time_cs)
{
    return PARAM_VAL(gif, P_AUTO) && gifs_count > 1 && (int32_t) (time_cs - next_switch_time) >= 0;
}

esp_err_t effect_gif_prepare(framebuffer_t *fb)
{
    return load_gif(fb, PARAM_VAL(gif, P_FILE));
}

esp_err_t effect_gif_run(framebuffer_t *fb)
{
    if (!gif)
        return ESP_OK;

    uint32_t time_cs = esp_timer_get_time() / 10000;

    // Static (single-frame) or finite-loop GIF ends with NSGIF_INFINITE delay
    if (next_frame_time == UINT32_MAX)
    {
        if (should_switch(time_cs))
            CHECK(load_gif(fb, pick_next_gif(current_gif, gifs_count)));
        else
            return ESP_OK;
    }
    else if (time_cs < next_frame_time)
    {
        return ESP_OK;
    }

    nsgif_rect_t frame_rect;
    uint32_t delay_cs;
    uint32_t frame;
    nsgif_error res = nsgif_frame_prepare(gif, &frame_rect, &delay_cs, &frame);

    // Infinite-loop GIF wraps frame back to 0 instead of returning NSGIF_ERR_ANIMATION_END
    bool cycle_wrapped = (res == NSGIF_ERR_ANIMATION_END)
            || (res == NSGIF_OK && last_frame != UINT32_MAX && frame <= last_frame);

    if (cycle_wrapped && should_switch(time_cs))
    {
        CHECK(load_gif(fb, pick_next_gif(current_gif, gifs_count)));
        res = nsgif_frame_prepare(gif, &frame_rect, &delay_cs, &frame);
    }
    else if (res == NSGIF_ERR_ANIMATION_END)
    {
        nsgif_reset(gif);
        last_frame = UINT32_MAX;
        res = nsgif_frame_prepare(gif, &frame_rect, &delay_cs, &frame);
    }

    if (res != NSGIF_OK)
    {
        ESP_LOGW(TAG, "Error preparing GIF frame: %d (%s)", res, nsgif_strerror(res));
        return ESP_FAIL;
    }
    last_frame = frame;
    next_frame_time = delay_cs == NSGIF_INFINITE
            ? UINT32_MAX
            : time_cs + (delay_cs > 0 ? delay_cs - 1 : 0);

    nsgif_bitmap_t *bitmap;
    res = nsgif_frame_decode(gif, frame, &bitmap);
    if (res != NSGIF_OK)
    {
        ESP_LOGW(TAG, "Error decoding GIF frame: %d (%s)", res, nsgif_strerror(res));
        return ESP_FAIL;
    }

    uint32_t *frame_image = (uint32_t *)bitmap;

    CHECK(fb_begin(fb));

    for (size_t x = frame_rect.x0; x < MIN((size_t) gif_info->width, (size_t) frame_rect.x1); x++)
        for (size_t y = frame_rect.y0; y < MIN((size_t) gif_info->height, (size_t) frame_rect.y1); y++)
        {
            // a GIF larger than the framebuffer is cropped, not shifted away
            int32_t dx = pos_x + (int32_t) x;
            int32_t dy = pos_y + (int32_t) gif_info->height - 1 - (int32_t) y;
            if (dx < 0 || dx >= (int32_t) fb->width || dy < 0 || dy >= (int32_t) fb->height)
                continue;

            size_t offs = y * gif_info->width + x;
            rgb_t c = {
                .r = frame_image[offs],
                .g = frame_image[offs] >> 8,
                .b = frame_image[offs] >> 16,
            };
            fb_set_pixel_rgb(fb, dx, dy, c);
        }

    return fb_end(fb);
}
