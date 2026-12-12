/**
 * TV static effect
 */
#ifndef __EFFECTS_TVSTATIC_H__
#define __EFFECTS_TVSTATIC_H__

#include "effect.h"

extern EFFECT_PARAMS(tvstatic, 4);

esp_err_t effect_tvstatic_prepare(framebuffer_t *fb);

esp_err_t effect_tvstatic_run(framebuffer_t *fb);

#define DESCR_EFFECT_TVSTATIC DECL_EFFECT_PREP(tvstatic, "TV static")

#endif /* __EFFECTS_TVSTATIC_H__ */
