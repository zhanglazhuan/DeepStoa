#pragma once
#include "flash_control.h"
#define app_storage_get_blob(app, key, blob) fdb_kv_get_blob(&g_kvdb, key, blob)
#define app_storage_set_blob(app, key, blob) fdb_kv_set_blob(&g_kvdb, key, blob)
#define app_storage_del(app, key) fdb_kv_del(&g_kvdb, key)
