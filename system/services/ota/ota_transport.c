#include "ota_transport.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <inttypes.h>
#include <math.h>
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "mbedtls/sha256.h"

static const char *TAG = "ota_transport";
#define MANIFEST_MAX 4096
#define DOWNLOAD_BUFFER 4096
#define HTTP_TIMEOUT_MS 30000
#define READ_TIMEOUT_ATTEMPTS 3

/* A receive timeout is not EOF or a broken TLS session. IDF preserves the
 * parser/stream state for -ESP_ERR_HTTP_EAGAIN, so retry that read in place.
 * Other negative returns and premature EOF must still fail closed. */
static int read_with_timeout_retry(esp_http_client_handle_t client, char *buffer, int size)
{
    for (unsigned attempt = 0; attempt < READ_TIMEOUT_ATTEMPTS; ++attempt) {
        int count = esp_http_client_read(client, buffer, size);
        if (count != -ESP_ERR_HTTP_EAGAIN) return count;
        ESP_LOGW(TAG, "No download data yet (read timeout %u/%u)",
                 attempt + 1, READ_TIMEOUT_ATTEMPTS);
    }
    return -ESP_ERR_HTTP_EAGAIN;
}

bool ota_transport_version_parse(const char *text, unsigned parts[3])
{
    if (!text || !*text) return false;
    const char *p = text;
    for (int i = 0; i < 3; ++i) {
        if (!isdigit((unsigned char)*p)) return false;
        unsigned value = 0;
        do {
            unsigned digit = (unsigned)(*p++ - '0');
            if (value > (65535U - digit) / 10U) return false;
            value = value * 10U + digit;
        } while (isdigit((unsigned char)*p));
        parts[i] = value;
        if (i < 2) { if (*p++ != '.') return false; }
        else if (*p) return false;
    }
    return true;
}

int ota_transport_version_compare(const char *a, const char *b)
{
    unsigned av[3], bv[3];
    if (!ota_transport_version_parse(a, av) || !ota_transport_version_parse(b, bv)) return 0;
    for (int i = 0; i < 3; ++i)
        if (av[i] != bv[i]) return av[i] > bv[i] ? 1 : -1;
    return 0;
}

static const char *json_string(const cJSON *root, const char *name)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, name);
    return cJSON_IsString(item) ? item->valuestring : NULL;
}

static int hex_digit(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

bool ota_transport_manifest_parse(const char *json, ota_transport_manifest_t *out)
{
    if (!json || !out) return false;
    cJSON *root = cJSON_ParseWithOpts(json, NULL, true);
    if (!root) return false;
    ota_transport_manifest_t result = {0};
    const char *version = json_string(root, "version");
    const char *url = json_string(root, "url");
    const char *board = json_string(root, "board");
    const char *chip = json_string(root, "chip");
    const char *hash = json_string(root, "sha256");
    const char *project = json_string(root, "project");
    const cJSON *project_item = cJSON_GetObjectItemCaseSensitive(root, "project");
    const cJSON *size = cJSON_GetObjectItemCaseSensitive(root, "size");
    unsigned parts[3];
    bool valid = version && strlen(version) < sizeof(result.version) && ota_transport_version_parse(version, parts) &&
        url && strlen(url) < sizeof(result.url) && strncmp(url, "https://", 8) == 0 && strlen(url) > 8 &&
        board && strcmp(board, OTA_BOARD) == 0 && chip && strcmp(chip, OTA_CHIP) == 0 &&
        hash && strlen(hash) == 64 && cJSON_IsNumber(size) && isfinite(size->valuedouble) &&
        size->valuedouble >= 288 && size->valuedouble <= 0x300000 &&
        size->valuedouble == floor(size->valuedouble) &&
        (!project_item || (project && strcmp(project, esp_app_get_description()->project_name) == 0));
    if (valid) {
        for (int i = 0; i < 32; ++i) {
            int hi = hex_digit(hash[i * 2]), lo = hex_digit(hash[i * 2 + 1]);
            if (hi < 0 || lo < 0) { valid = false; break; }
            result.sha256[i] = (uint8_t)((hi << 4) | lo);
        }
    }
    if (valid) {
        strcpy(result.version, version);
        strcpy(result.url, url);
        result.size = (uint32_t)size->valuedouble;
        const char *changelog = json_string(root, "changelog");
        const char *date = json_string(root, "date");
        snprintf(result.changelog, sizeof(result.changelog), "%s", changelog ? changelog : "");
        snprintf(result.date, sizeof(result.date), "%s", date ? date : "");
        result.mandatory = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "mandatory"));
        const cJSON *battery = cJSON_GetObjectItemCaseSensitive(root, "min_battery");
        if (battery && (!cJSON_IsNumber(battery) || !isfinite(battery->valuedouble) ||
            battery->valuedouble < 0 || battery->valuedouble > 100 ||
            floor(battery->valuedouble) != battery->valuedouble)) valid = false;
        result.min_battery = battery && cJSON_IsNumber(battery) ? battery->valueint : 30;
    }
    if (valid) {
        *out = result;
    }
    cJSON_Delete(root);
    return valid;
}

