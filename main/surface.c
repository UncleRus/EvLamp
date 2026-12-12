#include "surface.h"
#include <framebuffer.h>
#include <led_strip.h>
#include <driver/gpio.h>
#include <soc/soc.h>
#include <soc/soc_caps.h>
#include "settings.h"
#include "effect.h"

#define FRAME_TICKS (pdMS_TO_TICKS(1000 / vol_settings.fps))
#define BIT_READY     BIT(0)
#define BIT_PLAYING   BIT(1)

static const char *const led_type_names[] = {
    [LED_TYPE_WS2812] = "WS2812",
    [LED_TYPE_SK6812] = "SK6812",
    [LED_TYPE_APA106] = "APA106",
    [LED_TYPE_SM16703] = "SM16703",
};

static const int rmt_gpio[MAX_SURFACE_BLOCKS] = {
    CONFIG_EL_MATRIX_GPIO_0,
    CONFIG_EL_MATRIX_GPIO_1,
    CONFIG_EL_MATRIX_GPIO_2,
    CONFIG_EL_MATRIX_GPIO_3,
    CONFIG_EL_MATRIX_GPIO_4,
    CONFIG_EL_MATRIX_GPIO_5,
    CONFIG_EL_MATRIX_GPIO_6,
    CONFIG_EL_MATRIX_GPIO_7,
};

static led_strip_handle_t block_strips[MAX_SURFACE_BLOCKS];
static size_t block_width, block_height, block_leds;
static uint8_t horizontal_blocks_count, vertical_blocks_count, led_type;
static size_t num_blocks, num_leds, fb_width, fb_height, matrix_width, matrix_height;
static surface_rotation_t surface_rotation;
static framebuffer_t framebuffer;
static EventGroupHandle_t state;
static SemaphoreHandle_t frame_lock;
static uint8_t strip_brightness = 255;
static bool pattern_was_playing;

static inline rgb_t get_fb_pixel(framebuffer_t *fb, size_t x, size_t y)
{
    return fb->data[FB_OFFSET(fb, x, y)];
}

static inline esp_err_t set_strip_pixel(framebuffer_t *fb, size_t x, size_t y, rgb_t c)
{
    if (x >= fb->width || y >= fb->height)
        return ESP_ERR_INVALID_ARG;

    // Rotate the whole surface clockwise. The framebuffer dimensions are
    // swapped for 90 and 270 degrees, so the rotated view is rendered in full.
    size_t px = x, py = y;

    switch (surface_rotation)
    {
        case SURFACE_ROTATION_90:
            px = y;
            py = fb_width - 1 - x;
            break;
        case SURFACE_ROTATION_180:
            px = fb_width - 1 - x;
            py = fb_height - 1 - y;
            break;
        case SURFACE_ROTATION_270:
            px = fb_height - 1 - y;
            py = x;
            break;
        default:
            break;
    }

    if (px >= matrix_width || py >= matrix_height)
        return ESP_ERR_INVALID_ARG;

    size_t b = py / block_height * horizontal_blocks_count + px / block_width;
    if (b >= num_blocks || !block_strips[b])
        return ESP_ERR_INVALID_ARG;

    size_t bx = px % block_width;
    size_t by = py % block_height;
    size_t strip_idx = by * block_width + (by % 2 ? block_width - bx - 1 : bx);

    return led_strip_set_pixel(block_strips[b], strip_idx, c.r, c.g, c.b);
}

static inline esp_err_t flush_strips()
{
    // Start transmission on all channels first, then wait for the last one:
    // the strips are refreshed in parallel instead of one after another.
    // Blocks whose GPIO is not available on the target have no strip at all and
    // are skipped.
    size_t started[MAX_SURFACE_BLOCKS];
    size_t started_count = 0;
    esp_err_t res = ESP_OK;

    for (size_t i = 0; i < num_blocks; i++)
    {
        if (!block_strips[i])
            continue;

        esp_err_t err = led_strip_refresh_async(block_strips[i]);
        if (err != ESP_OK)
        {
            ESP_LOGE(TAG, "Could not start refresh of block %d: %s", (int)i, esp_err_to_name(err));
            if (res == ESP_OK)
                res = err;
            continue;
        }
        started[started_count++] = i;
    }

    for (size_t k = 0; k < started_count; k++)
    {
        size_t i = started[k];

        esp_err_t err = led_strip_refresh_async_done(block_strips[i]);
        if (err != ESP_OK)
        {
            ESP_LOGE(TAG, "Could not finish refresh of block %d: %s", (int)i, esp_err_to_name(err));
            if (res == ESP_OK)
                res = err;
        }
    }

    return res;
}

