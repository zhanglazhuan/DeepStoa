# t_microphone：双工录音与回声消除测试

独立 ESP-IDF 5.5.3 / ESP32-S3 工程。不修改主应用，不需要 SD 卡或网络。

## 使用

在 ESP-IDF PowerShell 中执行（串口按实际设备替换）：

```powershell
cd D:\Codes\DeepStoa\debug\t_microphone
idf.py build
idf.py -p COM4 flash monitor
```

首次构建会下载 `esp_codec_dev 1.6.2` 和 `esp-sr 2.4.7`。
需要正常的 Octal PSRAM；启动失败时先运行 `debug/t_psram`。
本工程使用自己的 16MB Flash 配置和 4MB 应用分区；刷入时使用完整 `flash`，不能只烧应用文件。

测试流程：

1. 初始化后打印 ES7210 时钟、串行格式、增益及电源寄存器。看到 `REFERENCE CHECK` 后保持安静，程序分别进行 2 秒播放关闭、2 秒音乐开启的测试，各取后 1 秒打印四槽电平及 `REF_PROBE` 对比；音乐随后持续播放。
2. `DUPLEX START` 后同时播放内置合成音乐，并采集麦克风 20 秒。前 5 秒保持安静；看到 `DOUBLE TALK` 后，在剩余 15 秒对麦克风说话，音乐持续播放。
3. `AEC_OUT` 日志显示消回声后的信号电平。录音结束后，先回放 20 秒原始 MIC1 录音（`PLAY RAW MIC1`），间隔 1 秒，再回放 20 秒 AEC 输出（`PLAY CLEANED CAPTURE`）。
4. `TEST DONE` 后按 RESET 重测。

两份录音均为 16kHz、16bit、单声道 PCM，存于 PSRAM，各 640,000 字节，共 1,280,000 字节，复位即丢失。音乐为本地生成的循环旋律，带谐波和起落音包络，不需要音频文件；PCM 峰值上界为 4,350，输出音量为 55。
音乐在录音开始前预生成 4 秒循环缓冲区（另占 128,000 字节 PSRAM），实时播放只复制 PCM；逐样本电平统计使用整数，降低对音频任务的计算开销。

判断方法：对比 `PLAY RAW MIC1` 和 `PLAY CLEANED CAPTURE` 的相同时段，原始录音中应能听到音乐和后半段人声；AEC 回放中的音乐应明显减弱，后半段人声应仍然清晰。5 秒处仅提示开始说话，AEC 始终开启，不能仅靠同一段录音的前后音量判断。如果音乐和人声一起消失，不能判定通过。若原始录音本来就听不到音乐，应先检查喇叭与声学路径。原始录音和 AEC 均使用 MIC1，但存在处理延迟，两份回放只用于主观对比，不做逐样本对齐或自动通过判定。
初次测试不要把耳机戴在耳朵上，以免意外高声压。

## 原理图对应

依据 `design/DeepStoa_V1.1.pdf` 音频页和 `boards/esp32s3/deepstoa_v1.h`：

| 功能 | 连接 |
| --- | --- |
| I2C SDA/SCL | GPIO13 / GPIO14；ES8311 7-bit 地址 0x18，ES7210 0x40 |
| MCLK/BCLK/LRCLK | GPIO44 / GPIO43 / GPIO42 |
| 播放数据 MCU TX | GPIO41 → ES8311 DSDIN |
| 录音数据 MCU RX | GPIO46 ← ES7210 SDOUT1 |
| U14 麦克风 | ES7210 MIC1，TDM slot0 |
| U13 麦克风 | ES7210 MIC2，TDM slot2 |
| 硬件回声参考 | ES7210 MIC3，TDM slot1，来自 ES8311 模拟输出支路 |
| 空闲通道 | MIC4，TDM slot3，不送入 AFE |
| 音频电源 / 扬声器使能 | ESP32 GPIO17 EN_POWER / AW9523 P1.6 AP_EN |

V1.1 已移除 `AMP_EN` 耳机检测输入。初始化时先将 GPIO17 拉高并等待音频电源稳定，再初始化共享 I2C 和 AW9523；`AP_EN` 在播放前保持低电平。
两路物理麦克风 PGA 为 24dB，MIC3 参考为 24dB，空闲 MIC4 为 0dB；物理增益编号与 TDM 槽位不同。参考支路含衰减电路；针对 0dB 时参考几乎淹没在底噪中的实测结果，提升的是 MIC3 模拟 PGA，并未对已采集 PCM 直接乘倍数。此值仍需上板确认：参考播放开关对比应改善，且 `clip` 应为 0。

