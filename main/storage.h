#ifndef __STORAGE_H__
#define __STORAGE_H__

#include "common.h"

#include <stdio.h>

#define STORAGE_MOUNT_POINT "/storage"
#define GIF_STORAGE_DIR     STORAGE_MOUNT_POINT "/gifs"
#define GIF_SEED_MARKER     GIF_STORAGE_DIR "/.seeded"
#define GIF_MAX_FILES       16
#define GIF_MAX_FILE_SIZE   (64 * 1024)
#define GIF_MAX_NAME_LEN    32
#define GIF_MAX_DIM         128

typedef struct
{
    char name[GIF_MAX_NAME_LEN + 1];
    size_t size;
} gif_file_info_t;

esp_err_t storage_init(void);

bool storage_gif_valid_name(const char *name);

size_t storage_gifs_list(gif_file_info_t *out, size_t max_count);

esp_err_t storage_gif_read(const char *name, uint8_t **out_data, size_t *out_size);

esp_err_t storage_gif_save(const char *name, const uint8_t *data, size_t size);

// Streaming upload: open the temp file, feed the body in chunks, then either commit
// (rename to the slot name) or abort (drop the temp file). One upload at a time.
esp_err_t storage_gif_upload_open(const char *name);

esp_err_t storage_gif_upload_write(const void *data, size_t len);

// Temporary file opened for reading, for validating what has just been written.
FILE *storage_gif_upload_reader(void);

esp_err_t storage_gif_upload_commit(void);

void storage_gif_upload_abort(void);

esp_err_t storage_gif_delete(const char *name);

bool storage_gifs_seed_pending(void);

void storage_gifs_seed_done(void);

void storage_gif_slot_name(unsigned slot, char *buf, size_t buf_size);

int storage_gif_free_slot(void);

#endif /* __STORAGE_H__ */
