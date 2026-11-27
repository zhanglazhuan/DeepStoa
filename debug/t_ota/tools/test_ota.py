"""Host tests for production OTA parsing/download decisions and release packaging.

HTTP, flash and mbedTLS are mocked; real SHA256/TLS/bootloader behavior requires
the documented device tests. Uses ESP-IDF's actual cJSON implementation.
"""
from pathlib import Path
import hashlib
import importlib.util
import json
import os
import struct
import subprocess
import tempfile

project = Path(__file__).resolve().parents[1]
idf = Path(os.environ.get("IDF_PATH", "C:/Espressif/frameworks/esp-idf-v5.5.3"))
cjson = idf / "components/json/cJSON"
mock = r'''
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <assert.h>
#include <string.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 1
#define ESP_ERR_INVALID_SIZE 2
#define ESP_ERR_OTA_VALIDATE_FAILED 3
#define ESP_ERR_INVALID_ARG 4
#define ESP_ERR_TIMEOUT 5
#define ESP_ERR_HTTP_EAGAIN 0x7007
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
typedef void *esp_http_client_handle_t;
typedef struct {
    const char *url; int timeout_ms, buffer_size, buffer_size_tx;
    esp_err_t (*crt_bundle_attach)(void *);
    bool disable_auto_redirect; const char *user_agent;
} esp_http_client_config_t;
esp_err_t esp_crt_bundle_attach(void *);
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *);
esp_err_t esp_http_client_open(esp_http_client_handle_t, int);
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t);
int esp_http_client_get_status_code(esp_http_client_handle_t);
esp_err_t esp_http_client_set_redirection(esp_http_client_handle_t);
esp_err_t esp_http_client_get_url(esp_http_client_handle_t, char *, int);
esp_err_t esp_http_client_close(esp_http_client_handle_t);
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t);
int esp_http_client_read(esp_http_client_handle_t, char *, int);
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t);
int64_t esp_http_client_get_content_length(esp_http_client_handle_t);
#define ESP_APP_DESC_MAGIC_WORD 0xabcd5432U
typedef struct { uint32_t magic_word, secure_version, reserved[2]; char version[32], project_name[32]; uint8_t rest[176]; } esp_app_desc_t;
typedef struct { uint32_t address, size; const char *label; } esp_partition_t;
typedef unsigned esp_ota_handle_t;
const esp_app_desc_t *esp_app_get_description(void);
const esp_partition_t *esp_ota_get_running_partition(void);
const esp_partition_t *esp_ota_get_next_update_partition(const void *);
esp_err_t esp_ota_begin(const esp_partition_t *, size_t, esp_ota_handle_t *);
esp_err_t esp_ota_write(esp_ota_handle_t, const void *, size_t);
esp_err_t esp_ota_end(esp_ota_handle_t);
esp_err_t esp_ota_abort(esp_ota_handle_t);
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *);
int64_t esp_timer_get_time(void);
typedef struct { size_t count; } mbedtls_sha256_context;
void mbedtls_sha256_init(mbedtls_sha256_context *);
void mbedtls_sha256_free(mbedtls_sha256_context *);
int mbedtls_sha256_starts(mbedtls_sha256_context *, int);
int mbedtls_sha256_update(mbedtls_sha256_context *, const unsigned char *, size_t);
int mbedtls_sha256_finish(mbedtls_sha256_context *, unsigned char *);
'''
harness = r'''
#include "ota_transport.c"
static uint8_t image[512], flashed[512];
static size_t pos, available, written, hashed;
static unsigned begins, ends, aborts, boots, redirects;
static int status = 200, remaining_redirects, fragment = 17, read_failure = -1;
static int timeout_at = -1, timeouts_left, timeout_returns;
static bool complete = true, chunked, http_redirect, end_ok = true;
static int reported_progress;
static bool verified_phase;
static const char *manifest_body;
static esp_partition_t run = {0x20000,0x300000,"ota_0"}, target = {0x320000,0x300000,"ota_1"};
static esp_app_desc_t current = {.magic_word=ESP_APP_DESC_MAGIC_WORD,.version="0.0.1",.project_name="deepstoa_t_ota"};
esp_err_t esp_crt_bundle_attach(void *ctx) { (void)ctx; return ESP_OK; }
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *cfg)
{ assert(cfg->crt_bundle_attach && cfg->disable_auto_redirect && cfg->timeout_ms==30000); return (void *)1; }
esp_err_t esp_http_client_open(esp_http_client_handle_t c,int n) { (void)c; (void)n; pos=0; return ESP_OK; }
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t c) { (void)c; return available; }
int esp_http_client_get_status_code(esp_http_client_handle_t c) { (void)c; return remaining_redirects ? 302 : status; }
esp_err_t esp_http_client_set_redirection(esp_http_client_handle_t c) { (void)c; --remaining_redirects; ++redirects; return ESP_OK; }
esp_err_t esp_http_client_get_url(esp_http_client_handle_t c,char *url,int n)
{ (void)c; snprintf(url,n,"%s://release-assets.test/file",http_redirect?"http":"https"); return ESP_OK; }
esp_err_t esp_http_client_close(esp_http_client_handle_t c) { (void)c; return ESP_OK; }
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t c) { (void)c; return ESP_OK; }
int64_t esp_http_client_get_content_length(esp_http_client_handle_t c) { (void)c; return chunked ? -1 : (int64_t)available; }
int esp_http_client_read(esp_http_client_handle_t c,char *out,int size)
{ (void)c;
  if(timeout_at>=0 && pos>=(unsigned)timeout_at && timeouts_left>0){--timeouts_left;++timeout_returns;return -ESP_ERR_HTTP_EAGAIN;}
  if(read_failure>=0 && pos>=(unsigned)read_failure) return -1;
  if(pos==available) return 0;
  size_t n=available-pos; if(n>(size_t)size)n=size; if(n>(size_t)fragment)n=fragment;
  memcpy(out,(manifest_body?(const uint8_t *)manifest_body:image)+pos,n); pos+=n; return (int)n; }
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t c) { (void)c; return complete && pos==available; }
const esp_app_desc_t *esp_app_get_description(void) { return &current; }
const esp_partition_t *esp_ota_get_running_partition(void) { return &run; }
const esp_partition_t *esp_ota_get_next_update_partition(const void *p) { (void)p; return &target; }
esp_err_t esp_ota_begin(const esp_partition_t *p,size_t size,esp_ota_handle_t *h)
{ assert(p==&target && size>=288 && size<=512); ++begins; *h=1; return ESP_OK; }
esp_err_t esp_ota_write(esp_ota_handle_t h,const void *data,size_t size)
{ assert(h==1 && written+size<=sizeof(flashed)); memcpy(flashed+written,data,size);written+=size;return ESP_OK; }
esp_err_t esp_ota_end(esp_ota_handle_t h) { assert(h==1);++ends;return end_ok?ESP_OK:ESP_ERR_OTA_VALIDATE_FAILED; }
esp_err_t esp_ota_abort(esp_ota_handle_t h) { assert(h==1);++aborts;return ESP_OK; }
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *p) { assert(p==&target);++boots;return ESP_OK; }
int64_t esp_timer_get_time(void) { static int64_t now;return now+=1000000; }
void mbedtls_sha256_init(mbedtls_sha256_context *h) { h->count=0; }
void mbedtls_sha256_free(mbedtls_sha256_context *h) { (void)h; }
int mbedtls_sha256_starts(mbedtls_sha256_context *h,int n) { (void)n;h->count=0;return 0; }
int mbedtls_sha256_update(mbedtls_sha256_context *h,const unsigned char *data,size_t size)
{ (void)data;h->count+=size;return 0; }
int mbedtls_sha256_finish(mbedtls_sha256_context *h,unsigned char *out) { hashed=h->count;memset(out,0xaa,32);return 0; }
static void reset(void) {
    pos=written=hashed=0; begins=ends=aborts=boots=redirects=0; available=512;
    status=200;remaining_redirects=0;fragment=17;read_failure=-1;
    timeout_at=-1;timeouts_left=timeout_returns=0;
    complete=true;chunked=http_redirect=false;end_ok=true;manifest_body=NULL;
    memset(image,0,sizeof(image));image[0]=0xe9;
    esp_app_desc_t next=current;strcpy(next.version,"0.0.2");memcpy(image+32,&next,sizeof(next));
    target.address=0x320000;
    reported_progress=0;verified_phase=false;
}
static void progress_reported(int percent,bool verifying,void *user)
{ assert(user==&reported_progress&&percent>=reported_progress&&percent<=100);
  if(percent==100)assert(boots==1);else assert(percent<=95);
  reported_progress=percent;verified_phase|=verifying; }
int main(void) {
    unsigned v[3];
    assert(test_version_parse("0.0.2",v)&&v[2]==2);
    assert(!test_version_parse("v0.0.2",v)&&!test_version_parse("1.2",v));
    assert(!test_version_parse("1.2.3beta",v)&&!test_version_parse("65536.0.0",v));
    assert(test_version_compare("0.10.0","0.2.0")>0);
    test_manifest_t m={.version="0.0.2",.url="https://github.com/o/r/releases/download/t/t_ota.bin",.size=512};
    memset(m.sha256,0xaa,32);
    reset();remaining_redirects=2;
    assert(ota_transport_download(&m,progress_reported,&reported_progress)==ESP_OK&&boots==1&&ends==1&&!aborts&&redirects==2);
    assert(reported_progress==100&&verified_phase);
    assert(written==512&&hashed==512&&memcmp(image,flashed,512)==0); // Fragmented header must be written/hashed exactly once.
    reset();timeout_at=350;timeouts_left=2;
    assert(test_ota_download(&m)==ESP_OK&&boots==1&&begins==1&&timeout_returns==2);
    assert(written==512&&hashed==512&&memcmp(image,flashed,512)==0); // No duplicated bytes after timeouts.
    reset();timeout_at=350;timeouts_left=10;
    assert(test_ota_download(&m)==ESP_ERR_TIMEOUT&&!boots&&aborts==1&&timeout_returns==3);
    reset();timeout_at=0;timeouts_left=10;
    assert(test_ota_download(&m)==ESP_ERR_TIMEOUT&&!begins&&!boots&&timeout_returns==3);
    reset();m.sha256[0]=0;assert(test_ota_download(&m)!=ESP_OK&&!boots&&!ends&&aborts==1);m.sha256[0]=0xaa;
    reset();chunked=true;available=400;assert(test_ota_download(&m)!=ESP_OK&&!boots&&aborts==1);
    reset();complete=false;assert(test_ota_download(&m)!=ESP_OK&&!boots&&aborts==1);
    reset();read_failure=350;assert(test_ota_download(&m)!=ESP_OK&&!boots&&aborts==1);
    reset();available=511;assert(test_ota_download(&m)!=ESP_OK&&!begins&&!boots);
    reset();chunked=true;m.size=511;assert(test_ota_download(&m)!=ESP_OK&&!boots);m.size=512;
    reset();image[48]='9';assert(test_ota_download(&m)!=ESP_OK&&!begins&&!boots);
    reset();end_ok=false;assert(test_ota_download(&m)!=ESP_OK&&!boots&&ends==1&&!aborts);
    reset();remaining_redirects=1;http_redirect=true;assert(test_ota_download(&m)!=ESP_OK&&!begins);
    reset();remaining_redirects=9;assert(test_ota_download(&m)!=ESP_OK&&!begins);
    reset();status=404;assert(test_ota_download(&m)!=ESP_OK&&!begins);
    reset();target.address=run.address;assert(test_ota_download(&m)!=ESP_OK&&!begins);
    char json[1200];
    snprintf(json,sizeof(json),"{\"version\":\"0.0.2\",\"board\":\"deepstoa-v1.1\",\"chip\":\"esp32s3\",\"url\":\"https://github.com/o/r/test.bin\",\"size\":512,\"sha256\":\"%064d\"}",0);
    assert(test_manifest_parse(json,&m)&&m.size==512);
    cJSON *doc=cJSON_Parse(json);
    const double bad_sizes[]={0,287,512.5,3145729};
    for(unsigned i=0;i<sizeof(bad_sizes)/sizeof(bad_sizes[0]);++i) {
        cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(doc,"size"),bad_sizes[i]);
        char *bad=cJSON_PrintUnformatted(doc);assert(!test_manifest_parse(bad,&m));free(bad);
    }
    cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(doc,"size"),512);
    cJSON_ReplaceItemInObject(doc,"board",cJSON_CreateString("wrong-board"));
    char *bad=cJSON_PrintUnformatted(doc);assert(!test_manifest_parse(bad,&m));free(bad);
    cJSON_ReplaceItemInObject(doc,"board",cJSON_CreateString("deepstoa-v1.1"));
    cJSON_ReplaceItemInObject(doc,"chip",cJSON_CreateString("esp32"));
    bad=cJSON_PrintUnformatted(doc);assert(!test_manifest_parse(bad,&m));free(bad);
    cJSON_ReplaceItemInObject(doc,"chip",cJSON_CreateString("esp32s3"));
    cJSON_AddStringToObject(doc,"project","DeepStoa");
    bad=cJSON_PrintUnformatted(doc);assert(!test_manifest_parse(bad,&m));free(bad);
    cJSON_ReplaceItemInObject(doc,"project",cJSON_CreateString("deepstoa_t_ota"));
    cJSON_AddNumberToObject(doc,"min_battery",101);
    bad=cJSON_PrintUnformatted(doc);assert(!test_manifest_parse(bad,&m));free(bad);
    cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(doc,"min_battery"),40);
    cJSON_AddStringToObject(doc,"changelog","Fixes and improvements");
    bad=cJSON_PrintUnformatted(doc);assert(test_manifest_parse(bad,&m)&&m.min_battery==40&&m.changelog[0]);free(bad);
    cJSON_ReplaceItemInObject(doc,"sha256",cJSON_CreateString("not-a-hash"));
    bad=cJSON_PrintUnformatted(doc);assert(!test_manifest_parse(bad,&m));free(bad);cJSON_Delete(doc);
    reset();manifest_body=json;available=strlen(json);remaining_redirects=1;
    assert(test_manifest_fetch("https://github.com/o/r/manifest.json",&m)==ESP_OK);
    reset();manifest_body=json;available=strlen(json);timeout_at=0;timeouts_left=2;
    assert(test_manifest_fetch("https://github.com/o/r/manifest.json",&m)==ESP_OK&&timeout_returns==2);
    reset();manifest_body=json;available=strlen(json);timeout_at=0;timeouts_left=10;
    assert(test_manifest_fetch("https://github.com/o/r/manifest.json",&m)==ESP_ERR_TIMEOUT&&timeout_returns==3);
    assert(!test_manifest_parse("{}",&m));
    strcat(json,"garbage");assert(!test_manifest_parse(json,&m));
    puts("PASS: OTA versions/manifests, redirects, fragmented streams, lengths, hash rejection, failed images and boot-selection ordering");
}
'''
with tempfile.TemporaryDirectory(prefix="deepstoa-ota-") as temp:
    path = Path(temp)
    (path / "mock.h").write_text(mock, encoding="utf-8")
    for name in ["esp_err.h", "esp_app_desc.h", "esp_crt_bundle.h", "esp_http_client.h",
                 "esp_log.h", "esp_ota_ops.h", "esp_timer.h", "mbedtls/sha256.h"]:
        header = path / name
        header.parent.mkdir(parents=True, exist_ok=True)
        header.write_text('#include "mock.h"\n', encoding="utf-8")
    source = path / "test.c"
    source.write_text(harness, encoding="utf-8")
    exe = path / "test.exe"
    subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-variable",
                    "-I", str(path), "-I", str(project / "main"), "-I", str(cjson),
                    str(source), str(cjson / "cJSON.c"), "-lm", "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=5)
    spec = importlib.util.spec_from_file_location("ota_package", project / "tools/package_release.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    build = path / "build"
    build.mkdir()
    binary = bytearray(512)
    binary[0] = 0xE9
    struct.pack_into("<I", binary, 32, 0xABCD5432)
    binary[48:53] = b"0.0.2"
    name = b"deepstoa_t_ota\0"
    binary[80:80 + len(name)] = name
    (build / "app.bin").write_bytes(binary)
    (build / "project_description.json").write_text(json.dumps({
        "project_name": "deepstoa_t_ota", "project_version": "0.0.2",
        "target": "esp32s3", "app_bin": "app.bin"}), encoding="utf-8")
    result = module.package(build, path / "out", "owner/repo", "ota-test-v0.0.2")
    assert result["sha256"] == hashlib.sha256(binary).hexdigest() and result["size"] == 512
    binary[48] = ord("9")
    (build / "app.bin").write_bytes(binary)
    try:
        module.package(build, path / "bad", "owner/repo", "ota-test-v0.0.2")
    except ValueError:
        pass
    else:
        raise AssertionError("Packager accepted a mismatched image version")
    binary[48] = ord("0")
    formal_name = b"DeepStoa\0"
    binary[80:112] = bytes(32)
    binary[80:80 + len(formal_name)] = formal_name
    (build / "app.bin").write_bytes(binary)
    (build / "project_description.json").write_text(json.dumps({
        "project_name": "DeepStoa", "project_version": "0.0.2",
        "target": "esp32s3", "app_bin": "app.bin"}), encoding="utf-8")
    formal = module.shared_package(build, path / "formal", "owner/repo", "v0.0.2")
    assert formal["project"] == "DeepStoa" and formal["url"].endswith("/DeepStoa.bin")
    assert formal["sha256"] == hashlib.sha256(binary).hexdigest()
    print("PASS: test/production packaging, actual file SHA256 and descriptor consistency")
