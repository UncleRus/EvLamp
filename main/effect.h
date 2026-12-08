#ifndef EVLAMP_EFFECT_H_
#define EVLAMP_EFFECT_H_

#include "common.h"
#include <framebuffer.h>

typedef enum {
    PARAM_TYPE_RANGE = 0,
    PARAM_TYPE_BOOL,
    PARAM_TYPE_ENUM,
} effect_param_type_t;

#define EFFECT_PARAMS(name, count) effect_param_t effect_ ##name## _params[count]

#define DECL_PARAM_RANGE(ID, NAME, MIN, MAX, DEF) [ID] = { .name = NAME, .min = MIN, .max = MAX, .def = DEF, .value = DEF, .type = PARAM_TYPE_RANGE }
#define DECL_PARAM_BOOL(ID, NAME, DEF) [ID] = { .name = NAME, .min = 0, .max = 1, .def = DEF, .value = DEF, .type = PARAM_TYPE_BOOL }
#define DECL_PARAM_ENUM(ID, NAME, DEF, ITEMS) [ID] = { .name = NAME, .min = 0, .max = sizeof(ITEMS) / sizeof((ITEMS)[0]) - 1, .def = DEF, .value = DEF, .type = PARAM_TYPE_ENUM, .items = ITEMS }

#define PARAM_VAL(name, X) (effect_ ##name## _params[(X)].value)

#define DECL_EFFECT_FULL(CODE, NAME) { \
        .name = NAME, \
        .prepare = effect_ ##CODE## _prepare, \
        .run = effect_ ##CODE## _run, \
        .params = effect_ ##CODE## _params, \
        .params_count = sizeof(effect_ ##CODE## _params) / sizeof(effect_param_t) }

#define DECL_EFFECT_FULL_R(CODE, NAME) { \
        .name = NAME, \
        .prepare = effect_ ##CODE## _prepare, \
        .release = effect_ ##CODE## _release, \
        .run = effect_ ##CODE## _run, \
        .params = effect_ ##CODE## _params, \
        .params_count = sizeof(effect_ ##CODE## _params) / sizeof(effect_param_t) }

#define DECL_EFFECT_SHORT(CODE, NAME) { \
        .name = NAME, \
        .prepare = NULL, \
        .run = effect_ ##CODE## _run, \
        .params = effect_ ##CODE## _params, \
        .params_count = sizeof(effect_ ##CODE## _params) / sizeof(effect_param_t) }

typedef struct
{
    char name[32];
    uint8_t min, max, def, value, type;
    // Human readable labels for the values of an enum parameter, NULL otherwise
    const char *const *items;
} effect_param_t;

typedef esp_err_t (*effect_prepare_cb)(framebuffer_t *fb);
typedef void (*effect_release_cb)(void);
typedef esp_err_t (*effect_run_cb)(framebuffer_t *fb);

typedef struct
{
    char name[32];
    effect_prepare_cb prepare;
    // Frees the resources allocated by prepare(). Called when another effect
    // takes over; may be NULL.
    effect_release_cb release;
    effect_run_cb run;
    effect_param_t *params;
    size_t params_count;
} effect_descriptor_t;

// Upper bound of parameters of a single effect, used to keep value arrays on the stack
#define EFFECT_PARAMS_MAX 8

////////////////////////////////////////////////////////////////////////////////

extern const effect_descriptor_t effects[];

extern const size_t effects_count;

esp_err_t effects_reset();

esp_err_t effect_param_set(size_t effect, size_t param, uint8_t value);

// Applies a complete parameter set at once: validates everything first, stores the
// changed values in one NVS transaction and restarts the effect only once.
esp_err_t effect_params_set(size_t effect, const uint8_t *values, size_t count);

esp_err_t effects_init();

#endif /* EVLAMP_EFFECT_H_ */