// Authentication is intentionally isolated here. Public assets need no token.
// A future private-repo adapter must also handle the asset API and redirects.
static esp_http_client_handle_t open_download(const char *url)
{
    if (!url || strncmp(url, "https://", 8) != 0) return NULL;
    esp_http_client_config_t cfg = {
        .url = url, .timeout_ms = HTTP_TIMEOUT_MS, .buffer_size = 4096,
        .buffer_size_tx = 1024, .crt_bundle_attach = esp_crt_bundle_attach,
        .disable_auto_redirect = true, .user_agent = "DeepStoa-OTA/1",
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return NULL;
    for (int redirect = 0; redirect <= 8; ++redirect) {
        /* Log only the authority, never signed Release URLs or query tokens. */
        char current_url[2048];
        if (esp_http_client_get_url(client, current_url, sizeof(current_url)) != ESP_OK) break;
        const char *authority = strstr(current_url, "://");
        authority = authority ? authority + 3 : current_url;
        size_t host_len = strcspn(authority, "/?#");
        const char *userinfo = memchr(authority, '@', host_len);
        if (userinfo) {
            host_len -= (size_t)(userinfo + 1 - authority);
            authority = userinfo + 1;
        }
        ESP_LOGI(TAG, "HTTPS connect host=%.*s hop=%d timeout=%dms",
                 (int)host_len, authority, redirect, HTTP_TIMEOUT_MS);
        int64_t connect_started = esp_timer_get_time();
        esp_err_t open_err = esp_http_client_open(client, 0);
        if (open_err != ESP_OK) {
            ESP_LOGE(TAG, "HTTPS open failed host=%.*s hop=%d ret=%d errno=%d elapsed=%" PRId64 "ms",
                     (int)host_len, authority, redirect, open_err,
                     esp_http_client_get_errno(client), (esp_timer_get_time() - connect_started) / 1000);
            break;
        }
        int64_t header_length = esp_http_client_fetch_headers(client);
        if (header_length < 0) {
            ESP_LOGE(TAG, "HTTPS response headers failed host=%.*s hop=%d ret=%" PRId64 " errno=%d",
                     (int)host_len, authority, redirect, header_length, esp_http_client_get_errno(client));
            break;
        }
        int status = esp_http_client_get_status_code(client);
        ESP_LOGI(TAG, "HTTP status=%d redirect=%d", status, redirect);
        if (status == 200) return client;
        if (redirect == 8 || (status != 301 && status != 302 && status != 303 && status != 307 && status != 308)) break;
        if (esp_http_client_set_redirection(client) != ESP_OK) break;
        char next_url[2048];
        if (esp_http_client_get_url(client, next_url, sizeof(next_url)) != ESP_OK ||
            strncmp(next_url, "https://", 8) != 0) break;
        esp_http_client_close(client);
    }
    esp_http_client_cleanup(client);
    return NULL;
}

esp_err_t ota_transport_manifest_fetch(const char *url, ota_transport_manifest_t *out)
{
    esp_http_client_handle_t client = open_download(url);
    if (!client) return ESP_FAIL;
    char *body = malloc(MANIFEST_MAX + 1);
    esp_err_t err = ESP_FAIL;
    if (body) {
        int count = 0;
        while (count <= MANIFEST_MAX) {
            int n = read_with_timeout_retry(client, body + count, MANIFEST_MAX + 1 - count);
            if (n < 0) {
                if (n == -ESP_ERR_HTTP_EAGAIN) err = ESP_ERR_TIMEOUT;
                break;
            }
            if (n == 0) {
                if (count <= MANIFEST_MAX && esp_http_client_is_complete_data_received(client)) {
                    body[count] = 0;
                    if (ota_transport_manifest_parse(body, out)) err = ESP_OK;
                    else {
                        ESP_LOGE(TAG, "Invalid manifest: version/project/board/chip/size/url/SHA256");
                        err = ESP_ERR_INVALID_ARG;
                    }
                }
                break;
            }
            count += n;
        }
        free(body);
    } else err = ESP_ERR_NO_MEM;
    esp_http_client_cleanup(client);
    return err;
}

esp_err_t ota_transport_download(const ota_transport_manifest_t *manifest,
                                 ota_transport_progress_cb_t progress_cb, void *user_data)
{
    if (!manifest || manifest->size < 288 || manifest->size > 0x300000 ||
        !memchr(manifest->url, 0, sizeof(manifest->url)) ||
        !memchr(manifest->version, 0, sizeof(manifest->version))) return ESP_ERR_INVALID_ARG;
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *target = esp_ota_get_next_update_partition(NULL);
    if (!running || !target || target->address == running->address || manifest->size > target->size)
        return ESP_ERR_INVALID_SIZE;
    ESP_LOGI(TAG, "write %s at 0x%" PRIx32 " (running=%s)", target->label, target->address, running->label);
    esp_http_client_handle_t client = open_download(manifest->url);
    if (!client) return ESP_FAIL;
    int64_t length = esp_http_client_get_content_length(client);
    if (length >= 0 && length != manifest->size) {
        ESP_LOGE(TAG, "Content-Length mismatch: %" PRId64 " vs %" PRIu32, length, manifest->size);
        esp_http_client_cleanup(client);
        return ESP_ERR_INVALID_SIZE;
    }
    uint8_t *buffer = malloc(DOWNLOAD_BUFFER);
    if (!buffer) { esp_http_client_cleanup(client); return ESP_ERR_NO_MEM; }
    mbedtls_sha256_context hash;
    mbedtls_sha256_init(&hash);
    esp_ota_handle_t handle = 0;
    bool begun = false, descriptor_checked = false;
    esp_err_t err = ESP_FAIL;
    uint32_t total = 0;
    unsigned header_len = 0;
    uint8_t header[32 + sizeof(esp_app_desc_t)];
    int last_progress = -1;
    int64_t started = esp_timer_get_time();
    if (mbedtls_sha256_starts(&hash, 0) != 0) goto done;
    while (true) {
        int count = read_with_timeout_retry(client, (char *)buffer, DOWNLOAD_BUFFER);
        if (count < 0) {
            ESP_LOGE(TAG, "download read failed: ret=%d bytes=%" PRIu32 "/%" PRIu32,
                     count, total, manifest->size);
            if (count == -ESP_ERR_HTTP_EAGAIN) err = ESP_ERR_TIMEOUT;
            goto done;
        }
        if (!count) break;
        if ((uint32_t)count > manifest->size - total) { err = ESP_ERR_INVALID_SIZE; goto done; }
        if (mbedtls_sha256_update(&hash, buffer, count) != 0) { err = ESP_FAIL; goto done; }
        unsigned prefix_copy = 0;
        if (!descriptor_checked) {
            unsigned needed = sizeof(header) - header_len;
            unsigned copy = (unsigned)count < needed ? (unsigned)count : needed;
            prefix_copy = copy;
            memcpy(header + header_len, buffer, copy);
            header_len += copy;
            if (header_len == sizeof(header)) {
                esp_app_desc_t desc;
                memcpy(&desc, header + 32, sizeof(desc));
                const esp_app_desc_t *current = esp_app_get_description();
                if (header[0] != 0xE9 || desc.magic_word != ESP_APP_DESC_MAGIC_WORD ||
                    !memchr(desc.version, 0, sizeof(desc.version)) ||
                    !memchr(desc.project_name, 0, sizeof(desc.project_name)) ||
                    strcmp(desc.version, manifest->version) != 0 ||
                    strcmp(desc.project_name, current->project_name) != 0) {
                    ESP_LOGE(TAG, "Image descriptor mismatch (project/version/magic)");
                    err = ESP_ERR_OTA_VALIDATE_FAILED;
                    goto done;
                }
                ESP_LOGI(TAG, "Image descriptor OK: %s v%s", desc.project_name, desc.version);
                descriptor_checked = true;
            }
            if (!descriptor_checked) { total += count; continue; }
        }
        // esp_ota_write validates the actual image chip ID as well as its header.
        if (!begun) {
            err = esp_ota_begin(target, manifest->size, &handle);
            if (err != ESP_OK) goto done;
            begun = true;
            err = esp_ota_write(handle, header, sizeof(header));
            if (err != ESP_OK) goto done;
        }
        if ((unsigned)count > prefix_copy) {
            err = esp_ota_write(handle, buffer + prefix_copy, (unsigned)count - prefix_copy);
            if (err != ESP_OK) goto done;
        }
        total += count;
        int progress = (int)(total * 100ULL / manifest->size);
        if (progress != last_progress) {
            if (progress / 5 != last_progress / 5 || last_progress < 0)
                ESP_LOGI(TAG, "download=%d%% bytes=%" PRIu32 "/%" PRIu32, progress, total, manifest->size);
            last_progress = progress;
            if (progress_cb) progress_cb(progress * 95 / 100, false, user_data);
        }
        // A successful write alone must not make an incomplete transfer succeed.
        err = ESP_FAIL;
    }
    if (!descriptor_checked || total != manifest->size || !esp_http_client_is_complete_data_received(client)) {
        ESP_LOGE(TAG, "Truncated or incomplete image (%" PRIu32 "/%" PRIu32 ")", total, manifest->size);
        err = ESP_ERR_INVALID_SIZE;
        goto done;
    }
    uint8_t digest[32];
    if (progress_cb) progress_cb(95, true, user_data);
    if (mbedtls_sha256_finish(&hash, digest) != 0) { err = ESP_FAIL; goto done; }
    if (memcmp(digest, manifest->sha256, sizeof(digest)) != 0) {
        ESP_LOGE(TAG, "SHA256 mismatch: boot partition unchanged");
        err = ESP_ERR_OTA_VALIDATE_FAILED;
        goto done;
    }
    ESP_LOGI(TAG, "SHA256 PASS");
    err = esp_ota_end(handle);
    begun = false; // esp_ota_end consumes the handle even on validation failure.
    if (err == ESP_OK) err = esp_ota_set_boot_partition(target);
    if (err == ESP_OK) {
        if (progress_cb) progress_cb(100, true, user_data);
        int64_t elapsed = esp_timer_get_time() - started;
        ESP_LOGI(TAG, "OTA READY: bytes=%" PRIu32 " elapsed=%" PRId64 "ms rate=%" PRId64 "B/s; type reboot",
                 total, elapsed / 1000, elapsed > 0 ? (int64_t)total * 1000000 / elapsed : 0);
    }
done:
    if (begun) esp_ota_abort(handle);
    mbedtls_sha256_free(&hash);
    free(buffer);
    esp_http_client_cleanup(client);
    return err;
}
