#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define OTA_BOARD "deepstoa-v1.1"
#define OTA_CHIP "esp32s3"
#define OTA_TRANSPORT_URL_MAX 512
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    char version[32];
    char url[OTA_TRANSPORT_URL_MAX];
    uint32_t size;
    uint8_t sha256[32];
    char changelog[512];
    char date[16];
    int min_battery;
    bool mandatory;
} ota_transport_manifest_t;

typedef void (*ota_transport_progress_cb_t)(int percent, bool verifying, void *user_data);

bool ota_transport_version_parse(const char *text, unsigned parts[3]);
int ota_transport_version_compare(const char *a, const char *b);
bool ota_transport_manifest_parse(const char *json, ota_transport_manifest_t *out);
esp_err_t ota_transport_manifest_fetch(const char *url, ota_transport_manifest_t *out);
// Returns only after validating SHA256, validating the ESP image, and selecting
// the inactive slot for boot. Does not restart the device.
esp_err_t ota_transport_download(const ota_transport_manifest_t *manifest,
                                 ota_transport_progress_cb_t progress, void *user_data);
#ifdef __cplusplus
}
#endif
