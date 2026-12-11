#include "effect.h"
#include <nvs.h>
#include "settings.h"
#include "surface.h"
#include "lib8tion.h"

////////////////////////////////////////////////////////////////////////////////

#include "effects/crazybees.h"
#include "effects/dna.h"
#include "effects/fire.h"
#include "effects/lamp.h"
#include "effects/lava.h"
#include "effects/matrix.h"
#include "effects/plasma_waves.h"
#include "effects/rain.h"
#include "effects/rainbow.h"
#include "effects/rays.h"
#include "effects/sparkles.h"
#include "effects/waterfall.h"
#include "effects/metaballs.h"
#include "effects/water.h"
#include "effects/holiday.h"
#include "effects/hoop.h"
#include "effects/twister.h"
#include "effects/flower.h"
#include "effects/polar_lights.h"
#include "effects/gif.h"
#include "effects/relax.h"
#include "effects/wheel.h"
#include "effects/peacock.h"
#include "effects/diagonals.h"
#include "effects/whirls.h"
#include "effects/sun.h"
#include "effects/spaceships.h"
#include "effects/fireflies.h"
#include "effects/tunnel.h"
#include "effects/dunes.h"
#include "effects/octopus.h"
#include "effects/nuclear.h"
#include "effects/tor3d.h"
#include "effects/tvstatic.h"
#include "effects/warp.h"
#include "effects/radar.h"

const effect_descriptor_t effects[] = {
    DESCR_EFFECT_LAMP,
    DESCR_EFFECT_FIRE,
    DESCR_EFFECT_SPARKLES,
    DESCR_EFFECT_LAVA,
    DESCR_EFFECT_WATERFALL,
    DESCR_EFFECT_PLASMA_WAVES,
    DESCR_EFFECT_DNA,
    DESCR_EFFECT_MATRIX,
    DESCR_EFFECT_CRAZYBEES,
    DESCR_EFFECT_RAIN,
    DESCR_EFFECT_RAINBOW,
    DESCR_EFFECT_RAYS,
    DESCR_EFFECT_METABALLS,
    DESCR_EFFECT_WATER,
    DESCR_EFFECT_HOLIDAY,
    DESCR_EFFECT_HOOP,
    DESCR_EFFECT_TWISTER,
    DESCR_EFFECT_FLOWER,
    DESCR_EFFECT_POLAR_LIGHTS,
    DESCR_EFFECT_GIF,
    DESCR_EFFECT_RELAX,
    DESCR_EFFECT_WHEEL,
    DESCR_EFFECT_PEACOCK,
    DESCR_EFFECT_DIAGONALS,
    DESCR_EFFECT_WHIRLS,
    DESCR_EFFECT_SUN,
    DESCR_EFFECT_SPACESHIPS,
    DESCR_EFFECT_FIREFLIES,
    DESCR_EFFECT_TUNNEL,
    DESCR_EFFECT_DUNES,
    DESCR_EFFECT_OCTOPUS,
    DESCR_EFFECT_NUCLEAR,
    DESCR_EFFECT_TOR3D,
    DESCR_EFFECT_TVSTATIC,
    DESCR_EFFECT_WARP,
    DESCR_EFFECT_RADAR,
};

const size_t effects_count = sizeof(effects) / sizeof(effect_descriptor_t);

#define PARAM(effect, param) effects[(effect)].params[(param)]

////////////////////////////////////////////////////////////////////////////////

static const char *STORAGE_PARAMS_NAME = "effects";
static const char *NVS_KEY_FMT = "e%04x:p%04x";

esp_err_t effects_reset()
{
    // FIXME not effective
    for (size_t e = 0; e < effects_count; e++)
    {
        uint8_t values[EFFECT_PARAMS_MAX];
        for (size_t p = 0; p < effects[e].params_count; p++)
            values[p] = PARAM(e, p).def;

        CHECK_LOGE(effect_params_set(e, values, effects[e].params_count),
                "Could not reset parameters of '%s'", effects[e].name);
    }

    ESP_LOGW(TAG, "Effect parameters have been reset to defaults");

    return ESP_OK;
}

