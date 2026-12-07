#include "effects/gif.h"
#include "storage.h"
#include <nsgif.h>
#include <esp_random.h>
#include <string.h>

#define EMBED_GIF(name) \
    extern const uint8_t embed_##name##_start[] asm("_binary_"#name"_gif_start"); \
    extern const uint8_t embed_##name##_end[] asm("_binary_"#name"_gif_end")

#define USE_EMBED_GIF(n) { .start = embed_##n##_start, .end = embed_##n##_end }

EMBED_GIF(coin);
EMBED_GIF(disk);
EMBED_GIF(hero);
EMBED_GIF(torch);

typedef struct
{
    const uint8_t *start;
    const uint8_t *end;
} embed_gif_t;

static const embed_gif_t builtin_gifs[] = {
    USE_EMBED_GIF(coin),
    USE_EMBED_GIF(disk),
    USE_EMBED_GIF(hero),
    USE_EMBED_GIF(torch),
};

static const size_t builtin_gifs_count = sizeof(builtin_gifs) / sizeof(embed_gif_t);

static gif_file_info_t gifs[GIF_MAX_FILES];
static size_t gifs_count = 0;

#define P_FILE         0
#define P_AUTO         1
#define P_RANDOM_ORDER 2
#define P_PERIOD       3
#define P_RANDOM_TIME  4

EFFECT_PARAMS(gif, 5) = {
    DECL_PARAM_RANGE(P_FILE, "File", 0, sizeof(builtin_gifs) / sizeof(embed_gif_t) - 1, 0),
    DECL_PARAM_BOOL(P_AUTO, "Auto switch", 0),
    DECL_PARAM_BOOL(P_RANDOM_ORDER, "Random order", 0),
    DECL_PARAM_RANGE(P_PERIOD, "Period, s", 1, 120, 30),
    DECL_PARAM_BOOL(P_RANDOM_TIME, "Random period", 0),
};

static nsgif_t *gif = NULL;
static uint8_t *gif_buf = NULL;
static const nsgif_info_t *gif_info;
static uint32_t next_frame_time = 0;
static uint32_t next_switch_time = 0;
static uint32_t last_frame = UINT32_MAX;
static size_t current_gif = 0;
static int32_t pos_x = 0, pos_y = 0;

