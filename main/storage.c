#include "storage.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <esp_littlefs.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

static SemaphoreHandle_t storage_lock = NULL;
static bool mounted = false;

static FILE *upload_file = NULL;
static bool upload_active = false;
static char upload_name[GIF_MAX_NAME_LEN + 1];
static char upload_tmp_path[sizeof(GIF_STORAGE_DIR) + 16];
static size_t upload_size = 0;

static int cmp_gif_info(const void *a, const void *b)
{
    const gif_file_info_t *ga = (const gif_file_info_t *) a;
    const gif_file_info_t *gb = (const gif_file_info_t *) b;
    return strcmp(ga->name, gb->name);
}

static bool has_gif_ext(const char *name, size_t len)
{
    if (len < 5)
        return false;
    return tolower((unsigned char) name[len - 4]) == '.'
            && tolower((unsigned char) name[len - 3]) == 'g'
            && tolower((unsigned char) name[len - 2]) == 'i'
            && tolower((unsigned char) name[len - 1]) == 'f';
}

bool storage_gif_valid_name(const char *name)
{
    if (!name)
        return false;

    size_t len = strlen(name);
    if (len < 5 || len > GIF_MAX_NAME_LEN)
        return false;
    if (name[0] == '.' || !has_gif_ext(name, len))
        return false;

    for (size_t i = 0; i < len; i++)
    {
        unsigned char c = (unsigned char) name[i];
        if (!isalnum(c) && c != '.' && c != '_' && c != '-')
            return false;
    }

    return strstr(name, "..") == NULL;
}

static void build_path(char *buf, size_t buf_size, const char *name)
{
    snprintf(buf, buf_size, "%s/%.*s", GIF_STORAGE_DIR, GIF_MAX_NAME_LEN, name);
}

esp_err_t storage_init(void)
{
    if (!storage_lock)
    {
        storage_lock = xSemaphoreCreateMutex();
        if (!storage_lock)
        {
            ESP_LOGE(TAG, "Could not create storage mutex");
            return ESP_ERR_NO_MEM;
        }
    }

    esp_vfs_littlefs_conf_t conf = {
        .base_path = STORAGE_MOUNT_POINT,
        .partition_label = "storage",
        .format_if_mount_failed = true,
        .dont_mount = false,
    };

    esp_err_t err = esp_vfs_littlefs_register(&conf);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to mount LittleFS (%s)", esp_err_to_name(err));
        return err;
    }

    mounted = true;

    struct stat st;
    if (stat(GIF_STORAGE_DIR, &st) != 0)
    {
        if (mkdir(GIF_STORAGE_DIR, 0755) != 0 && errno != EEXIST)
        {
            ESP_LOGE(TAG, "Failed to create %s: errno %d", GIF_STORAGE_DIR, errno);
            return ESP_FAIL;
        }
    }

    size_t total = 0, used = 0;
    if (esp_littlefs_info("storage", &total, &used) == ESP_OK)
        ESP_LOGI(TAG, "LittleFS mounted: %u/%u bytes used", (unsigned) used, (unsigned) total);

    return ESP_OK;
}

static size_t list_unlocked(gif_file_info_t *out, size_t max_count)
{
    if (!mounted)
        return 0;

    DIR *dir = opendir(GIF_STORAGE_DIR);
    if (!dir)
        return 0;

    size_t count = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && count < max_count)
    {
        if (!storage_gif_valid_name(ent->d_name))
            continue;

        char path[sizeof(GIF_STORAGE_DIR) + GIF_MAX_NAME_LEN + 2];
        build_path(path, sizeof(path), ent->d_name);

        struct stat st;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
            continue;

        strlcpy(out[count].name, ent->d_name, sizeof(out[count].name));
        out[count].size = (size_t) st.st_size;
        count++;
    }
    closedir(dir);

    if (count > 1)
        qsort(out, count, sizeof(gif_file_info_t), cmp_gif_info);

    return count;
}

size_t storage_gifs_list(gif_file_info_t *out, size_t max_count)
{
    if (!mounted || !out || !max_count)
        return 0;

    xSemaphoreTake(storage_lock, portMAX_DELAY);
    size_t count = list_unlocked(out, max_count);
    xSemaphoreGive(storage_lock);
    return count;
}

