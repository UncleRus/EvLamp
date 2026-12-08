#ifndef EVLAMP_SURFACE_H_
#define EVLAMP_SURFACE_H_

#include "common.h"
#include <rgb.h>

esp_err_t surface_init();

esp_err_t surface_prepare_effect(size_t effect);

bool surface_is_playing();

esp_err_t surface_pause();

esp_err_t surface_stop();

esp_err_t surface_play();

// Pause the animation, clear the surface and draw a static pattern centered on
// it. The animation stays paused until surface_resume().
esp_err_t surface_show_pattern(const rgb_t *pixels, size_t width, size_t height);

// Clear the surface and, if the animation was running before
// surface_show_pattern(), start it again.
esp_err_t surface_resume();

esp_err_t surface_set_effect(size_t num);

esp_err_t surface_next_effect();

esp_err_t surface_set_brightness(uint8_t val);

esp_err_t surface_increment_brightness(int8_t val);

esp_err_t surface_set_fps(uint8_t val);

uint8_t surface_fps_limit();

#endif /* EVLAMP_SURFACE_H_ */
