#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#define mkdir(path, mode) _mkdir(path)
#define fsync _commit
#endif
#define FLASH_CONTROL_H
struct fdb_kvdb { int unused; };
extern struct fdb_kvdb g_kvdb;
struct fdb_blob { void *buf; size_t size; struct { size_t len; } saved; };
typedef struct fdb_blob *fdb_blob_t;
typedef int fdb_err_t;
#define FDB_NO_ERR 0
#define FDB_WRITE_ERR 2
#define FDB_KV_NAME_ERR 5
#define FDB_SAVED_FULL 7
fdb_blob_t fdb_blob_make(struct fdb_blob *, const void *, size_t);
size_t fdb_kv_get_blob(struct fdb_kvdb *, const char *, fdb_blob_t);
