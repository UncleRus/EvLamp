#ifndef __EFFECTS_MATRIX_H__
#define __EFFECTS_MATRIX_H__

#include "effect.h"

extern EFFECT_PARAMS(matrix, 4);

esp_err_t effect_matrix_prepare(framebuffer_t *fb);

void effect_matrix_release();

esp_err_t effect_matrix_run(framebuffer_t *fb);

#define DESCR_EFFECT_MATRIX DECL_EFFECT_FULL(matrix, "Matrix")

#endif /* __EFFECTS_MATRIX_H__ */
