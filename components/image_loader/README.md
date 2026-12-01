# image_loader

设备端 PNG / JPEG 文件加载器，无 LVGL、Python 或显示硬件依赖。
调用 `image_loader_load_luma()`，传入目标尺寸和 L8 输出缓冲；只有源图尺寸完全匹配才解码。
`t_show_png` 传入固定的 **480×800**。组件只读文件，不缩放、不旋转、不生成缓存文件。

处理顺序：读取完整压缩文件 → 根据内容识别格式 → 检查真实宽高 → 校验容器 →
完整解码为 RGBA → 白底合成透明度并转换为 L8 → 释放临时内存。
返回成功后才可提交图像；失败时保留此前显示的画面。

- 支持 PNG 的 RGB、RGBA、灰度、调色板、透明度、16 位采样及 Adam7。
- 支持常见 8 位普通/渐进式 JPEG，扩展名可为 `.jpg` / `.jpeg`。
- 不支持 APNG、12 位/算术编码 JPEG，不执行 EXIF 方向、ICC 或 gamma 转换。
- 文件上限 4 MiB，单轴上限 800，解码器单次分配上限 4 MiB；内存不足返回失败。
  PNG 校验所有 chunk CRC，JPEG 要求完整的末尾 EOI。此检查不承诺识别所有损坏 JPEG。
- 480×800 RGBA 是 1,536,000 字节，输出 L8 是 384,000 字节；
  同时还会使用压缩文件缓冲和解码器临时内存，不能把 RGBA 大小当作总峰值。
  普通 `malloc` 使用项目的 ESP-IDF 堆配置，设备应开启 PSRAM 分配。
- 同步调用，放在图像工作任务中；不要在触摸或 LVGL 事件回调中直接解码。
  加载后向现有显示控制器提交完成的画面，由它管理刷新和屏幕状态。

后端来自 [nothings/stb](https://github.com/nothings/stb)，`stb_image` v2.34，
固定提交 `6b5799bae8a1fe3792691ef4b72ae26434c3e799`；保留原许可证于 `vendor/LICENSE`。
只编译 PNG / JPEG，后端符号私有，避免与其他组件冲突。

本地补丁：撤销上游 `3f9200aae6a557d281cd9ce53a7c5059706d9871` 在渐进 JPEG 中引入的
`!nomore` 提前跳过系数判断。预取遇到下个 marker 时，位缓冲仍可能有合法系数；
该判断使测试图出现少量错误像素。保留其他 v2.34 修复，并以轴长/分配上限限制工作量。
主机测试用独立 Pillow 解码结果检验该问题，未通过放宽像素误差容忍度掩盖它。

验证：在仓库根目录运行 `python debug/t_show_png/tests/run_host_tests.py`。
主机测试需要 GCC 与 Pillow；设备固件和正常 ESP-IDF 构建不需要 Pillow。