## AEC 实现与限制

参考小智的 [BoxAudioCodec](https://github.com/78/xiaozhi-esp32/blob/main/main/audio/codecs/box_audio_codec.cc)
和 [AfeAudioEngine](https://github.com/78/xiaozhi-esp32/blob/main/main/audio/engines/afe_audio_engine.cc)：
使用官方 codec 驱动；从四槽中取 `MIC1, MIC3参考`，交错送入 ESP-SR `MR` 前端。MIC2 仍采集、打印电平，但不参与处理，先排除其无响应和双麦克风 BSS 对 AEC 验证的影响。播放期间 ES8311 的模拟输出经板上回路进入 ES7210 MIC3，作为与麦克风同步采集的播放参考。
启用 `AFE_TYPE_FD`、`AFE_MODE_HIGH_PERF`、`AEC_MODE_FD_HIGH_PERF`、`aec_filter_length=4`、`AEC_NLP_LEVEL_VERYAGGR`；关闭 SE/BSS、NS、VAD、AGC、唤醒词。启动 pipeline 应只有 AEC，不应再出现 `SE(BSS)`。
DMA 使用 12 个 256 帧缓冲，feed 固定在 core1，播放和 fetch 固定在 core0；新增 `AFE_FEED` 平均/最大处理耗时及每块音频时间预算。缓冲只能吸收短时调度抖动，无法解决持续的吞吐不足。此配置尚需上板检查参考信噪比、运行耗时和丢帧情况，不能视为回声消除已恢复。
feed、fetch、播放使用独立任务；录音与播放同步运行，完成后依次回放原始 MIC1 和 AEC 输出。
ESP-SR 官方约定 AFE 多通道输入按交错格式排列；`MR` 对应一路麦克风加一路播放参考。

此测试覆盖真实板级参考链路与音乐双工处理，但合成旋律测试不能替代不同音源、音量和距离下的上板评估。日志电平也不是 ERLE 指标。

## 看日志定位问题

每秒打印 `MIC1(slot0)`、`MIC2(slot2)`、`REF_MIC3(slot1)`、`NC_MIC4(slot3)` 和 `AEC_OUT`：

- `AC_RMS` 是去除直流后的幅度；`dBFS` 越接近 0 越大。说话时两路 MIC 应有明显变化。
- `DC` 为直流偏移，`peak` 为样本绝对峰值，`clip` 为接近满量程的样本数。持续削顶时降低麦克风增益。
- 播放时 `REF_MIC3(slot1)` 应明显高于静音底噪；空闲 MIC4 数值不用于判断麦克风好坏。
- `REF_PROBE` 对比安静环境中播放开关前后的四个原始槽位。若预期参考 slot1 的 RMS 增幅不足 6dB，打印 `REF_UNVERIFIED`；这是排查提示，不是参考正确性或 AEC 效果的完整判定。不要仅凭音乐播放时非零的参考电平认定回路正常。若其他槽位明显响应音乐，也要核对采集格式和槽位映射。
- `REF_PROBE` 中 16,000 帧应约耗时 1,000ms。`DUPLEX timing` 包含任务收尾，应接近 20 秒。`RX queue overflows` 在测量区间应为 0；非零说明接收队列发生丢帧，会破坏连续音频。初始化期间的溢出不计入这些测量区间。采集直接检查 I2S 返回的实际字节数，避免把不完整缓冲区送入 AFE。
- 出现 `CAPTURE_INVALID` 时，本轮回放仅供诊断，不能用于验证 AEC 是否正常。检查 `AFE_FEED` 是否持续接近或超过 `chunk budget`；MIC2 恢复正常后再单独评估双麦克风模式。
- `REF_MIC3` 始终在底噪附近且不响应播放：核对 ES7210 寄存器和槽位格式，再检查原理图音频页的 OUTP/OUTN 到 MIC3P/MIC3N 支路（R40/R46、R43/R49、C50/C55、C68/C70）以及实际焊接连接。
- 两路 MIC 都不随说话变化：检查 ES7210、MICBIAS12、U13/U14 供电、GPIO46 及共享时钟。
- MIC 有变化但 AEC_OUT 一直为零：提供启动时的 AFE pipeline 日志及这五路电平日志。
- 耳机能回放语音而喇叭不能：采集与 DAC 链路基本工作，继续检查 HT6872 功放/喇叭路径，不要把问题归因于 AEC。

电平日志没有时间对齐与远近端分离，不是 ERLE 指标。当前喇叭不出声的问题不会由创建此工程自动解决。

已进行软件编译验证；实际录音质量、通道映射和扬声器回放仍需上板验证。
