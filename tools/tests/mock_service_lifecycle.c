#include <assert.h>
#include "lvgl.h"
#include "chat_svc.h"
#include "news_svc.h"

static bool fail_timer;
static unsigned callbacks;
lv_timer_t *test_timer_create(lv_timer_cb_t callback, uint32_t period, void *user)
{
    if (fail_timer) { fail_timer = false; return NULL; }
    return lv_timer_create(callback, period, user);
}
static void chat_done(uint32_t id, const char *text, chat_svc_err_t error, void *user)
{
    assert(id == 1 && !text && error != CHAT_SVC_OK && user == (void *)1);
    ++callbacks;
}
static void news_list_done(uint32_t id, const struct NewsArticle *items, uint16_t count,
                            bool more, news_svc_err_t error, void *user)
{
    assert(id == 1 && !items && !count && !more && error == NEWS_SVC_ERR_BUSY && user == (void *)1);
    ++callbacks;
}
static void news_detail_done(uint32_t id, const char *text, news_svc_err_t error, void *user)
{
    assert(id == 1 && !text && error == NEWS_SVC_ERR_BUSY && user == (void *)1);
    ++callbacks;
}
void test_mock_service_allocation_failure(void)
{
    chat_svc_init();
    fail_timer = true;
    chat_svc_transcribe(1, NULL, chat_done, (void *)1);
    fail_timer = true;
    chat_svc_complete(1, 1, NULL, 0, chat_done, (void *)1);
    chat_svc_deinit();
    news_svc_init();
    fail_timer = true;
    news_svc_fetch_list(1, 1, 6, news_list_done, (void *)1);
    fail_timer = true;
    news_svc_fetch_detail(1, "n01", news_detail_done, (void *)1);
    news_svc_deinit();
    assert(callbacks == 4);
    lv_tick_inc(5000); lv_timer_handler();
    assert(callbacks == 4);
}
