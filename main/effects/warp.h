/**
 * Warp effect
 */
#ifndef __EFFECTS_WARP_H__
#define __EFFECTS_WARP_H__

#include "effect.h"

extern EFFECT_PARAMS(warp, 4);

esp_err_t effect_warp_prepare(framebuffer_t *fb);

esp_err_t effect_warp_run(framebuffer_t *fb);

#define DESCR_EFFECT_WARP DECL_EFFECT_FULL(warp, "Warp")

#endif /* __EFFECTS_WARP_H__ */
