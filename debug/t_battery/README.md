# t_battery — V1.1 电池诊断

独立 ESP-IDF v5.5.3 工程，每 2 秒打印一组电池数据，不启动屏幕、音频或 SD。
初始化共享 I2C 前先拉高 GPIO17 并等待 100 ms，给音频芯片供电，避免未供电的从设备拖低总线；不启动音频采集或播放。
接线依据：`design/DeepStoa_V1.1.pdf` 第 2、4 页。

| 信号 | 接线 | 说明 |
| --- | --- | --- |
| BAT_M | GPIO7 / ADC1_CH6 | R10、R11 均为 2MΩ，VBAT = ADC 校准电压 × 2 |
| USB_DETE | AW9523 P1.0 | 低电平表示 USB 接入（Q1 反相） |
| CHAG | AW9523 P1.1 | TP4056 低有效充电信号 |
| AW9523 | SDA GPIO13、SCL GPIO14、RESET GPIO11、地址 0x58 | 复用现有驱动，初始化后外设保持安全关闭状态 |

## 编译与运行

在已加载 ESP-IDF 环境的终端执行：

```powershell
cd D:\Codes\DeepStoa\debug\t_battery
idf.py build
idf.py -p <PORT> flash monitor
```

控制台使用原生 USB Serial/JTAG。刷入的是独立测试固件，恢复主程序需从仓库根目录重新 flash。

## 输出与测试方法

- `ADC raw avg/min/max`：32 次采样的原始值，可观察漂移、噪声及接触异常。
- `BAT_M` / `VBAT`：校准后的 ADC 输入电压 / 分压还原后的电池端电压。
- `estimated_level`：按单节锂电池电压曲线估算的百分比，充电或负载变化时可能偏高或偏低。
- `USB_DETE` / `CHAG`：同时打印原始电平及解释；I2C 读取失败会标为未知，不伪装成正常状态。
- `charging=YES`：USB 接入且 CHAG 为低，表示充电器报告正在充电；其他有效组合为 `NO`，读取失败为 `UNKNOWN`。无电池时 CHAG 可能跳变，不能把它当作电池在位证明。
- 校准不可用时只输出 ADC 原始数据，不输出未经校准的电量。

建议先用 USB 供电、不接电池，记录基线；再接入电池并比较 VBAT、CHAG，
用万用表核对电池端 VBAT 与 TP2（BAT_M，约为 VBAT 的一半）。
接上电池后可测试 USB 插拔；拔下原生 USB 时监视器也会断开，需要另行采集日志才能持续观察。

**连接状态是推断值**：本板没有独立电池在位引脚，TP4056 在 USB 供电但无电池时
也可能在 VBAT 端产生电压，CHAG 也可能跳变，因此 USB 接入时打印
`UNCONFIRMED_USB_OR_UNKNOWN_POWER`，不能据此宣称电池已经连接。
USB 未接入且 VBAT 在 2.5–4.35 V 时标记 `PRESENT_INFERRED`；低于 1 V 标记
`ABSENT_OR_DEEPLY_DISCHARGED`，仍需区分未接电池和过度放电。
只有确认接了电池，百分比才有意义；这不是电量计芯片的精确 SOC 读数。

正式工程已将此接线移植到 `system/services/battery`，通过电池事件更新状态栏。
本独立测试仍不依赖主程序或 LVGL，用于单独诊断硬件。
