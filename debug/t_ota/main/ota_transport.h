#pragma once
// Keep the proven debug entry points while exercising the production core.
#include "../../../system/services/ota/ota_transport.h"
#define TEST_BOARD OTA_BOARD
#define TEST_CHIP OTA_CHIP
#define TEST_URL_MAX OTA_TRANSPORT_URL_MAX
typedef ota_transport_manifest_t test_manifest_t;
#define test_version_parse ota_transport_version_parse
#define test_version_compare ota_transport_version_compare
#define test_manifest_parse ota_transport_manifest_parse
#define test_manifest_fetch ota_transport_manifest_fetch
static inline esp_err_t test_ota_download(const test_manifest_t *manifest)
{
    return ota_transport_download(manifest, NULL, NULL);
}