esp_err_t effect_params_set(size_t effect, const uint8_t *values, size_t count)
{
    CHECK_ARG(values && effect < effects_count && count == effects[effect].params_count);

    // The whole set is checked before anything is stored or the effect is restarted,
    // so a bad value never leaves the parameters half-applied.
    for (size_t p = 0; p < count; p++)
        CHECK_ARG(values[p] >= PARAM(effect, p).min && values[p] <= PARAM(effect, p).max);

    bool changed = false;
    for (size_t p = 0; p < count; p++)
        if (PARAM(effect, p).value != values[p])
        {
            changed = true;
            break;
        }

    if (!changed)
        return ESP_OK;

    nvs_handle_t nvs;
    CHECK_LOGE(nvs_open(STORAGE_PARAMS_NAME, NVS_READWRITE, &nvs),
            "Could not open NVS storage '%s'", STORAGE_PARAMS_NAME);

    char key[NVS_KEY_NAME_MAX_SIZE];
    esp_err_t err = ESP_OK;

    for (size_t p = 0; p < count; p++)
    {
        if (PARAM(effect, p).value == values[p])
            continue;

        snprintf(key, sizeof(key), NVS_KEY_FMT, effect, p);
        err = nvs_set_u8(nvs, key, values[p]);
        if (err != ESP_OK)
        {
            // Put back what has already been stored to keep the set consistent
            for (size_t q = 0; q < count; q++)
            {
                if (PARAM(effect, q).value == values[q])
                    continue;

                snprintf(key, sizeof(key), NVS_KEY_FMT, effect, q);
                nvs_set_u8(nvs, key, PARAM(effect, q).value);
            }
            break;
        }
    }
    nvs_close(nvs);

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Could not store parameters of '%s': %s", effects[effect].name, esp_err_to_name(err));
        return err;
    }

    for (size_t p = 0; p < count; p++)
    {
        if (PARAM(effect, p).value == values[p])
            continue;

        ESP_LOGI(TAG, "'%s':'%s' = %d", effects[effect].name, PARAM(effect, p).name, values[p]);
        PARAM(effect, p).value = values[p];
    }

    if (effect == vol_settings.effect)
        CHECK_LOGE(surface_prepare_effect(effect), "Could not prepare effect");

    return ESP_OK;
}

esp_err_t effect_param_set(size_t effect, size_t param, uint8_t value)
{
    CHECK_ARG(effect < effects_count && param < effects[effect].params_count);

    uint8_t values[EFFECT_PARAMS_MAX];
    for (size_t p = 0; p < effects[effect].params_count; p++)
        values[p] = PARAM(effect, p).value;
    values[param] = value;

    return effect_params_set(effect, values, effects[effect].params_count);
}

static esp_err_t effect_params_load()
{
    char key[NVS_KEY_NAME_MAX_SIZE];
    uint8_t val;

    nvs_handle_t nvs;
    CHECK_LOGE(nvs_open(STORAGE_PARAMS_NAME, NVS_READWRITE, &nvs),
            "Could not open NVS storage '%s'", STORAGE_PARAMS_NAME);

    // read effect params
    for (size_t e = 0; e < effects_count; e++)
    {
        ESP_LOGI(TAG, "Effect %d: '%s'", e, effects[e].name);
        for (size_t p = 0; p < effects[e].params_count; p++)
        {
            snprintf(key, sizeof(key), NVS_KEY_FMT, e, p);

            val = PARAM(e, p).def;
            esp_err_t res = nvs_get_u8(nvs, key, &val);
            if (res == ESP_ERR_NVS_NOT_FOUND || val < PARAM(e, p).min || val > PARAM(e, p).max)
            {
                val = PARAM(e, p).def;
                nvs_set_u8(nvs, key, val);
            }
            PARAM(e, p).value = val;

            ESP_LOGI(TAG, "    %s: %d (min %d, max %d, def %d)",
                    PARAM(e, p).name, PARAM(e, p).value, PARAM(e, p).min, PARAM(e, p).max, PARAM(e, p).def);
        }
    }
    nvs_close(nvs);

    ESP_LOGI(TAG, "Effect parameters loaded");

    return ESP_OK;
}

esp_err_t effects_init()
{
    esp_err_t res = effect_params_load();
    if (res != ESP_OK)
        res = effects_reset();

    random16_set_seed(esp_cpu_get_cycle_count() & 0xffff);

    return res;
}
