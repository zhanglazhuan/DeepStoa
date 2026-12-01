#include "wake_key.h"
#include <stdatomic.h>
#include "driver/gpio.h"
#include "deepstoa_wake.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/timers.h"

#define DEBOUNCE_MS 50
typedef struct {
    TimerHandle_t debounce;
    QueueHandle_t presses;
    atomic_bool armed, needs_release;
    atomic_uint generation;
    bool initialized;
} wake_key_ctx_t;

static wake_key_ctx_t s_wake_key_ctx;

static void debounce_cb(TimerHandle_t timer)
{
    (void)timer;
    unsigned generation = atomic_load(&s_wake_key_ctx.generation);
    bool down = gpio_get_level(DEEPSTOA_WAKE_KEY_PIN) == DEEPSTOA_WAKE_KEY_LEVEL;
    if (!down) {
        atomic_store(&s_wake_key_ctx.needs_release, false);
    } else if (atomic_load(&s_wake_key_ctx.armed) &&
               !atomic_exchange(&s_wake_key_ctx.needs_release, true)) {
        xQueueOverwrite(s_wake_key_ctx.presses, &generation);
    }
}

static void key_isr(void *arg)
{
    (void)arg;
    BaseType_t woken = pdFALSE;
    xTimerResetFromISR(s_wake_key_ctx.debounce, &woken);
    if (woken) portYIELD_FROM_ISR();
}

esp_err_t wake_key_init(void)
{
    if (s_wake_key_ctx.initialized) return ESP_OK;
    gpio_config_t config = {.pin_bit_mask = 1ULL << DEEPSTOA_WAKE_KEY_PIN,
        .mode = GPIO_MODE_INPUT, .pull_up_en = DEEPSTOA_WAKE_KEY_PULLUP,
        .pull_down_en = GPIO_PULLDOWN_DISABLE, .intr_type = GPIO_INTR_DISABLE};
    esp_err_t err = gpio_config(&config);
    if (err != ESP_OK) return err;
    s_wake_key_ctx.presses = xQueueCreate(1, sizeof(unsigned));
    s_wake_key_ctx.debounce = xTimerCreate("wake_key", pdMS_TO_TICKS(DEBOUNCE_MS),
        pdFALSE, NULL, debounce_cb);
    if (!s_wake_key_ctx.presses || !s_wake_key_ctx.debounce) { err = ESP_ERR_NO_MEM; goto failed; }
    err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) goto failed;
    err = gpio_isr_handler_add(DEEPSTOA_WAKE_KEY_PIN, key_isr, NULL);
    if (err != ESP_OK) goto failed;
    err = gpio_set_intr_type(DEEPSTOA_WAKE_KEY_PIN, GPIO_INTR_ANYEDGE);
    if (err != ESP_OK) { gpio_isr_handler_remove(DEEPSTOA_WAKE_KEY_PIN); goto failed; }
    s_wake_key_ctx.initialized = true;
    return ESP_OK;
failed:
    if (s_wake_key_ctx.debounce) xTimerDelete(s_wake_key_ctx.debounce, portMAX_DELAY);
    if (s_wake_key_ctx.presses) vQueueDelete(s_wake_key_ctx.presses);
    s_wake_key_ctx.debounce = NULL;
    s_wake_key_ctx.presses = NULL;
    return err;
}

void wake_key_arm(bool armed)
{
    if (!s_wake_key_ctx.initialized) return;
    atomic_store(&s_wake_key_ctx.armed, false);
    atomic_fetch_add(&s_wake_key_ctx.generation, 1);
    unsigned discarded;
    while (xQueueReceive(s_wake_key_ctx.presses, &discarded, 0) == pdTRUE) {}
    /* A key held before locking must be released before it can unlock. */
    atomic_store(&s_wake_key_ctx.needs_release,
        gpio_get_level(DEEPSTOA_WAKE_KEY_PIN) == DEEPSTOA_WAKE_KEY_LEVEL);
    atomic_store(&s_wake_key_ctx.armed, armed);
}

bool wake_key_take_press(void)
{
    if (!s_wake_key_ctx.initialized) return false;
    unsigned generation;
    return xQueueReceive(s_wake_key_ctx.presses, &generation, 0) == pdTRUE &&
        atomic_load(&s_wake_key_ctx.armed) && generation == atomic_load(&s_wake_key_ctx.generation);
}
