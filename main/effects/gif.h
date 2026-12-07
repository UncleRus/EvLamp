#ifndef __EFFECTS_GIF_H__
#define __EFFECTS_GIF_H__

#include "effect.h"

extern EFFECT_PARAMS(gif, 5);

esp_err_t effect_gif_prepare(framebuffer_t *fb);

esp_err_t effect_gif_run(framebuffer_t *fb);

size_t effect_gif_count(void);

const char *effect_gif_name(size_t idx);

size_t effect_gif_size(size_t idx);

void effect_gif_reload_list(void);

esp_err_t effect_gif_validate(const uint8_t *data, size_t size, const char **err_msg);

#define DESCR_EFFECT_GIF DECL_EFFECT_FULL(gif, "Gif image")

#endif /* __EFFECTS_GIF_H__ */
