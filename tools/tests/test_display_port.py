"""Compile the real LVGL port with boundary mocks; no ESP-IDF runtime needed."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
headers = {
    'freertos/FreeRTOS.h': '''#pragma once
#include <stdint.h>
#include <stdbool.h>
typedef void *TaskHandle_t;
typedef void *SemaphoreHandle_t;
typedef void *TimerHandle_t;
typedef int BaseType_t;
typedef unsigned TickType_t;
#define pdPASS 1
#define pdTRUE 1
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(x) (x)
''',
    'freertos/task.h': '''#include "FreeRTOS.h"
TaskHandle_t xTaskGetCurrentTaskHandle(void);
void xTaskNotifyGive(TaskHandle_t);
unsigned ulTaskNotifyTake(BaseType_t,TickType_t);
void vTaskDelete(TaskHandle_t);
BaseType_t xTaskCreate(void (*)(void *),const char *,unsigned,void *,unsigned,TaskHandle_t *);
''',
    'freertos/semphr.h': '''#include "FreeRTOS.h"
BaseType_t xSemaphoreTake(SemaphoreHandle_t,TickType_t);
BaseType_t xSemaphoreGive(SemaphoreHandle_t);
SemaphoreHandle_t xSemaphoreCreateMutex(void);
SemaphoreHandle_t xSemaphoreCreateBinary(void);
void vSemaphoreDelete(SemaphoreHandle_t);
''',
    'freertos/timers.h': '''#include "FreeRTOS.h"
TimerHandle_t xTimerCreate(const char *,TickType_t,BaseType_t,void *,void (*)(TimerHandle_t));
BaseType_t xTimerStart(TimerHandle_t,TickType_t);
BaseType_t xTimerStop(TimerHandle_t,TickType_t);
BaseType_t xTimerDelete(TimerHandle_t,TickType_t);
''',
    'esp_log.h': '''#pragma once
void mock_log(const char *,const char *,...);
#define ESP_LOGE(...) mock_log(__VA_ARGS__)
#define ESP_LOGI(...) mock_log(__VA_ARGS__)
''',
    'esp_heap_caps.h': '''#include <stddef.h>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
void *heap_caps_aligned_alloc(size_t,size_t,unsigned);
void heap_caps_free(void *);
''',
    'esp_timer.h': '#include <stdint.h>\nint64_t esp_timer_get_time(void);\n',
    'sdkconfig.h': '#define CONFIG_DEEPSTOA_EPD_WINDOW_UPDATES 1\n',
    'lvgl.h': '''#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef struct {int unused;} lv_obj_t;
typedef struct {int unused;} lv_display_t;
typedef struct {int unused;} lv_event_t;
typedef struct {int32_t x1,y1,x2,y2;} lv_area_t;
#define LV_COLOR_FORMAT_I1 1
#define LV_EVENT_INVALIDATE_AREA 1
#define LV_DISPLAY_RENDER_MODE_PARTIAL 1
bool lv_display_flush_is_last(lv_display_t *);
void lv_display_flush_ready(lv_display_t *);
lv_obj_t *lv_screen_active(void);
void lv_obj_invalidate(lv_obj_t *);
void lv_tick_inc(unsigned);
void *lv_event_get_param(lv_event_t *);
lv_display_t *lv_display_create(unsigned,unsigned);
void lv_display_set_color_format(lv_display_t *,int);
void lv_display_set_flush_cb(lv_display_t *,void (*)(lv_display_t *,const lv_area_t *,uint8_t *));
void lv_display_add_event_cb(lv_display_t *,void (*)(lv_event_t *),int,void *);
void lv_display_set_buffers(lv_display_t *,void *,void *,size_t,int);
void lv_display_set_default(lv_display_t *);
void lv_display_delete(lv_display_t *);
void lv_display_set_resolution(lv_display_t *,unsigned,unsigned);
''',
}
with tempfile.TemporaryDirectory(prefix='deepstoa-display-port-') as temp:
    temp = Path(temp)
    for name, text in headers.items():
        path = temp / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding='utf-8')
    exe = temp / 'test.exe'
    subprocess.run(['gcc', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
                    '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                    '-I', str(temp), '-I', str(root / 'system/controller'),
                    str(root / 'tools/tests/test_display_port.c'),
                    str(root / 'system/controller/display_scheduler.c'),
                    str(root / 'system/controller/display_refresh_policy.c'), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=10)
