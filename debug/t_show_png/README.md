# t_show_png — SD PNG / JPEG 显示测试

独立 ESP-IDF / ESP32-S3 测试：**从 SD 读取图片，检查 480×800，整图解码后显示。**
不做设备端缩放或流式解码，不在固件内嵌图片，不启动主工程的 Wi-Fi / LVGL / 触摸任务。
复用 `debug/t_display/main/epd_display.c`，不修改 `drivers/gdem0397t81p`。

## SD 文件

将尺寸已经处理好的图片放到 SD 卡：

```text
/.deepstoa/wallpaper/images/
    wallpaper01.png
    wallpaper02.jpg
    wallpaper03.jpeg
```

设备挂载后对应 `/sdcard/.deepstoa/wallpaper/images`，扩展名不区分大小写，按文件名排序，
最多读取 128 个普通文件，不递归子目录。缺卡或目录不存在时打印原因并退出，不格式化 SD。

- 只接受实际像素 **宽 480、高 800**；其他尺寸跳过，打印真实宽高。
- PNG：RGB、透明、灰度、调色板、16 位和 Adam7 均可；透明部分合成到白底。
- JPG/JPEG：支持常见 8 位普通与渐进式 JPEG。
- 根据文件内容识别格式，不能通过改后缀绕过格式/尺寸检查。
- 文件上限 4 MiB；损坏或不支持的图片跳过。暂不支持 APNG、12 位/算术编码 JPEG、
  EXIF 自动旋转和色彩配置转换；请提前将方向处理正确。

流水线：SD 完整压缩文件 → 头信息/尺寸校验 → 完整 RGBA 解码 → L8 亮度 → 屏幕位平面。
480×800 RGBA 约 1.46 MiB；还需要压缩文件缓冲、解码临时内存、384,000 字节 L8 和
144,000 字节显示位平面，因此启用 PSRAM。解码逻辑在可复用的 `components/image_loader`。

每张有效图片依次显示黑白抖动和四灰度，刷新后让面板休眠，静置 12 秒。
最后保留画面，按 RESET 重播。串口记录解码、转换、刷屏耗时。
`PASS` 表示软件调用成功，画质、方向和保持效果仍需实机观察。
`idf.py menuconfig` → `PNG display test` 可调整目录、静置时间及循环模式。

## 构建与运行

加载 ESP-IDF 5.5.3 环境后：

```powershell
cd D:/Codes/DeepStoa/debug/t_show_png
idf.py build
# 用户自行烧录和查看日志：
idf.py -p COM16 flash monitor
```

构建不运行图片处理脚本，不依赖 Pillow。固件运行不需要 Python。

```text
3 PNG/JPEG files in /sdcard/.deepstoa/wallpaper/images; only 480x800 accepted
... wallpaper01.png: PNG SD=... bytes, 480x800; full-decode=...ms convert=...ms
SHOW ... mode=MONO (ordered dithering)
SHOW ... mode=4-GRAY
SKIP ... (1632x2720): code=3 Dimensions must match the display exactly; resizing disabled
```

## 可选的电脑端样图准备

`assets/wallpaper` 中的现有原图是 1632×2720，直接复制会被拒绝。
可自行用图片编辑器导出 480×800，或在电脑上运行以下辅助脚本（需要 Pillow）：

```powershell
python debug/t_show_png/prepare_assets.py assets/wallpaper debug/t_show_png/build/sdcard/.deepstoa/wallpaper/images
```

此脚本只生成便于复制到 SD 的普通 PNG，不修改原图，不生成固件资源或 bit 文件。
将生成的 `images` 内文件复制到 SD 的 `/.deepstoa/wallpaper/images/` 即可。

## 主机验证

```powershell
python debug/t_show_png/tests/run_host_tests.py
```

需要 GCC 与 Pillow，直接编译并运行真实 C 加载器/像素转换器。
覆盖 PNG 各颜色类型、透明度、16 位、Adam7、普通/渐进 JPG、尺寸拒绝、错误文件、
PNG CRC、内存分配限制以及屏幕位平面排列，并确认原图不被改写。
