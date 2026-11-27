#pragma once
#include <stdbool.h>
#include "flash_control.h"

#ifndef APP_DATA_ROOT
#define APP_DATA_ROOT "/sdcard/.deepstoa"
#endif
#ifdef __cplusplus
extern "C" {
#endif
// Creates app root and optionally one child directory. Requires mounted SD.
bool app_storage_ensure_dir(const char *app, const char *child);
// Publish a complete temporary file, including FAT filesystems which cannot
// rename over an existing destination. A backup remains recoverable on failure.
bool app_storage_replace_file(const char *temp, const char *path);
// FlashDB-compatible blobs backed by APP_DATA_ROOT/app/.state/key.bin.
// Legacy FlashDB is read-only and lazily copied on first read. Empty files are
// deletion tombstones, preventing deleted legacy values from reappearing.
size_t app_storage_get_blob(const char *app, const char *key, fdb_blob_t blob);
fdb_err_t app_storage_set_blob(const char *app, const char *key, fdb_blob_t blob);
fdb_err_t app_storage_del(const char *app, const char *key);
// Factory reset only: clear .state files; preserve SD books/music/deck sources.
bool app_storage_reset_state(void);
#ifdef __cplusplus
}
#endif