// frame renderer, framebuffer -> LED strip
static esp_err_t render_frame(framebuffer_t *fb, void *arg)
{
    for (size_t y = 0; y < fb->height; y++)
        for (size_t x = 0; x < fb->width; x++)
        {
            rgb_t color = rgb_scale_video(get_fb_pixel(fb, x, y), vol_settings.brightness);
            set_strip_pixel(fb, x, y, rgb_scale_video(color, strip_brightness));
        }

    return flush_strips();
}

static esp_err_t strip_init(led_strip_handle_t *strip, size_t index, size_t length, uint8_t type)
{
    led_strip_config_t config = {
        .strip_gpio_num = rmt_gpio[index],
        .max_leds = length,
        .led_model = LED_MODEL_WS2812,
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
    };

    switch (type)
    {
        case LED_TYPE_WS2812:
            config.led_model = LED_MODEL_WS2812;
            break;

        case LED_TYPE_SK6812:
            config.led_model = LED_MODEL_SK6812;
            break;

        case LED_TYPE_APA106:
            config.led_model = LED_MODEL_CUSTOM;
            config.color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_RGB;
            config.timings = (led_strip_timings_t) {
                .t0h_ns = 350, .t0l_ns = 1360,
                .t1h_ns = 1360, .t1l_ns = 350,
                .reset_us = 50,
            };
            break;

        case LED_TYPE_SM16703:
            config.led_model = LED_MODEL_CUSTOM;
            config.color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_RGB;
            config.timings = (led_strip_timings_t) {
                .t0h_ns = 300, .t0l_ns = 900,
                .t1h_ns = 1360, .t1l_ns = 350,
                .reset_us = 50,
            };
            break;

        default:
            ESP_LOGE(TAG, "Unsupported LED type %d", type);
            return ESP_ERR_INVALID_ARG;
    }

    led_strip_rmt_config_t rmt_config = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
        // one RMT memory block per channel, so all max blocks can be used
        .mem_block_symbols = SOC_RMT_MEM_WORDS_PER_CHANNEL,
    };

    return led_strip_new_rmt_device(&config, &rmt_config, strip);
}

static void surface_task(void *arg)
{
    for (size_t i = 0; i < num_blocks; i++)
    {
        if (!GPIO_IS_VALID_OUTPUT_GPIO(rmt_gpio[i]))
        {
            ESP_LOGE(TAG, "GPIO %d of block %d is not available on this target, block disabled",
                rmt_gpio[i], (int)i);
            continue;
        }

        ESP_ERROR_CHECK(strip_init(&block_strips[i], i,
            block_width * block_height, led_type));
    }

    // init framebuffer
    memset(&framebuffer, 0, sizeof(framebuffer_t));
    ESP_ERROR_CHECK(fb_init(&framebuffer, fb_width, fb_height, render_frame));

    ESP_LOGI(TAG, "Surface ready");

    xEventGroupSetBits(state, BIT_READY);

    while (1)
    {
        // wait for playing bit, not clear
        xEventGroupWaitBits(state, BIT_PLAYING, pdFALSE, pdTRUE, portMAX_DELAY);

        TickType_t last_wake_time = xTaskGetTickCount();

        // the frame lock excludes the pause from a frame in progress
        xSemaphoreTake(frame_lock, portMAX_DELAY);

        // the pause could arrive between the wait above and this point
        if (!surface_is_playing())
        {
            xSemaphoreGive(frame_lock);
            continue;
        }

        esp_err_t res = effects[vol_settings.effect].run(&framebuffer);
        if (res == ESP_OK)
        {
            res = fb_render(&framebuffer, NULL);
            if (res != ESP_OK)
                ESP_LOGW(TAG, "Frame rendering error %d (%s)", res, esp_err_to_name(res));
        } else
            ESP_LOGW(TAG, "Effect run error %d (%s)", res, esp_err_to_name(res));

        xSemaphoreGive(frame_lock);

        vTaskDelayUntil(&last_wake_time, FRAME_TICKS);
    }
}

