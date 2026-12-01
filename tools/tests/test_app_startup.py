"""Fault-inject each production App startup stage; check rollback and stop order."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
APPS = [("clock", "ClockApp", "apps/clock/app.c"),
        ("chat", "ChatApp", "apps/chat/app.c"),
        ("player", "PlayerApp", "apps/player/app.c"),
        ("todolist", "TodoListApp", "apps/todolist/app.c"),
        ("settings", "SettingsApp", "apps/settings/settings_app.c"),
        ("news", "NewsApp", "apps/news/app.c"),
        ("calendar", "CalendarApp", "apps/calendar/app.c")]

def function(source, name):
    start = source.index("static void " + name + "(")
    brace = source.index("{", start)
    end, depth = brace + 1, 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]

with tempfile.TemporaryDirectory(prefix="deepstoa-startup-") as temp:
    work = Path(temp)
    for prefix, app_type, file in APPS:
        source = (ROOT / file).read_text(encoding="utf-8")
        code = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define PAGE_NAVIGATE_TO(...) (++navigations)
#define PAGE_HOME 1
#define PAGE_NEWS_LAUNCH 1
#define PAGE_CALENDAR_MONTH 1
typedef int lv_obj_t;
typedef int lv_group_t;
typedef struct State {struct State *model,*view;int page_nav;} State;
typedef struct {State *model,*controller,*view;} APP_TYPE;
static APP_TYPE g_PREFIX_app;
static unsigned stage,fail_at,allocated,navigations;
static State *allocate(void) {if(++stage==fail_at)return NULL;++allocated;return calloc(1,sizeof(State));}
static void release(State **p) {if(*p){free(*p);*p=NULL;--allocated;}}
static void PREFIX_model_init(APP_TYPE *app){app->model=allocate();}
static void PREFIX_controller_init(APP_TYPE *app){app->controller=allocate();}
static void PREFIX_view_init(APP_TYPE *app){app->view=allocate();}
static void PREFIX_view_deinit(APP_TYPE *app){release(&app->view);}
static void PREFIX_controller_deinit(APP_TYPE *app){assert(!app->view);release(&app->controller);}
static void PREFIX_model_deinit(APP_TYPE *app){assert(!app->view&&!app->controller);release(&app->model);}
static void PREFIX_controller_start(APP_TYPE *app){(void)app;}
static void page_navigator_navigate_to(void *nav,void *app,int page,void *data){(void)nav;(void)app;(void)page;(void)data;++navigations;}
static lv_obj_t *lv_label_create(lv_obj_t *root){return root;}
static void lv_label_set_text(lv_obj_t *label,const char *text){(void)label;(void)text;}
static void lv_obj_center(lv_obj_t *label){(void)label;}
static void epd_region_end(void){}
static bool epd_region_is_active(void){return true;}
""".replace("APP_TYPE", app_type).replace("PREFIX", prefix)
        code += function(source, prefix + "_app_start") + "\n"
        code += function(source, prefix + "_app_stop") + "\n"
        code += r"""
int main(void){
 lv_obj_t root=0;
 for(fail_at=1;fail_at<=3;++fail_at){
  stage=navigations=0;
  PREFIX_app_start(&root,NULL);
  assert(stage==fail_at&&!navigations&&!allocated);
  PREFIX_app_stop();assert(!allocated); // Stop after failed start is idempotent.
 }
 fail_at=0;stage=navigations=0;
 PREFIX_app_start(&root,NULL);assert(stage==3&&navigations==1&&allocated==3);
 PREFIX_app_stop();assert(!allocated);
 PREFIX_app_stop();assert(!allocated);
 puts("PASS: PREFIX allocation rollback and UI/controller/model stop order");
}
""".replace("PREFIX", prefix)
        (work / "test.c").write_text(code, encoding="utf-8")
        exe = work / "test.exe"
        subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        str(work / "test.c"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=5)

# Every registered App must release its registry through the real navigator deinit.
views = [(prefix, typ, file.replace("/app.c", "/view.c").replace("settings_app.c", "settings_view.c"))
         for prefix, typ, file in APPS]
views += [("reader", "ReaderApp", "apps/reader/view.c"),
          ("weather", "WeatherApp", "apps/weather/view.c"),
          ("mistakebook", "MistakebookApp", "apps/mistakebook/view.c"),
          ("pomodoro", "PomodoroApp", "apps/pomodoro/view.c"),
          ("tovo", "TovoApp", "apps/tovo/view.c"),
          ("anki", "AnkiApp", "apps/anki/view.c")]
code = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <stdio.h>
#define ESP_LOGI(...) ((void)0)
typedef struct {int id;void *builder;} page_navigator_page_t;
typedef struct {page_navigator_page_t *registry;int registry_size,registry_count,stack_top;void *app_handler,*nav_ctx;} page_navigator_t;
typedef struct {page_navigator_t page_nav;void *chat_container,*btn_record,*lbl_record;} View;
static void *registry;static bool released;
static void release(void *p){if(p==registry)released=true;free(p);}
#define free release
static void lv_page_delete_owned(void *nav){(void)nav;}
"""
for prefix, typ, file in views:
    code += f"typedef struct {typ} {{View *view;}} {typ};\n"
code += "static void reader_view_release_media(ReaderApp *app){(void)app;}\n"
source = (ROOT / "system/uilv/framework/page_navigator.c").read_text(encoding="utf-8")
code += function(source.replace("void page_navigator_deinit", "static void page_navigator_deinit"), "page_navigator_deinit")
for prefix, typ, file in views:
    source = (ROOT / file).read_text(encoding="utf-8")
    name = prefix + "_view_deinit"
    code += "\n" + function(source.replace("void " + name, "static void " + name), name)
code += "\nint main(void){\n"
for prefix, typ, file in views:
    code += f"{{{typ} app={{.view=calloc(1,sizeof(View))}};registry=malloc(64);released=false;app.view->page_nav.registry=registry;{prefix}_view_deinit(&app);assert(released&&!app.view);{prefix}_view_deinit(&app);}}\n"
code += 'puts("PASS: all 13 App views release registries and support repeated teardown");return 0;}\n'
with tempfile.TemporaryDirectory(prefix="deepstoa-view-stop-") as temp:
    work = Path(temp)
    (work / "test.c").write_text(code, encoding="utf-8")
    exe = work / "test.exe"
    subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", str(work / "test.c"), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=5)
