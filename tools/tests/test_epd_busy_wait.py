"""Verify the actual BUSY primitive has a bounded wait and latched error."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
driver = (root / 'drivers/gdem0397t81p/Display_EPD_W21.c').read_text(encoding='utf-8')


def function(signature):
    start = driver.index(signature)
    end = driver.index('{', start) + 1
    depth = 1
    while depth:
        depth += (driver[end] == '{') - (driver[end] == '}')
        end += 1
    return driver[start:end]


harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#define EPD_PIN_BUSY 21
#define EPD_BUSY_TIMEOUT_MS 10000
#define ESP_ERR_TIMEOUT 0x107
#define ESP_LOGE(...) ((void)0)
#define pdMS_TO_TICKS(ms) (ms)
static unsigned elapsed, release_at;
static int s_transaction_error;
static int gpio_get_level(int pin) { (void)pin; return elapsed < release_at; }
static void vTaskDelay(unsigned ms) { elapsed += ms; assert(elapsed <= 10010); }
''' + '\n'.join(function(signature) for signature in [
    'void epd_transaction_begin(', 'int epd_transaction_error(',
    'static void delay_xms(', 'bool epd_is_busy(', 'bool epd_wait_ready('])
harness += r'''
int main(void) {
    assert(epd_wait_ready());
    release_at=200; assert(epd_wait_ready()); assert(elapsed==200);
    elapsed=0;release_at=UINT32_MAX; assert(!epd_wait_ready()); assert(elapsed==10000);
    assert(epd_transaction_error()==ESP_ERR_TIMEOUT);
    release_at=elapsed; assert(epd_wait_ready());
    assert(epd_transaction_error()==ESP_ERR_TIMEOUT); /* Sticky until new transaction. */
    epd_transaction_begin(); assert(!epd_transaction_error());
    puts("PASS: BUSY waits are bounded; timeout remains visible to transaction owner");
}
'''
with tempfile.TemporaryDirectory(prefix='deepstoa-busy-') as temp:
    c = Path(temp) / 'test.c'
    exe = Path(temp) / 'test.exe'
    c.write_text(harness, encoding='utf-8')
    subprocess.run(['gcc', '-std=c11', '-Wall', '-Wextra', '-Werror', str(c), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=5)
