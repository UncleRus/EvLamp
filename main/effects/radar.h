/**
 * Radar effect
 */
#ifndef EVLAMP_EFFECT_RADAR_H_
#define EVLAMP_EFFECT_RADAR_H_

#include "effect.h"

extern EFFECT_PARAMS(radar, 4);

esp_err_t effect_radar_prepare(framebuffer_t *fb);

esp_err_t effect_radar_run(framebuffer_t *fb);

#define DESCR_EFFECT_RADAR DECL_EFFECT_PREP(radar, "Radar")

#endif /* EVLAMP_EFFECT_RADAR_H_ */
