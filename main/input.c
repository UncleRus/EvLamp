#include "input.h"
#include <button.h>
#include "bus.h"

static const event_type_t event_types[] = {
    [BUTTON_PRESSED]      = EVENT_BUTTON_PRESSED,
    [BUTTON_RELEASED]     = EVENT_BUTTON_RELEASED,
    [BUTTON_CLICKED]      = EVENT_BUTTON_CLICKED,
    [BUTTON_PRESSED_LONG] = EVENT_BUTTON_PRESSED_LONG,
};

static button_handle_t buttons[INPUT_BTN_MAX] = { 0 };

static void callback(const button_event_t *event, void *ctx)
{
    // the button library calls this from the esp_timer task, so it must not wait
    esp_err_t res = bus_post_event(event_types[event->type], &ctx, sizeof(ctx));
    if (res != ESP_OK)
        ESP_LOGW(TAG, "Event queue is full, button event %d dropped", event_types[event->type]);
}

static esp_err_t create_button(size_t id, gpio_num_t gpio, uint8_t pressed_level,
        bool pullup, bool autorepeat)
{
    button_config_t config = BUTTON_DEFAULT_CONFIG();

    config.gpio = gpio;
    config.pressed_level = pressed_level;
    config.enable_internal_pull = pullup;
    config.autorepeat = autorepeat;
    config.callback = callback;
    config.callback_ctx = (void *)id;

    return button_create(&config, &buttons[id]);
}

// Buttons are optional: a pin that does not exist on the current target or a
// pin that is already taken must not abort the boot.
static void add_button(const char *name, size_t id, gpio_num_t gpio, uint8_t pressed_level,
        bool pullup, bool autorepeat)
{
    if (!GPIO_IS_VALID_GPIO(gpio))
    {
        ESP_LOGW(TAG, "GPIO %d is not available on this target, '%s' button disabled",
            (int)gpio, name);
        return;
    }

    esp_err_t res = create_button(id, gpio, pressed_level, pullup, autorepeat);
    if (res != ESP_OK)
    {
        ESP_LOGW(TAG, "Could not init '%s' button on GPIO %d: %d (%s)",
            name, (int)gpio, res, esp_err_to_name(res));
        return;
    }

    ESP_LOGI(TAG, "    Button '%s': GPIO %d, active %s, pull-up: %s, autorepeat: %s",
        name, (int)gpio, pressed_level ? "high" : "low", pullup ? "on" : "off",
        autorepeat ? "on" : "off");
}

esp_err_t input_init()
{
    ESP_LOGI(TAG, "Buttons:");
    add_button("Main", INPUT_BTN_MAIN, CONFIG_EL_BUTTON_MAIN_GPIO,
        CONFIG_EL_BUTTON_LEVEL, CONFIG_EL_BUTTON_PULLUPDOWN, false);

    add_button("Reset", INPUT_BTN_RESET, CONFIG_EL_BUTTON_RESET_GPIO,
        CONFIG_EL_BUTTON_RESET_LEVEL, CONFIG_EL_BUTTON_PULLUPDOWN, false);

    add_button("Up", INPUT_BTN_UP, CONFIG_EL_BUTTON_UP_GPIO,
        CONFIG_EL_BUTTON_LEVEL, CONFIG_EL_BUTTON_PULLUPDOWN, true);

    add_button("Down", INPUT_BTN_DOWN, CONFIG_EL_BUTTON_DOWN_GPIO,
        CONFIG_EL_BUTTON_LEVEL, CONFIG_EL_BUTTON_PULLUPDOWN, true);

    return ESP_OK;
}
