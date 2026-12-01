"""Exercise the production image-selection worker with real PNG/JPEG decoding.
Requires GCC and Pillow; no board or SD data is changed.
"""
from pathlib import Path
import subprocess
import tempfile
from PIL import Image

root = Path(__file__).resolve().parents[2]
service = (root / "system/services/lockscreen/lockscreen.c").read_text(encoding="utf-8")
types = service[service.index("#define MAX_IMAGES"):service.index('static const char *TAG')]
worker = service[service.index("static bool is_image"):service.index("static void image_worker")]
policy = service[service.index("static bool can_present"):service.index("static void tick")]
config_api = service[service.index("void lockscreen_set_idle_minutes"):service.index("static void restore_config")]
prefix = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include "image_loader.h"
#include "lockscreen.h"
#define MALLOC_CAP_SPIRAM 0
#define MALLOC_CAP_8BIT 0
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
static bool blocked;
static bool modal;
static bool touch_control_is_modal(void) {return modal;}
static void *heap_caps_calloc(size_t n,size_t s,int caps) {(void)caps;return calloc(n,s);}
static void *heap_caps_malloc(size_t n,int caps) {(void)caps;return malloc(n);}
static uint32_t esp_random(void) {return 0;}
static bool sd_access_guard_is_blocked(void) {return blocked;}
static void vTaskDelay(int t) {(void)t;}
typedef struct {int x,y;} lv_point_t;
static struct {
    void *overlay;
    bool wake;
    uint32_t generation;
    wallpaper_preferences_t config;
    int idle_minutes;
    uint32_t interval_ms;
} s_lockscreen_ctx;
static int hides, shows;
static void hide(void) {++hides;s_lockscreen_ctx.overlay=NULL;}
static void show(void) {++shows;s_lockscreen_ctx.overlay=(void *)1;}
static unsigned epd_display_control_get_horizontal_resolution(void) {return 2;}
static unsigned epd_display_control_get_vertical_resolution(void) {return 2;}
'''
harness = r'''
static void expect(image_request_t *request,const char *name) {
 image_result_t result={0};load_image(request,&result);
 assert(result.generation==request->generation);
 if(name) {
  assert(result.pixels&&!strcmp(result.name,name));
  for(unsigned i=0;i<4;++i)assert(result.pixels[i]==0||result.pixels[i]==255);
 } else assert(!result.pixels&&result.error[0]);
 free(result.pixels);
}
int main(int argc,char **argv) {
 assert(argc==3);
 wallpaper_preferences_t preferences={.lock_screen_type="Slideshow",.frequency="25 minutes",.order="Random"};
 lockscreen_set_preferences(&preferences);
 assert(s_lockscreen_ctx.interval_ms==1500000&&!strcmp(s_lockscreen_ctx.config.wallpaper_folder,"/sdcard/.deepstoa/wallpaper/images"));
 strcpy(preferences.frequency,"5 minutes");assert(!strcmp(s_lockscreen_ctx.config.frequency,"25 minutes")); // owned copy
 s_lockscreen_ctx.overlay=(void *)1;hides=shows=0;
 lockscreen_set_preferences(&s_lockscreen_ctx.config);assert(!hides&&!shows); // unchanged settings don't disturb lock
 lockscreen_set_preferences(&preferences);assert(hides==1&&shows==1&&s_lockscreen_ctx.interval_ms==300000);
 lockscreen_set_idle_minutes(0);assert(s_lockscreen_ctx.idle_minutes==0);
 lockscreen_set_idle_minutes(-1);assert(s_lockscreen_ctx.idle_minutes==15);
 image_result_t ready={.generation=7,.width=2,.height=2};
 s_lockscreen_ctx.overlay=(void *)1;s_lockscreen_ctx.generation=7;assert(can_present(&ready));
 ++s_lockscreen_ctx.generation;assert(!can_present(&ready));s_lockscreen_ctx.generation=7; // configuration changed while loading
 s_lockscreen_ctx.overlay=NULL;assert(!can_present(&ready));s_lockscreen_ctx.overlay=(void *)1; // unlocked while loading
 ready.width=3;assert(!can_present(&ready));ready.width=2; // orientation changed
 blocked=true;assert(!can_present(&ready));blocked=false;
 modal=true;assert(!can_present(&ready));modal=false;
 s_lockscreen_ctx.wake=true;assert(!can_present(&ready));s_lockscreen_ctx.wake=false;
 image_request_t request={.generation=7,.width=2,.height=2};
 snprintf(request.folder,sizeof(request.folder),"%s",argv[1]);
 expect(&request,"A.png");
 strcpy(request.previous,"A.png");expect(&request,"B.JPG");
 strcpy(request.previous,"B.JPG");expect(&request,"A.png"); // skip corrupt and wrong-sized files; wrap
 request.random=true;strcpy(request.previous,"A.png");expect(&request,"B.JPG");
 blocked=true;expect(&request,NULL);blocked=false;
 snprintf(request.folder,sizeof(request.folder),"%s",argv[2]);expect(&request,NULL);
 strcat(request.folder,"/missing");expect(&request,NULL);
 puts("PASS: real PNG/JPEG, ordering, corrupt/size rejection, USB/modal exclusion and stale result rejection");
}
'''
with tempfile.TemporaryDirectory(prefix="deepstoa-lockscreen-") as tmp:
    work = Path(tmp)
    images = work / "images"
    images.mkdir()
    Image.new("RGB", (2, 2), "white").save(images / "A.png")
    Image.new("RGB", (2, 2), "black").save(images / "B.JPG")
    (images / "C.png").write_bytes(b"corrupt")
    Image.new("RGB", (3, 3), "white").save(images / "D.png")
    # Image-looking directories and nested pictures must not be selected.
    nested = images / "00.png"
    nested.mkdir()
    Image.new("RGB", (2, 2), "white").save(nested / "nested.png")
    empty = work / "empty"
    empty.mkdir()
    Image.new("RGB", (2, 2), "white").save(empty / "unsupported.gif")
    (work / "esp_err.h").write_text("typedef int esp_err_t;\n", encoding="ascii")
    (work / "test.c").write_text(prefix + types + worker + policy + config_api + harness, encoding="utf-8")
    exe = work / "test.exe"
    subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-sign-compare",
                    "-I", str(work), "-I", str(root / "system/services/lockscreen"),
                    "-I", str(root / "components/image_loader/include"), str(work / "test.c"),
                    str(root / "components/image_loader/image_loader.c"), "-lm", "-o", str(exe)], check=True)
    subprocess.run([str(exe), str(images), str(empty)], check=True, timeout=15)
