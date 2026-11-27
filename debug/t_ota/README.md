# t_ota — GitHub 公开 Release OTA 测试

独立 ESP-IDF v5.5.3 / ESP32-S3 工程。通过原生 USB Serial/JTAG 控制台操作，
不启动屏幕、触摸、音频或 SD。
下载/校验核心已共用 `system/services/ota/ota_transport.c`；测试与正式工程保留各自工程名，
因此不能互相安装固件。发布脚本共用根目录 `tools/package_ota_release.py`。
先验证公开仓库，私有仓库的 API 鉴权后续单独接入。
**本工程不自动发布 Release、不自动下载或重启升级。**

## 1. 串口刷入基线 0.0.1

在已加载 ESP-IDF 环境的 PowerShell 中：

```powershell
cd D:\Codes\DeepStoa\debug\t_ota
idf.py -D "PROJECT_VER=0.0.1" -D "T_OTA_FAIL_SELFTEST=OFF" build
idf.py -p <PORT> flash monitor
```

沿用根目录 `partitions.csv`：16 MiB Flash、otadata、两个 3 MiB 应用槽。
首次须用完整 `flash`，包含回滚 bootloader、分区表、初始 otadata 和基线应用。
不执行整片擦除；主工程 NVS / FlashDB / SD 数据不主动擦除。
串口刷入会替换设备当前固件和启动选择；恢复主工程请回根目录完整 flash。

## 2. 在设备上配置 Wi-Fi

在监视器输入一行（JSON 支持 SSID 中的空格）：

```text
wifi {"ssid":"your-2.4GHz-wifi","password":"your-password"}
```

保存至设备 NVS 的独立命名空间 `t_ota_wifi` 后自动重启，OTA 后仍沿用。
程序不回显密码；终端若开启本地回显，请自行关闭。Release 二进制不含 Wi-Fi 密码，
不需要编译凭据头文件。NVS 未启用加密，凭据只用于本地测试。
连接获得 IP 后，`check/update` 会等待 SNTP 校时；证书校验始终启用。

## 3. 构建并准备 Release 附件

```powershell
idf.py -B build_update -D "PROJECT_VER=0.0.2" -D "T_OTA_FAIL_SELFTEST=OFF" build
python tools/package_release.py --build-dir build_update --tag ota-test-v0.0.2
```

生成 `dist/ota-test-v0.0.2/`：

- `t_ota.bin`：仅应用镜像。
- `manifest.json`：版本、板型、芯片、固定 tag 下载 URL、准确大小和完整文件 SHA256。
- `SHA256SUMS.txt`：供 PC 端核对。

脚本检查构建信息与镜像内版本、工程名一致，并检查 3 MiB 容量。
默认公开仓库为 `zhanglazhuan/DeepStoa`，可通过 `--repo owner/repository` 替换。
在公开仓库手动创建 tag 为 `ota-test-v0.0.2` 的 Release 并上传这三个附件。
建议测试 Release 标为 prerelease，避免影响正式发布的 latest；设备使用固定 tag，不依赖 latest。
不要上传 merged image、bootloader 或 partition-table 作为 OTA 应用附件。

## 4. 执行 OTA

```text
status
check
update
status
reboot
```

`check` 默认读取：

```text
https://github.com/zhanglazhuan/DeepStoa/releases/download/ota-test-v0.0.2/manifest.json
```

也可临时指定另一个 manifest：

```text
check https://github.com/OWNER/REPO/releases/download/TAG/manifest.json
```

默认地址可在 `idf.py menuconfig` → `GitHub Release OTA test` 中修改。

| 命令 | 行为 |
| --- | --- |
| status | 当前版本、运行/启动分区、镜像状态、内部堆、待升级版本 |
| check [URL] | 获取并验证 manifest，只接受比当前更新的数字 x.y.z 版本 |
| update | 下载缓存的更新，校验完成后选择备用分区；不自动重启 |
| reboot | 仅当更新已就绪时重启 |
| wifi JSON | 保存设备 Wi-Fi 配置并重启 |
| help | 打印命令 |

