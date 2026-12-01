"""Exercise the production Wi-Fi boot policy with deterministic RTOS/network mocks."""
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
COMMON = r'''
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <assert.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_STATE 2
#define ESP_ERR_NO_MEM 3
#define ESP_ERR_INVALID_ARG 4
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define pdMS_TO_TICKS(ms) (ms)
#define portMAX_DELAY 0xffffffffU
#define BIT0 1
#define FDB_NO_ERR 0
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
typedef void *SemaphoreHandle_t;
typedef void *EventGroupHandle_t;
typedef void *QueueHandle_t;
typedef struct { unsigned char ssid[33]; int8_t rssi; } wifi_ap_record_t;
typedef struct { char ssid[33],password[65]; uint32_t last_used; uint8_t auto_connect; } wifi_cred_t;
struct fdb_blob { void *buf; size_t size; };
struct fdb_blob *fdb_blob_make(struct fdb_blob *,void *,size_t);
size_t app_storage_get_blob(const char *,const char *,struct fdb_blob *);
int app_storage_set_blob(const char *,const char *,struct fdb_blob *);
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void);
int xSemaphoreTakeRecursive(SemaphoreHandle_t,unsigned);
int xSemaphoreGiveRecursive(SemaphoreHandle_t);
void *xSemaphoreGetMutexHolder(SemaphoreHandle_t);
void vSemaphoreDelete(SemaphoreHandle_t);
EventGroupHandle_t xEventGroupCreate(void);
unsigned xEventGroupWaitBits(EventGroupHandle_t,unsigned,int,int,unsigned);
unsigned xEventGroupGetBits(EventGroupHandle_t);
unsigned xEventGroupSetBits(EventGroupHandle_t,unsigned);
void vEventGroupDelete(EventGroupHandle_t);
QueueHandle_t xQueueCreate(unsigned,size_t);
int xQueueSend(QueueHandle_t,const void *,unsigned);
int xQueueOverwrite(QueueHandle_t,const void *);
int xQueueReceive(QueueHandle_t,void *,unsigned);
void vQueueDelete(QueueHandle_t);
int xTaskCreate(void (*)(void *),const char *,unsigned,void *,unsigned,void *);
void vTaskDelay(unsigned);
bool wifi_is_connected(void);
unsigned wifi_store_count(void);
const wifi_cred_t *wifi_store_find(const char *);
esp_err_t wifi_scan(wifi_ap_record_t *,uint16_t,uint16_t *,uint32_t);
esp_err_t wifi_connect(const char *,const char *);
esp_err_t wifi_start(void);
esp_err_t wifi_stop(void);
esp_err_t wifi_disconnect(void);
esp_err_t wifi_forget(const char *);
'''
HARNESS = r'''
#include "mock.h"
#include <stdio.h>
#include <setjmp.h>
#include "WIFI_SOURCE"
static unsigned bits;
static bool has_preference, radio, connected, save_fail;
static int preference, starts, connects, locks;
static int failures, delays;
void vTaskDelay(unsigned ticks){assert(ticks==2000||ticks==4000);++delays;}
static char selected[33];
static void (*task_fn)(void *);
static void *task_arg;
static jmp_buf task_exit;
static wifi_cred_t networks[] = {{"weak","pw",0,1},{"strong","pw",0,1},{"blocked","pw",0,0}};
struct fdb_blob *fdb_blob_make(struct fdb_blob *b,void *p,size_t n){b->buf=p;b->size=n;return b;}
size_t app_storage_get_blob(const char *a,const char *k,struct fdb_blob *b){assert(!strcmp(a,"settings")&&!strcmp(k,"cfg_wifi"));if(!has_preference)return 0;memcpy(b->buf,&preference,sizeof preference);return sizeof preference;}
int app_storage_set_blob(const char *a,const char *k,struct fdb_blob *b){assert(!strcmp(a,"settings")&&!strcmp(k,"cfg_wifi"));if(save_fail)return 1;memcpy(&preference,b->buf,sizeof preference);has_preference=true;return 0;}
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void){return (void *)1;}
int xSemaphoreTakeRecursive(SemaphoreHandle_t m,unsigned t){(void)m;(void)t;++locks;return 1;}
int xSemaphoreGiveRecursive(SemaphoreHandle_t m){(void)m;assert(locks>0);--locks;return 1;}
void *xSemaphoreGetMutexHolder(SemaphoreHandle_t m){(void)m;return locks?(void *)1:NULL;}
void vSemaphoreDelete(SemaphoreHandle_t m){(void)m;}
EventGroupHandle_t xEventGroupCreate(void){bits=0;return (void *)2;}
unsigned xEventGroupWaitBits(EventGroupHandle_t g,unsigned b,int c,int a,unsigned t){(void)g;(void)c;(void)a;(void)t;assert((bits&b)==b);return bits;}
unsigned xEventGroupGetBits(EventGroupHandle_t g){(void)g;return bits;}
unsigned xEventGroupSetBits(EventGroupHandle_t g,unsigned b){(void)g;return bits|=b;}
void vEventGroupDelete(EventGroupHandle_t g){(void)g;}
typedef struct {unsigned cap,size,count;unsigned char data[4][2048];} fake_queue_t;
static fake_queue_t queues[2];static unsigned queue_count;
QueueHandle_t xQueueCreate(unsigned n,size_t s){assert(queue_count<2&&n<=4&&s<=2048);fake_queue_t *q=&queues[queue_count++];memset(q,0,sizeof(*q));q->cap=n;q->size=s;return q;}
int xQueueSend(QueueHandle_t handle,const void *p,unsigned t){(void)t;fake_queue_t *q=handle;if(q->count==q->cap)return 0;memcpy(q->data[q->count++],p,q->size);return 1;}
int xQueueOverwrite(QueueHandle_t handle,const void *p){fake_queue_t *q=handle;assert(q->cap==1);memcpy(q->data[0],p,q->size);q->count=1;return 1;}
int xQueueReceive(QueueHandle_t handle,void *p,unsigned t){fake_queue_t *q=handle;if(!q->count){if(t==portMAX_DELAY)longjmp(task_exit,1);return 0;}memcpy(p,q->data[0],q->size);--q->count;memmove(q->data[0],q->data[1],q->count*q->size);return 1;}
void vQueueDelete(QueueHandle_t q){(void)q;}
int xTaskCreate(void (*f)(void *),const char *n,unsigned s,void *a,unsigned p,void *h){(void)n;(void)s;(void)p;(void)h;task_fn=f;task_arg=a;return 1;}
bool wifi_is_connected(void){return connected;}
unsigned wifi_store_count(void){return 3;}
const wifi_cred_t *wifi_store_find(const char *s){for(unsigned i=0;i<3;i++)if(!strcmp(s,networks[i].ssid))return &networks[i];return NULL;}
esp_err_t wifi_scan(wifi_ap_record_t *a,uint16_t cap,uint16_t *n,uint32_t t){(void)t;assert(cap>=3);for(unsigned i=0;i<3;i++){strcpy((char *)a[i].ssid,networks[i].ssid);a[i].rssi=-80+i*20;}*n=3;return 0;}
esp_err_t wifi_connect(const char *s,const char *p){(void)p;strcpy(selected,s);++connects;if(failures){--failures;return ESP_FAIL;}connected=true;return 0;}
esp_err_t wifi_start(void){radio=true;++starts;return 0;}
esp_err_t wifi_stop(void){radio=connected=false;return 0;}
esp_err_t wifi_disconnect(void){connected=false;return ESP_OK;}
esp_err_t wifi_forget(const char *s){assert(s&&s[0]);return wifi_disconnect();}
static void boot(bool have,int value){memset(&s_wifi_service_ctx,0,sizeof(s_wifi_service_ctx));queue_count=0;has_preference=have;preference=value;radio=connected=false;starts=connects=locks=0;assert(wifi_service_init()==ESP_OK);assert(wifi_service_busy());if(!setjmp(task_exit))task_fn(task_arg);assert(!wifi_service_busy());}
int main(void){
 boot(false,0);assert(!radio&&!starts&&!connects);
 boot(true,0);assert(!radio&&!starts&&!connects);
 boot(true,1);assert(radio&&connected&&starts==1&&connects==1&&!strcmp(selected,"strong"));
 assert(wifi_service_set_enabled(false)==ESP_OK&&preference==0&&!radio);
 boot(true,preference);assert(!radio&&!connects);
 assert(wifi_service_set_enabled(true)==ESP_OK&&preference==1&&radio&&connected);
 failures=2;delays=0;boot(true,1);assert(connected&&connects==3&&delays==2);
 failures=3;delays=0;boot(true,1);assert(radio&&!connected&&connects==3&&delays==2);
 networks[0].auto_connect=networks[1].auto_connect=0;
 boot(true,1);assert(radio&&!connected&&!connects);
 save_fail=true;assert(wifi_service_set_enabled(false)==ESP_FAIL&&!radio&&preference==1);
 save_fail=false;boot(true,0);
 assert(wifi_service_submit(WIFI_OP_SCAN,123,NULL,NULL)==ESP_OK);
 if(!setjmp(task_exit))task_fn(NULL);
 wifi_service_result_t result;
 assert(wifi_service_try_take_result(&result)&&result.token==123&&result.operation==WIFI_OP_SCAN&&result.found==3);
 assert(!wifi_service_try_take_result(&result));
 assert(wifi_service_submit(WIFI_OP_CONNECT,124,"manual","secret")==ESP_OK);
 assert(wifi_service_submit(WIFI_OP_DISCONNECT,125,NULL,NULL)==ESP_OK);
 if(!setjmp(task_exit))task_fn(NULL);
 assert(!connected&&wifi_service_try_take_result(&result)&&result.token==125); // Newest detached-client result wins.
 for(unsigned i=0;i<4;++i)assert(wifi_service_request_enabled(false)==ESP_OK);
 assert(wifi_service_request_enabled(false)!=ESP_OK); // Bounded queue, no UI blocking.
 if(!setjmp(task_exit))task_fn(NULL);
 assert(!wifi_service_try_take_result(&result)); // System radio requests retain no App callback.
 puts("PASS: unconfigured/OFF boot, ON boot auto-connect, strongest allowed network, persistent toggle, save failure");
}
'''