esp_err_t storage_gif_read(const char *name, uint8_t **out_data, size_t *out_size)
{
    CHECK_ARG(out_data && out_size && storage_gif_valid_name(name));
    *out_data = NULL;
    *out_size = 0;

    if (!mounted)
        return ESP_ERR_INVALID_STATE;

    xSemaphoreTake(storage_lock, portMAX_DELAY);

    esp_err_t err = ESP_OK;
    char path[sizeof(GIF_STORAGE_DIR) + GIF_MAX_NAME_LEN + 2];
    build_path(path, sizeof(path), name);

    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
    {
        err = ESP_ERR_NOT_FOUND;
        goto exit;
    }
    if (st.st_size <= 0 || (size_t) st.st_size > GIF_MAX_FILE_SIZE)
    {
        err = ESP_ERR_INVALID_SIZE;
        goto exit;
    }

    uint8_t *buf = malloc((size_t) st.st_size);
    if (!buf)
    {
        err = ESP_ERR_NO_MEM;
        goto exit;
    }

    FILE *f = fopen(path, "rb");
    if (!f)
    {
        free(buf);
        err = ESP_FAIL;
        goto exit;
    }

    size_t n = fread(buf, 1, (size_t) st.st_size, f);
    fclose(f);

    if (n != (size_t) st.st_size)
    {
        free(buf);
        err = ESP_FAIL;
        goto exit;
    }

    *out_data = buf;
    *out_size = n;

exit:
    xSemaphoreGive(storage_lock);
    return err;
}

esp_err_t storage_gif_save(const char *name, const uint8_t *data, size_t size)
{
    CHECK_ARG(data && size > 0 && size <= GIF_MAX_FILE_SIZE && storage_gif_valid_name(name));

    esp_err_t err = storage_gif_upload_open(name);
    if (err != ESP_OK)
        return err;

    err = storage_gif_upload_write(data, size);
    if (err != ESP_OK)
    {
        storage_gif_upload_abort();
        return err;
    }

    return storage_gif_upload_commit();
}

esp_err_t storage_gif_upload_open(const char *name)
{
    CHECK_ARG(storage_gif_valid_name(name));

    if (!mounted)
        return ESP_ERR_INVALID_STATE;
    if (upload_active)
        return ESP_ERR_INVALID_STATE;

    esp_err_t err = ESP_OK;

    xSemaphoreTake(storage_lock, portMAX_DELAY);

    char path[sizeof(GIF_STORAGE_DIR) + GIF_MAX_NAME_LEN + 2];
    build_path(path, sizeof(path), name);

    struct stat st;
    if (stat(path, &st) != 0)
    {
        gif_file_info_t files[GIF_MAX_FILES];
        if (list_unlocked(files, GIF_MAX_FILES) >= GIF_MAX_FILES)
        {
            err = ESP_ERR_NO_MEM;
            goto exit;
        }
    }

    snprintf(upload_tmp_path, sizeof(upload_tmp_path), "%s/.upload.tmp", GIF_STORAGE_DIR);
    upload_file = fopen(upload_tmp_path, "wb");
    if (!upload_file)
    {
        ESP_LOGE(TAG, "Failed to open %s for writing: errno %d", upload_tmp_path, errno);
        err = ESP_FAIL;
        goto exit;
    }

    strlcpy(upload_name, name, sizeof(upload_name));
    upload_size = 0;
    upload_active = true;

exit:
    xSemaphoreGive(storage_lock);
    return err;
}

esp_err_t storage_gif_upload_write(const void *data, size_t len)
{
    if (!upload_file)
        return ESP_ERR_INVALID_STATE;

    if (!len)
        return ESP_OK;

    if (upload_size + len > GIF_MAX_FILE_SIZE)
        return ESP_ERR_INVALID_SIZE;

    size_t written = fwrite(data, 1, len, upload_file);
    if (written != len)
        return ESP_ERR_NO_MEM;

    upload_size += len;
    return ESP_OK;
}

FILE *storage_gif_upload_reader(void)
{
    if (!upload_active)
        return NULL;

    // LittleFS shows the real size of the file only once the writing
    // handle is closed, so the reader cannot be opened before that.
    if (upload_file)
    {
        int closed = fclose(upload_file);
        upload_file = NULL;
        if (closed != 0)
            return NULL;
    }

    return fopen(upload_tmp_path, "rb");
}