网络操作在单一工作任务串行执行，队列最多保留 4 个请求。
先等待 `UPDATE_AVAILABLE` 再输入 `update`，等待 `OTA READY` 再输入 `reboot`。

预期日志链路：

```text
UPDATE_AVAILABLE: running=0.0.1 remote=0.0.2
HTTP status=302 ...
HTTP status=200 ...
Image descriptor OK: deepstoa_t_ota v0.0.2
download=...%
SHA256 PASS
OTA READY ... type reboot
PENDING_VERIFY: 15s self-test before confirmation
SELFTEST_PASS
BOOT_TARGET_REACHED: v0.0.2
```

不要求固定重定向次数。采用 `esp_http_client` + `esp_ota_begin/write/end`，
在接收时对原始完整文件流式 SHA256 校验，避免整包占用 RAM。
只允许 HTTPS 和最多 8 次重定向，启用根证书 bundle；不记录临时签名下载 URL。
实际镜像的工程名、版本、ESP 头、芯片兼容性、长度和 SHA256 全部验证通过，
才调用 `esp_ota_set_boot_partition()`。失败时中止写入，不切换启动分区。

## 5. 回滚测试

先成功运行正常 0.0.2，再构建更高版本、故意自检失败的 0.0.3：

```powershell
idf.py -B build_reject -D "PROJECT_VER=0.0.3" -D "T_OTA_FAIL_SELFTEST=ON" build
python tools/package_release.py --build-dir build_reject --tag ota-test-v0.0.3
```

创建独立的公开测试 Release，上传附件。设备执行：

```text
check https://github.com/zhanglazhuan/DeepStoa/releases/download/ota-test-v0.0.3/manifest.json
update
reboot
```

预期新固件输出 `SELFTEST_FAIL intentional`，主动请求回滚；重新进入 0.0.2 后
输出 `ROLLBACK_PASS: rejected v0.0.3, restored v0.0.2`。
正常自检等待默认 15 秒，检查堆完整性和 NVS 可用性后才确认镜像。
不把能否访问互联网作为首次启动自检条件，避免因临时断网误回滚。

## 6. 失败场景

| 场景 | 预期 |
| --- | --- |
| 相同/旧版本 | UP_TO_DATE，不接受 update |
| manifest 404、JSON 无效、板型/芯片错误、字段超长 | CHECK_FAIL |
| 错误 SHA256 | UPDATE_FAIL，启动分区不变 |
| 下载中断、长度不符、超过分区、错误镜像 | UPDATE_FAIL，原运行固件保留 |
| TLS 或 SNTP 失败 | 停止，不关闭证书验证 |
| 新版本首次启动期间重启或故意自检失败 | 回滚至上一个有效镜像 |

负面测试附件使用新的文件名（例如 `manifest-bad-sha.json`），保留正常发布附件不变。
测试中断后可重新 `check/update`，当前实现从头下载，不支持断点续传。
SHA256 验证完整性；本测试未启用 Secure Boot / 固件签名，不将同源 manifest 哈希当成固件签名。

## 后续私有仓库

URL、manifest、下载和启动验证已经分层。后续需增加 GitHub Release asset API 解析、
设备端凭据注入和鉴权头策略，且不能把 GitHub token 转发给跨域重定向目标。
这一步不是单纯换 URL；当前固件和发布脚本均不需要 GitHub token。

## 主机回归测试

```powershell
python tools/test_ota.py
```

使用实际的 manifest 解析和下载代码，模拟 HTTP、Flash 和 mbedTLS 调用，检查
版本、字段、重定向、碎片化镜像头、数据完整性检查及失败时不切换启动分区。
发布脚本另以 Python 标准库验证实际文件 SHA256 和镜像内版本。
主机测试不替代实机 HTTPS 下载、Flash 写入和 bootloader 回滚测试。