with tempfile.TemporaryDirectory(prefix="wifi_service_") as tmp:
    tmp = Path(tmp)
    (tmp / "freertos").mkdir()
    (tmp / "mock.h").write_text(COMMON, encoding="ascii")
    for header in ["wifi_manager.h", "wifi_store.h", "app_storage.h", "esp_log.h", "esp_err.h",
                   "freertos/FreeRTOS.h", "freertos/event_groups.h", "freertos/semphr.h",
                   "freertos/queue.h", "freertos/task.h"]:
        (tmp / header).write_text('#include "mock.h"\n', encoding="ascii")
    # Copy source so its quoted includes resolve to the mock interfaces.
    source = ROOT / "system/services/wifi/wifi_service.c"
    (tmp / "wifi_service.c").write_bytes(source.read_bytes())
    (tmp / "wifi_service.h").write_bytes(source.with_suffix(".h").read_bytes())
    (tmp / "test.c").write_text(HARNESS.replace("WIFI_SOURCE", "wifi_service.c"), encoding="ascii")
    gcc = shutil.which("gcc") or "C:/mingw64/bin/gcc.exe"
    executable = tmp / "test.exe"
    subprocess.run([gcc, "-std=c11", "-Wall", "-Wextra", "-Wno-unused-variable",
                    "-I", str(tmp), str(tmp / "test.c"), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