esp_err_t storage_gif_upload_commit(void)
{
    if (!upload_active)
        return ESP_ERR_INVALID_STATE;

    if (upload_file)
    {
        int closed = fclose(upload_file);
        upload_file = NULL;
        if (closed != 0)
        {
            storage_gif_upload_abort();
            ESP_LOGE(TAG, "Failed to write GIF '%s' (%u bytes)", upload_name, (unsigned) upload_size);
            return ESP_ERR_NO_MEM;
        }
    }

    xSemaphoreTake(storage_lock, portMAX_DELAY);

    char path[sizeof(GIF_STORAGE_DIR) + GIF_MAX_NAME_LEN + 2];
    build_path(path, sizeof(path), upload_name);

    unlink(path);
    esp_err_t err = ESP_OK;
    if (rename(upload_tmp_path, path) != 0)
    {
        unlink(upload_tmp_path);
        ESP_LOGE(TAG, "Failed to rename temp GIF to '%s': errno %d", upload_name, errno);
        err = ESP_FAIL;
    }
    else
        ESP_LOGI(TAG, "Saved GIF '%s' (%u bytes)", upload_name, (unsigned) upload_size);

    xSemaphoreGive(storage_lock);

    upload_active = false;
    return err;
}

void storage_gif_upload_abort(void)
{
    if (!upload_active)
        return;

    if (upload_file)
    {
        fclose(upload_file);
        upload_file = NULL;
    }

    unlink(upload_tmp_path);
    upload_active = false;
}

esp_err_t storage_gif_delete(const char *name)
{
    CHECK_ARG(storage_gif_valid_name(name));

    if (!mounted)
        return ESP_ERR_INVALID_STATE;

    xSemaphoreTake(storage_lock, portMAX_DELAY);

    char path[sizeof(GIF_STORAGE_DIR) + GIF_MAX_NAME_LEN + 2];
    build_path(path, sizeof(path), name);

    esp_err_t err = ESP_OK;
    if (unlink(path) != 0)
        err = (errno == ENOENT) ? ESP_ERR_NOT_FOUND : ESP_FAIL;
    else
        ESP_LOGI(TAG, "Deleted GIF '%s'", name);

    xSemaphoreGive(storage_lock);
    return err;
}

bool storage_gifs_seed_pending(void)
{
    if (!mounted)
        return false;

    xSemaphoreTake(storage_lock, portMAX_DELAY);
    struct stat st;
    bool pending = (stat(GIF_SEED_MARKER, &st) != 0);
    xSemaphoreGive(storage_lock);
    return pending;
}

void storage_gifs_seed_done(void)
{
    if (!mounted)
        return;

    xSemaphoreTake(storage_lock, portMAX_DELAY);
    FILE *f = fopen(GIF_SEED_MARKER, "wb");
    if (f)
        fclose(f);
    else
        ESP_LOGW(TAG, "Failed to create %s: errno %d", GIF_SEED_MARKER, errno);
    xSemaphoreGive(storage_lock);
}

void storage_gif_slot_name(unsigned slot, char *buf, size_t buf_size)
{
    snprintf(buf, buf_size, "g%02u.gif", slot % GIF_MAX_FILES);
}

static bool parse_slot_name(const char *name, unsigned *slot)
{
    if (strlen(name) != 7 || name[0] != 'g' || name[3] != '.')
        return false;
    if (!isdigit((unsigned char) name[1]) || !isdigit((unsigned char) name[2]))
        return false;
    if (strcmp(name + 3, ".gif") != 0)
        return false;

    *slot = (unsigned) (name[1] - '0') * 10 + (unsigned) (name[2] - '0');
    return *slot < GIF_MAX_FILES;
}

int storage_gif_free_slot(void)
{
    if (!mounted)
        return -1;

    gif_file_info_t files[GIF_MAX_FILES];
    xSemaphoreTake(storage_lock, portMAX_DELAY);
    size_t count = list_unlocked(files, GIF_MAX_FILES);
    xSemaphoreGive(storage_lock);

    bool used[GIF_MAX_FILES] = { false };
    for (size_t i = 0; i < count; i++)
    {
        unsigned slot;
        if (parse_slot_name(files[i].name, &slot))
            used[slot] = true;
    }

    for (unsigned slot = 0; slot < GIF_MAX_FILES; slot++)
    {
        if (!used[slot])
            return (int) slot;
    }

    return -1;
}
