/**
 * Tor 3D effect
 *
 * Ported from the Soulmate Lights sketch "Tor-3D" by coor@mail.ru (20.04.26):
 * https://editor.soulmatelights.com/gallery/3611-tor-3d
 */
#ifndef EVLAMP_EFFECT_TOR3D_H_
#define EVLAMP_EFFECT_TOR3D_H_

#include "effect.h"

extern EFFECT_PARAMS(tor3d, 4);

esp_err_t effect_tor3d_prepare(framebuffer_t *fb);

esp_err_t effect_tor3d_run(framebuffer_t *fb);

#define DESCR_EFFECT_TOR3D DECL_EFFECT_PREP(tor3d, "Tor 3D")

#endif /* EVLAMP_EFFECT_TOR3D_H_ */