static nsgif_bitmap_t *bitmap_create(int width, int height)
{
    if (width <= 0 || height <= 0 || width > GIF_MAX_DIM || height > GIF_MAX_DIM)
        return NULL;
    return calloc((size_t) width * (size_t) height, 4);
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

static void seed_builtin_gifs(void)
{
    if (!storage_gifs_seed_pending())
        return;

    for (size_t i = 0; i < builtin_gifs_count; i++)
    {
        char name[16];
        storage_gif_slot_name((unsigned) i, name, sizeof(name));

        size_t size = (size_t) (builtin_gifs[i].end - builtin_gifs[i].start);
        esp_err_t err = storage_gif_save(name, builtin_gifs[i].start, size);
        if (err != ESP_OK)
        {
            ESP_LOGW(TAG, "Could not store built-in GIF as '%s' (%s)", name, esp_err_to_name(err));
            return;
        }
    }

    storage_gifs_seed_done();
    ESP_LOGI(TAG, "Stored %u built-in GIFs into %s", (unsigned) builtin_gifs_count, GIF_STORAGE_DIR);
}

size_t effect_gif_count(void)
{
    return gifs_count;
}

const char *effect_gif_name(size_t idx)
{
    return idx < gifs_count ? gifs[idx].name : NULL;
}

size_t effect_gif_size(size_t idx)
{
    return idx < gifs_count ? gifs[idx].size : 0;
}

void effect_gif_reload_list(void)
{
    seed_builtin_gifs();
    gifs_count = storage_gifs_list(gifs, GIF_MAX_FILES);
    effect_gif_params[P_FILE].max = gifs_count ? (uint8_t) (gifs_count - 1) : 0;
    if (effect_gif_params[P_FILE].value >= gifs_count)
        effect_gif_params[P_FILE].value = 0;
}

esp_err_t effect_gif_validate(const uint8_t *data, size_t size, const char **err_msg)
{
    if (err_msg)
        *err_msg = NULL;

    if (!data || size < 6 || (memcmp(data, "GIF87a", 6) != 0 && memcmp(data, "GIF89a", 6) != 0))
    {
        if (err_msg)
            *err_msg = "Not a valid GIF file";
        return ESP_ERR_INVALID_ARG;
    }

    nsgif_t *tmp = NULL;
    nsgif_error res = nsgif_create(&bitmap_callbacks, NSGIF_BITMAP_FMT_ABGR8888, &tmp);
    if (res != NSGIF_OK)
    {
        if (err_msg)
            *err_msg = "Out of memory creating GIF decoder";
        return ESP_ERR_NO_MEM;
    }

    res = nsgif_data_scan(tmp, size, data);
    nsgif_data_complete(tmp);
    if (res != NSGIF_OK)
    {
        nsgif_destroy(tmp);
        if (err_msg)
        {
            static char scan_err[80];
            snprintf(scan_err, sizeof(scan_err), "Corrupted or unsupported GIF (%s)", nsgif_strerror(res));
            *err_msg = scan_err;
        }
        return ESP_ERR_INVALID_ARG;
    }

    const nsgif_info_t *info = nsgif_get_info(tmp);
    if (!info || info->frame_count == 0 || info->width == 0 || info->height == 0)
    {
        nsgif_destroy(tmp);
        if (err_msg)
            *err_msg = "GIF has no displayable frames";
        return ESP_ERR_INVALID_ARG;
    }

    if (info->width > GIF_MAX_DIM || info->height > GIF_MAX_DIM)
    {
        nsgif_destroy(tmp);
        if (err_msg)
            *err_msg = "GIF dimensions exceed 128x128 limit";
        return ESP_ERR_INVALID_ARG;
    }

    nsgif_rect_t rect;
    uint32_t delay_cs, frame;
    res = nsgif_frame_prepare(tmp, &rect, &delay_cs, &frame);
    nsgif_destroy(tmp);

    if (res != NSGIF_OK)
    {
        if (err_msg)
            *err_msg = "Failed to prepare first GIF frame";
        return ESP_ERR_INVALID_ARG;
    }

    return ESP_OK;
}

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

static void release_gif(void)
{
    if (gif)
    {
        nsgif_destroy(gif);
        gif = NULL;
    }
    if (gif_buf)
    {
        free(gif_buf);
        gif_buf = NULL;
    }
}

static esp_err_t load_gif(framebuffer_t *fb, size_t idx)
{
    release_gif();

    if (!gifs_count)
    {
        ESP_LOGW(TAG, "No GIF files in %s", GIF_STORAGE_DIR);
        CHECK(fb_begin(fb));
        fb_clear(fb);
        CHECK(fb_end(fb));
        return ESP_OK;
    }

    if (idx >= gifs_count)
        idx = 0;

    const char *name = gifs[idx].name;
    size_t size = 0;
    esp_err_t rerr = storage_gif_read(name, &gif_buf, &size);
    if (rerr != ESP_OK || !gif_buf || !size)
    {
        release_gif();
        ESP_LOGE(TAG, "Could not read GIF '%s' (%s)", name, esp_err_to_name(rerr));
        CHECK(fb_begin(fb));
        fb_clear(fb);
        CHECK(fb_end(fb));
        return ESP_OK;
    }

    const uint8_t *data = gif_buf;

    nsgif_error res = nsgif_create(&bitmap_callbacks, NSGIF_BITMAP_FMT_ABGR8888, &gif);
    if (res != NSGIF_OK)
    {
        release_gif();
        ESP_LOGE(TAG, "Error creating GIF handler: %d (%s)", res, nsgif_strerror(res));
        return ESP_FAIL;
    }

    res = nsgif_data_scan(gif, size, data);
    nsgif_data_complete(gif);

    if (res != NSGIF_OK)
    {
        release_gif();
        ESP_LOGE(TAG, "Error loading GIF #%u '%s': %d (%s)", (unsigned) idx, name, res, nsgif_strerror(res));
        return ESP_FAIL;
    }

    gif_info = nsgif_get_info(gif);
    ESP_LOGI(TAG, "GIF #%u (%s): frame_count=%lu, width=%lu, height=%lu",
            (unsigned) idx, name, gif_info->frame_count, gif_info->width, gif_info->height);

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
    return PARAM_VAL(gif, P_AUTO) && gifs_count > 1
            && (int32_t) (time_cs - next_switch_time) >= 0;
}

esp_err_t effect_gif_prepare(framebuffer_t *fb)
{
    effect_gif_reload_list();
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
