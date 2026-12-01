"""Exercise the production HTTP handoff and teardown without a network or board."""
from pathlib import Path
import subprocess
import tempfile
ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "apps/news/service/news_svc_http.c").read_text(encoding="utf-8")
def extract(signature):
    start = source.index(signature)
    brace = source.index("{", start)
    end, depth = brace + 1, 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]
code = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include <setjmp.h>
#include <stdio.h>
#define HTTP_QUEUE_DEPTH 4
#define HTTP_TASK_STACK 6144
#define HTTP_TASK_PRIO 4
#define NEWS_PAGE_SIZE 6
#define NEWS_ID_LEN 24
#define pdTRUE 1
#define pdPASS 1
#define pdMS_TO_TICKS(x) (x)
#define portMAX_DELAY 0xffffffffU
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
typedef struct NewsArticle {int marker;} NewsArticle;
typedef int news_svc_err_t;
#define NEWS_SVC_ERR_BUSY 6
typedef void (*news_svc_list_cb_t)(uint32_t,const NewsArticle *,uint16_t,bool,news_svc_err_t,void *);
typedef void (*news_svc_detail_cb_t)(uint32_t,const char *,news_svc_err_t,void *);
typedef struct Queue {unsigned capacity,size,count;unsigned char values[4][256];} *QueueHandle_t;
typedef void *TaskHandle_t;
typedef struct Timer {void (*cb)(struct Timer *);} lv_timer_t;
static unsigned queues,timers,deliveries,worker_calls,failures;
static bool worker_thread,task_ok=true,fail_queue,race;
static jmp_buf worker_exit;
static lv_timer_t *lv_timer_create(void (*cb)(lv_timer_t *),unsigned period,void *user){(void)period;(void)user;assert(!worker_thread);++timers;lv_timer_t *t=malloc(sizeof(*t));t->cb=cb;return t;}
static void lv_timer_delete(lv_timer_t *t){assert(!worker_thread);--timers;free(t);}
static QueueHandle_t xQueueCreate(unsigned cap,unsigned size){if(fail_queue)return NULL;assert(size<=256);QueueHandle_t q=calloc(1,sizeof(*q));q->capacity=cap;q->size=size;++queues;return q;}
static void vQueueDelete(QueueHandle_t q){assert(!worker_thread);free(q);--queues;}
static int xQueueSend(QueueHandle_t q,const void *p,unsigned wait){(void)wait;if(q->count==q->capacity)return 0;memcpy(q->values[q->count++],p,q->size);return 1;}
static void inject_race(QueueHandle_t);
static int xQueueReceive(QueueHandle_t q,void *p,unsigned wait){(void)wait;if(!q->count){if(race)inject_race(q);return 0;}memcpy(p,q->values[0],q->size);--q->count;for(unsigned i=0;i<q->count;++i)memcpy(q->values[i],q->values[i+1],q->size);return 1;}
static int xTaskCreate(void (*f)(void *),const char *name,unsigned stack,void *arg,unsigned priority,TaskHandle_t *out){(void)f;(void)name;(void)stack;(void)arg;(void)priority;assert(!worker_thread);if(!task_ok)return 0;*out=(void *)1;return 1;}
static void vTaskDelete(void *p){(void)p;longjmp(worker_exit,1);}
void news_svc_init(void);
void news_svc_deinit(void);
'''
code += source[source.index("typedef enum { JOB_STOP"):source.index("static bool take_aborted")]
code += r'''
static void deliver_cb(void *p){http_result_t *r=p;assert(!worker_thread);++deliveries;free(r->content);free(r);}
static void run_job(const http_job_t *job){(void)job;++worker_calls;}
static void inject_race(QueueHandle_t q){race=false;http_delivery_t delivery={.result=calloc(1,sizeof(http_result_t))};assert(xQueueSend(q,&delivery,0));atomic_store(&s_news_http_ctx.finished,true);}
'''
for signature in ["static bool take_aborted(", "static bool post_delivery(", "static void post_allocation_failure(", "static void post_result(", "static void http_task(", "static void poll_results(",
                  "void news_svc_init(", "void news_svc_deinit("]:
    code += extract(signature) + "\n"
code += r'''
static void failed_callback(uint32_t id,const NewsArticle *items,uint16_t n,bool more,news_svc_err_t error,void *user){(void)user;assert(!worker_thread&&id==9&&!items&&!n&&!more&&error==NEWS_SVC_ERR_BUSY);++failures;}
static void finish_worker(void){worker_thread=true;if(!setjmp(worker_exit))http_task(NULL);worker_thread=false;}
int main(void){
 task_ok=false;news_svc_init();assert(!queues&&!timers&&!s_news_http_ctx.task);
 task_ok=true;fail_queue=true;news_svc_init();assert(!queues&&!timers);fail_queue=false;
 news_svc_init();assert(queues==2&&timers==1&&s_news_http_ctx.task);
 http_result_t *r=calloc(1,sizeof(*r));worker_thread=true;post_result(r);worker_thread=false;
 poll_results(s_news_http_ctx.poll);assert(deliveries==1&&queues==2);
 http_job_t failed_job={.kind=JOB_LIST,.req_id=9,.list_cb=failed_callback};
 worker_thread=true;post_allocation_failure(&failed_job);worker_thread=false;
 poll_results(s_news_http_ctx.poll);assert(failures==1);
 s_news_http_ctx.aborted[0]=9;
 worker_thread=true;post_allocation_failure(&failed_job);worker_thread=false;
 poll_results(s_news_http_ctx.poll);assert(failures==1);
 news_svc_deinit();assert(queues==2&&timers==1);
 news_svc_init();assert(s_news_http_ctx.wanted);
 finish_worker();poll_results(s_news_http_ctx.poll);
 assert(queues==2&&timers==1&&s_news_http_ctx.task&&!atomic_load(&s_news_http_ctx.closing));
 news_svc_deinit();
 race=true;poll_results(s_news_http_ctx.poll);assert(queues==2);
 poll_results(s_news_http_ctx.poll);assert(!queues&&!timers&&!s_news_http_ctx.task&&deliveries==1);
 news_svc_deinit();assert(!queues&&!timers);
 assert(!worker_calls);
 puts("PASS: HTTP result ownership, UI-only dispatch, init rollback, asynchronous stop/reopen and completion/drain race");
}
'''
with tempfile.TemporaryDirectory(prefix="deepstoa-http-lifecycle-") as temp:
    work = Path(temp)
    (work / "test.c").write_text(code, encoding="utf-8")
    exe = work / "test.exe"
    subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", str(work / "test.c"), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=5)
