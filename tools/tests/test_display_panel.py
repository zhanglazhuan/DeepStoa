"""Run the real transaction adapter against a panel/RAM and failure model."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
header = '''#include <stdbool.h>
#include <stdint.h>
void epd_transaction_begin(void);
int epd_transaction_error(void);
void epd_gpio_config(void);
bool epd_wait_ready(void);
void EPD_HW_Init(void);
void EPD_HW_Init_Fast(void);
void EPD_HW_Init_4G(void);
void EPD_WhiteScreen_ALL(const unsigned char *);
void EPD_WhiteScreen_ALL_Fast(const unsigned char *);
void EPD_Dis_PartAll_Async(const unsigned char *);
void EPD_Sync_Base_Map(const unsigned char *);
void EPD_Dis_Part_Window_Activate(void);
void EPD_Dis_Part_Window_Async(unsigned,unsigned,unsigned,unsigned,const unsigned char *,unsigned);
void EPD_Update_4Gray_WithBuffers(const uint8_t *,const uint8_t *);
void EPD_DeepSleep(void);
'''
with tempfile.TemporaryDirectory(prefix='deepstoa-panel-') as temp:
    temp = Path(temp)
    (temp / 'Display_EPD_W21.h').write_text(header, encoding='utf-8')
    (temp / 'esp_err.h').write_text('#define ESP_OK 0\n#define ESP_ERR_TIMEOUT 0x107\n', encoding='utf-8')
    (temp / 'sdkconfig.h').write_text('#define CONFIG_DEEPSTOA_EPD_WINDOW_UPDATES 1\n', encoding='utf-8')
    exe = temp / 'test.exe'
    subprocess.run(['gcc', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
                    '-I', str(temp), '-I', str(root / 'system/controller'),
                    str(root / 'tools/tests/test_display_panel.c'),
                    str(root / 'system/controller/display_panel.c'),
                    str(root / 'system/controller/display_gdem_backend.c'),
                    str(root / 'system/controller/display_panel_profile.c'),
                    str(root / 'system/controller/display_scheduler.c'),
                    str(root / 'system/controller/display_refresh_policy.c'), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=10)
