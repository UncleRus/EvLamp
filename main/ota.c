#include "ota.h"
#include "config.h"
#include "surface.h"
#include "warning_image.h"

#include <esp_app_format.h>
#include <esp_ota_ops.h>
#include <esp_timer.h>

#define OTA_CHUNK_SIZE      4096
#define OTA_RESTART_DELAY_US (2 * 1000 * 1000)

// The image header and the application description are the first thing in the
// image, so they arrive with the first chunk and can be checked before the
// flash is touched.
#define OTA_PREFIX_SIZE (sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t))

static void resume_animation(void)
{
    esp_err_t err = surface_resume();
    if (err != ESP_OK)
        ESP_LOGW(TAG, "Could not resume the animation: %s", esp_err_to_name(err));
}

static void restart_timer_cb(void *arg)
{
    esp_restart();
}

bool ota_supported(void)
{
    return esp_ota_get_next_update_partition(NULL) != NULL;
}

// The device has two application slots, and the update always goes to the one
// that is not running. Anything that is not a bootable EvLamp image for this
// chip is rejected before a single byte is written to flash.
static bool prefix_is_valid(const uint8_t *prefix)
{
    const esp_image_header_t *hdr = (const esp_image_header_t *) prefix;
    if (hdr->magic != ESP_IMAGE_HEADER_MAGIC)
        return false;

    if (hdr->chip_id != (esp_chip_id_t) CONFIG_IDF_FIRMWARE_CHIP_ID)
        return false;

    const esp_app_desc_t *desc = (const esp_app_desc_t *) (prefix + sizeof(esp_image_header_t)
                                 + sizeof(esp_image_segment_header_t));

    return desc->magic_word == ESP_APP_DESC_MAGIC_WORD
           && !strncmp(desc->project_name, APP_NAME, sizeof(desc->project_name));
}

esp_err_t ota_upload(httpd_req_t *req, const char **msg)
{
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (!part)
    {
        *msg = "Firmware update is not supported by this build";
        return ESP_ERR_NOT_SUPPORTED;
    }

    if (req->content_len <= 0)
    {
        *msg = "Empty request body";
        return ESP_ERR_INVALID_ARG;
    }

    if ((size_t) req->content_len > part->size)
    {
        *msg = "Firmware is larger than the application slot";
        return ESP_ERR_INVALID_SIZE;
    }

    // The renderer cannot keep up with the HTTP server while the flash is
    // erased and written, so the animation is replaced with a static sign before
    // esp_ota_begin() starts erasing. A failure here must not kill the upload.
    esp_err_t show_err = surface_show_pattern(warning_icon, 16, 16);
    if (show_err != ESP_OK)
        ESP_LOGW(TAG, "Could not draw the update sign: %s", esp_err_to_name(show_err));

    esp_ota_handle_t handle = 0;
    esp_err_t err = esp_ota_begin(part, req->content_len, &handle);
    if (err != ESP_OK)
    {
        *msg = "Could not start the firmware update";
        return err;
    }

    uint8_t *chunk = malloc(OTA_CHUNK_SIZE);
    if (!chunk)
    {
        esp_ota_abort(handle);
        *msg = "Not enough memory for the upload buffer";
        return ESP_ERR_NO_MEM;
    }

    size_t received = 0;    // total body bytes read from the socket
    size_t have = 0;        // bytes currently sitting in chunk
    bool checked = false;

    while (received < (size_t) req->content_len)
    {
        // Until the image header has been checked, the received bytes stay in
        // the buffer: esp_ota_write() must not see them before the check.
        size_t left = (size_t) req->content_len - received;
        if (left > OTA_CHUNK_SIZE - have)
            left = OTA_CHUNK_SIZE - have;

        int r = httpd_req_recv(req, (char *) chunk + have, left);
        if (r == HTTPD_SOCK_ERR_TIMEOUT)
            continue;
        if (r <= 0)
        {
            err = ESP_FAIL;
            *msg = "Failed to receive the request body";
            goto fail;
        }

        received += (size_t) r;
        have += (size_t) r;

        if (!checked)
        {
            if (have < OTA_PREFIX_SIZE)
                continue;

            if (!prefix_is_valid(chunk))
            {
                err = ESP_ERR_INVALID_ARG;
                *msg = "This is not an EvLamp firmware image for this chip";
                goto fail;
            }
            checked = true;
        }

        err = esp_ota_write(handle, chunk, have);
        if (err != ESP_OK)
        {
            *msg = "Failed to write the firmware";
            goto fail;
        }
        have = 0;
    }

    free(chunk);
    chunk = NULL;

    if (!checked || have > 0)
    {
        err = ESP_ERR_INVALID_ARG;
        *msg = "The file is too short to be a firmware image";
        goto fail;
    }

    err = esp_ota_end(handle);
    if (err != ESP_OK)
    {
        *msg = err == ESP_ERR_OTA_VALIDATE_FAILED ? "The image was rejected by the bootloader"
               : "Failed to finish the firmware update";
        goto out;
    }

    err = esp_ota_set_boot_partition(part);
    if (err != ESP_OK)
        *msg = "Could not switch the boot partition";
    else
    {
        // Give the HTTP response a chance to leave the device before rebooting
        const esp_timer_create_args_t targs =
        {
            .callback = restart_timer_cb,
            .name = "ota_restart",
        };
        esp_timer_handle_t timer;
        if (esp_timer_create(&targs, &timer) == ESP_OK)
            esp_timer_start_once(timer, OTA_RESTART_DELAY_US);
    }

out:
    resume_animation();

    return err;

fail:
    free(chunk);
    esp_ota_abort(handle);
    resume_animation();

    return err;
}