////////////////////////////////////////////////////////////////////////////////

esp_err_t surface_init()
{
    state = xEventGroupCreate();
    if (!state)
    {
        ESP_LOGE(TAG, "Could not create surface event group");
        return ESP_ERR_NO_MEM;
    }

    frame_lock = xSemaphoreCreateMutex();
    if (!frame_lock)
    {
        ESP_LOGE(TAG, "Could not create frame lock");
        return ESP_ERR_NO_MEM;
    }
    block_width = sys_settings.leds.block_width;
    block_height = sys_settings.leds.block_height;
    horizontal_blocks_count = sys_settings.leds.horizontal_blocks_count;
    vertical_blocks_count = sys_settings.leds.vertical_blocks_count;
    led_type = sys_settings.leds.type;
    surface_rotation = sys_settings.leds.surface_rotation;

    if (block_width < MIN_BLOCK_SIZE || block_width > MAX_BLOCK_SIZE ||
            block_height < MIN_BLOCK_SIZE || block_height > MAX_BLOCK_SIZE ||
            !horizontal_blocks_count || !vertical_blocks_count ||
            horizontal_blocks_count * vertical_blocks_count > MAX_SURFACE_BLOCKS ||
            block_width * block_height > MAX_BLOCK_LEDS ||
            led_type >= LED_TYPE_MAX ||
            surface_rotation > SURFACE_ROTATION_270)
    {
        ESP_LOGW(TAG, "Invalid LED configuration, using defaults");
        block_width = CONFIG_EL_MATRIX_WIDTH;
        block_height = CONFIG_EL_MATRIX_HEIGHT;
        horizontal_blocks_count = CONFIG_EL_MATRIX_HORIZONTAL_BLOCKS;
        vertical_blocks_count = CONFIG_EL_MATRIX_VERTICAL_BLOCKS;
        led_type = DEFAULT_LED_TYPE;
        surface_rotation = DEFAULT_SURFACE_ROTATION;
    }

    num_blocks = vertical_blocks_count * horizontal_blocks_count;
    block_leds = block_width * block_height;
    if (!block_leds || block_leds > MAX_BLOCK_LEDS || num_blocks > MAX_SURFACE_BLOCKS)
    {
        ESP_LOGE(TAG, "Unsupported LED configuration: %dx%d LEDs per block, %dx%d blocks",
            (int)block_width, (int)block_height, horizontal_blocks_count, vertical_blocks_count);
        return ESP_ERR_INVALID_STATE;
    }

    float max_brightness = ((float)sys_settings.leds.current_limit / (float)(block_leds * num_blocks)) /
        (float)sys_settings.leds.led_current * 256.0f;
    if (max_brightness > 255.0f)
        max_brightness = 255.0f;
    strip_brightness = max_brightness < 1.0f ? 1 : (uint8_t)max_brightness;

    matrix_width = horizontal_blocks_count * block_width;
    matrix_height = vertical_blocks_count * block_height;
    num_leds = matrix_width * matrix_height;
    if (surface_rotation == SURFACE_ROTATION_90 || surface_rotation == SURFACE_ROTATION_270)
    {
        fb_width = matrix_height;
        fb_height = matrix_width;
    }
    else
    {
        fb_width = matrix_width;
        fb_height = matrix_height;
    }
    ESP_LOGI(TAG, "LED settings:");
    ESP_LOGI(TAG, "    Type: %s", led_type_names[led_type]);
    ESP_LOGI(TAG, "    Block: %dx%d (%d LEDs)", (int)block_width, (int)block_height, (int)block_leds);
    ESP_LOGI(TAG, "    Blocks: %dx%d (%d), %d LEDs in total",
        horizontal_blocks_count, vertical_blocks_count, (int)num_blocks, (int)num_leds);
    ESP_LOGI(TAG, "    Matrix: %dx%d, rotation: %d degrees, framebuffer: %dx%d",
        (int)matrix_width, (int)matrix_height, (int)surface_rotation * 90, (int)fb_width, (int)fb_height);
    ESP_LOGI(TAG, "    Current: %d mA per LED, %d mA total limit", (int)sys_settings.leds.led_current,
        (int)sys_settings.leds.current_limit);
    ESP_LOGI(TAG, "    Maximum brightness: %d of 255 (hardware cap, applied on top of the user brightness)",
        strip_brightness);
    ESP_LOGI(TAG, "    FPS limit: %d", max_fps_for_leds(block_leds));
    ESP_LOGI(TAG, "LED block pinout:");
    for (size_t i = 0; i < num_blocks; i++)
    {
        if (GPIO_IS_VALID_OUTPUT_GPIO(rmt_gpio[i]))
            ESP_LOGI(TAG, "    Block %d: GPIO %d, %dx%d", (int)i, rmt_gpio[i],
                (int)block_width, (int)block_height);
        else
            ESP_LOGW(TAG, "    Block %d: GPIO %d is not available, disabled", (int)i, rmt_gpio[i]);
    }

    // block strips are initialized by the surface task
    memset(block_strips, 0, sizeof(block_strips));

    xEventGroupClearBits(state, BIT_READY);

    if (xTaskCreatePinnedToCore(surface_task, "surface", SURFACE_TASK_STACK_SIZE,
            NULL, uxTaskPriorityGet(NULL) + 1, NULL, APP_CPU_NUM) != pdPASS)
    {
        ESP_LOGE(TAG, "Could not create surface task");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Waiting for surface task to be ready...");
    xEventGroupWaitBits(state, BIT_READY, pdFALSE, pdTRUE, portMAX_DELAY);

    if (vol_settings.effect >= effects_count)
        vol_settings.effect = CONFIG_EL_EFFECT_DEFAULT;
    return surface_set_effect(vol_settings.effect);
}

bool surface_is_playing()
{
    return xEventGroupGetBits(state) & BIT_PLAYING;
}

esp_err_t surface_prepare_effect(size_t effect)
{
    if (effects[effect].release)
        effects[effect].release();

    if (!effects[effect].prepare)
        return ESP_OK;

    CHECK(surface_pause());

    esp_err_t res = effects[effect].prepare(&framebuffer);
    if (res != ESP_OK)
        ESP_LOGE(TAG, "Could not prepare effect '%s' (%d): %s",
                effects[effect].name, (int)effect, esp_err_to_name(res));

    // the animation must not stay paused if the effect failed to prepare
    CHECK(surface_play());

    return res;
}

esp_err_t surface_pause()
{
    if (!surface_is_playing())
        return ESP_OK;

    xEventGroupClearBits(state, BIT_PLAYING);

    // wait for the frame in progress to finish instead of guessing its duration,
    // the render task holds the frame lock while it draws and displays a frame
    if (xSemaphoreTake(frame_lock, FRAME_TICKS + pdMS_TO_TICKS(1000)) != pdTRUE)
    {
        ESP_LOGW(TAG, "Could not pause animation: a frame is still being rendered");
        xEventGroupSetBits(state, BIT_PLAYING);

        return ESP_ERR_TIMEOUT;
    }

    xSemaphoreGive(frame_lock);

    ESP_LOGI(TAG, "Animation paused");

    return ESP_OK;
}

esp_err_t surface_stop()
{
    CHECK(surface_pause());

    CHECK(fb_begin(&framebuffer));
    CHECK(fb_clear(&framebuffer));
    CHECK(fb_end(&framebuffer));

    CHECK(fb_render(&framebuffer, NULL));

    ESP_LOGI(TAG, "Animation stopped");

    return ESP_OK;
}

esp_err_t surface_play()
{
    if (surface_is_playing())
        return ESP_OK;

    xEventGroupSetBits(state, BIT_PLAYING);
    ESP_LOGI(TAG, "Animation started");

    return ESP_OK;
}

esp_err_t surface_show_pattern(const rgb_t *pixels, size_t width, size_t height)
{
    CHECK_ARG(pixels && width && height);

    // The animation stays paused until surface_resume(), so nothing redraws the
    // surface behind the pattern.
    pattern_was_playing = surface_is_playing();

    CHECK(surface_pause());

    // The icon keeps crisp pixels: on a larger matrix it is enlarged by the
    // largest whole factor that fits, on a smaller one it is scaled down
    size_t dw = width, dh = height;
    size_t scale = fb_width / width;
    if (fb_height / height < scale)
        scale = fb_height / height;
    if (scale)
    {
        dw = width * scale;
        dh = height * scale;
    }
    else
    {
        if (dw > fb_width)
        {
            dh = dh * fb_width / dw;
            dw = fb_width;
        }
        if (dh > fb_height)
        {
            dw = dw * fb_height / dh;
            dh = fb_height;
        }
    }

    CHECK(fb_begin(&framebuffer));
    CHECK(fb_clear(&framebuffer));
    // The pattern is centered, so it looks the same on any matrix size. Its
    // first row is the top one, while the framebuffer counts rows from the
    // bottom, so the rows are copied in reverse order.
    size_t ox = (fb_width - dw) / 2;
    size_t oy = (fb_height - dh) / 2;
    for (size_t y = 0; y < dh; y++)
        for (size_t x = 0; x < dw; x++)
            framebuffer.data[FB_OFFSET(&framebuffer, ox + x, oy + y)] =
                pixels[((dh - 1 - y) * height / dh) * width + x * width / dw];
    CHECK(fb_end(&framebuffer));

    CHECK(fb_render(&framebuffer, NULL));

    return ESP_OK;
}

esp_err_t surface_resume()
{
    const bool was_playing = pattern_was_playing;
    pattern_was_playing = false;

    CHECK(fb_begin(&framebuffer));
    CHECK(fb_clear(&framebuffer));
    CHECK(fb_end(&framebuffer));

    CHECK(fb_render(&framebuffer, NULL));

    if (was_playing)
        CHECK(surface_play());

    return ESP_OK;
}

esp_err_t surface_set_effect(size_t num)
{
    CHECK_ARG(num < effects_count);

    const size_t previous = vol_settings.effect;

    esp_err_t res = surface_stop();
    if (res != ESP_OK)
    {
        ESP_LOGE(TAG, "Could not stop animation before switching effect: %s", esp_err_to_name(res));
        // surface_stop() clears the playing bit first, so never leave it cleared
        CHECK(surface_play());

        return res;
    }

    // the previous effect is not going to be called again, so let it free its buffers
    if (previous < effects_count && effects[previous].release)
        effects[previous].release();

    vol_settings.effect = num;
    if (vol_settings_save() != ESP_OK)
        ESP_LOGW(TAG, "Could not save volatile settings");

    if (effects[num].prepare)
    {
        res = effects[num].prepare(&framebuffer);
        if (res != ESP_OK)
        {
            ESP_LOGE(TAG, "Could not prepare effect '%s' (%d): %s", effects[num].name, (int)num, esp_err_to_name(res));
            CHECK(surface_play());

            return res;
        }
    }

    CHECK(surface_play());

    ESP_LOGI(TAG, "Switched to effect '%s' (%d), free heap: %lu bytes",
        effects[num].name, num, esp_get_free_heap_size());

    return ESP_OK;
}

esp_err_t surface_next_effect()
{
    return surface_set_effect(vol_settings.effect < effects_count - 1
            ? vol_settings.effect + 1
            : 0);
}

esp_err_t surface_set_brightness(uint8_t val)
{
    // changing a setting must not start the animation, remember the state
    bool playing = surface_is_playing();

    CHECK(surface_pause());

    vol_settings.brightness = val;
    if (vol_settings_save() != ESP_OK)
        ESP_LOGW(TAG, "Could not save volatile settings");

    ESP_LOGI(TAG, "Brightness set to %d", val);

    if (playing)
        CHECK(surface_play());

    return ESP_OK;
}

esp_err_t surface_increment_brightness(int8_t val)
{
    int16_t b = (int16_t)(vol_settings.brightness + val);
    if (b < 0) b = 0;
    else if (b > 255) b = 255;
    return surface_set_brightness(b);
}

esp_err_t surface_set_fps(uint8_t val)
{
    CHECK_ARG(val > 0 && val <= FPS_MAX);

    // changing a setting must not start the animation, remember the state
    bool playing = surface_is_playing();

    uint8_t limit = max_fps_for_leds(block_leds);
    if (val > limit)
    {
        ESP_LOGW(TAG, "FPS %d is too high for %d LEDs per block, limiting to %d",
                val, (int)block_leds, limit);
        val = limit;
    }

    CHECK(surface_pause());

    vol_settings.fps = val;
    if (vol_settings_save() != ESP_OK)
        ESP_LOGW(TAG, "Could not save volatile settings");

    ESP_LOGI(TAG, "FPS set to %d", val);

    if (playing)
        CHECK(surface_play());

    return ESP_OK;
}

uint8_t surface_fps_limit()
{
    return max_fps_for_leds(block_leds);
}
