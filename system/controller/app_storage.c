#include "app_storage.h"
#include "fs_control.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <dirent.h>
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
static SemaphoreHandle_t storage_mutex;
static portMUX_TYPE mutex_guard = portMUX_INITIALIZER_UNLOCKED;
static bool storage_lock(void)
{
    portENTER_CRITICAL(&mutex_guard);
    SemaphoreHandle_t lock = storage_mutex;
    portEXIT_CRITICAL(&mutex_guard);
    if (!lock) {
        SemaphoreHandle_t candidate = xSemaphoreCreateRecursiveMutex();
        if (!candidate) return false;
        portENTER_CRITICAL(&mutex_guard);
        if (!storage_mutex) { storage_mutex = candidate; candidate = NULL; }
        lock = storage_mutex;
        portEXIT_CRITICAL(&mutex_guard);
        if (candidate) vSemaphoreDelete(candidate);
    }
    return xSemaphoreTakeRecursive(lock, portMAX_DELAY) == pdTRUE;
}
static void storage_unlock(void) { xSemaphoreGiveRecursive(storage_mutex); }
#else
static bool storage_lock(void) { return true; }
static void storage_unlock(void) {}
#endif

static bool valid_name(const char *name)
{
    if (!name || !*name || strlen(name) > 64 || !strcmp(name, ".") || !strcmp(name, "..")) return false;
    for (const unsigned char *p = (const unsigned char *)name; *p; ++p)
        if (!isalnum(*p) && *p != '_' && *p != '-' && *p != '.') return false;
    return true;
}

static bool directory(const char *path)
{
    struct stat st;
    return mkdir(path, 0775) == 0 ||
        (errno == EEXIST && stat(path, &st) == 0 && S_ISDIR(st.st_mode));
}

bool app_storage_ensure_dir(const char *app, const char *child)
{
    if (!fs_control_is_mounted() || !valid_name(app) ||
        (child && !valid_name(child))) return false;
    char path[192];
    if (!directory(APP_DATA_ROOT)) return false;
    snprintf(path, sizeof(path), APP_DATA_ROOT "/%s", app);
    if (!directory(path)) return false;
    if (!child) return true;
    snprintf(path, sizeof(path), APP_DATA_ROOT "/%s/%s", app, child);
    return directory(path);
}

static bool blob_path(const char *app, const char *key, char *path, size_t size)
{
    if (!valid_name(app) || !valid_name(key)) return false;
    int n = snprintf(path, size, APP_DATA_ROOT "/%s/.state/%s.bin", app, key);
    return n > 0 && (size_t)n < size;
}

bool app_storage_replace_file(const char *temp, const char *path)
{
    char backup[544];
    if (!temp || !path || strncmp(path, APP_DATA_ROOT "/", strlen(APP_DATA_ROOT "/")) ||
        strlen(path) + 5 >= sizeof(backup)) return false;
    snprintf(backup, sizeof(backup), "%s.bak", path);
    if (rename(temp, path) == 0) { unlink(backup); return true; }
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return false;
    if (unlink(backup) != 0 && errno != ENOENT) return false;
    if (rename(path, backup) != 0) return false;
    if (rename(temp, path) != 0) { rename(backup, path); return false; }
    unlink(backup);
    return true;
}

static fdb_err_t set_blob(const char *app, const char *key, fdb_blob_t blob)
{
    char path[224], temp[232];
    if (!blob || (blob->size && !blob->buf) ||
        !blob_path(app, key, path, sizeof(path)) ||
        !app_storage_ensure_dir(app, ".state")) return FDB_WRITE_ERR;
    snprintf(temp, sizeof(temp), "%s.tmp", path);
    FILE *file = fopen(temp, "wb");
    if (!file) return FDB_WRITE_ERR;
    bool ok = !blob->size || fwrite(blob->buf, 1, blob->size, file) == blob->size;
    if (fflush(file) != 0) ok = false;
    if (fsync(fileno(file)) != 0) ok = false;
    if (fclose(file) != 0) ok = false;
    if (!ok || !app_storage_replace_file(temp, path)) { unlink(temp); return FDB_WRITE_ERR; }
    return FDB_NO_ERR;
}

static size_t get_blob(const char *app, const char *key, fdb_blob_t blob)
{
    char path[224];
    if (!blob) return 0;
    blob->saved.len = 0;
    if (!fs_control_is_mounted() || !blob_path(app, key, path, sizeof(path))) return 0;
    FILE *file = fopen(path, "rb");
    if (!file && errno == ENOENT) {
        char backup[232];
        snprintf(backup, sizeof(backup), "%s.bak", path);
        if (rename(backup, path) == 0) file = fopen(path, "rb");
    }
    if (file) {
        struct stat st;
        size_t read = 0;
        if (fstat(fileno(file), &st) == 0 && st.st_size >= 0) {
            blob->saved.len = st.st_size;
            size_t n = blob->size < blob->saved.len ? blob->size : blob->saved.len;
            if (n && blob->buf) read = fread(blob->buf, 1, n, file);
        }
        fclose(file);
        return read;
    }
    if (errno != ENOENT) return 0;
    struct fdb_blob legacy;
    fdb_kv_get_blob(&g_kvdb, key, fdb_blob_make(&legacy, NULL, 0));
    if (!legacy.saved.len || legacy.saved.len > 4 * 1024 * 1024) return 0;
    size_t len = legacy.saved.len;
    void *data = malloc(len);
    if (!data) return 0;
    bool ok = fdb_kv_get_blob(&g_kvdb, key, fdb_blob_make(&legacy, data, len)) == len &&
        app_storage_set_blob(app, key, &legacy) == FDB_NO_ERR;
    size_t n = 0;
    if (ok) {
        blob->saved.len = len;
        n = blob->buf ? (blob->size < len ? blob->size : len) : 0;
        if (n) memcpy(blob->buf, data, n);
    }
    free(data);
    return n;
}

fdb_err_t app_storage_del(const char *app, const char *key)
{
    struct fdb_blob empty;
    return app_storage_set_blob(app, key, fdb_blob_make(&empty, NULL, 0));
}

fdb_err_t app_storage_set_blob(const char *app, const char *key, fdb_blob_t blob)
{
    if (!storage_lock()) return FDB_WRITE_ERR;
    fdb_err_t result = set_blob(app, key, blob);
    storage_unlock();
    return result;
}

size_t app_storage_get_blob(const char *app, const char *key, fdb_blob_t blob)
{
    if (!storage_lock()) { if (blob) blob->saved.len = 0; return 0; }
    size_t result = get_blob(app, key, blob);
    storage_unlock();
    return result;
}

bool app_storage_reset_state(void)
{
    if (!fs_control_is_mounted()) return true;
    DIR *root = opendir(APP_DATA_ROOT);
    if (!root) return errno == ENOENT;
    bool ok = true;
    struct dirent *app;
    while ((app = readdir(root)) != NULL) {
        if (!valid_name(app->d_name)) continue;
        char directory_path[192];
        snprintf(directory_path, sizeof(directory_path), APP_DATA_ROOT "/%.64s/.state", app->d_name);
        DIR *state = opendir(directory_path);
        if (!state) continue;
        struct dirent *entry;
        while ((entry = readdir(state)) != NULL) {
            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
            char path[512];
            int n = snprintf(path, sizeof(path), "%s/%s", directory_path, entry->d_name);
            if (n < 0 || (size_t)n >= sizeof(path) || unlink(path) != 0) ok = false;
        }
        closedir(state);
    }
    closedir(root);
    return ok;
}
