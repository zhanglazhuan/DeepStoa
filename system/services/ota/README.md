# GitHub Release OTA

正式入口：Settings → Update，点击 Check for Update 手动检查，不在开机或开启 Wi-Fi 时自动检查。复用 `debug/t_ota` 实机验证过的逻辑；测试工程现在
直接编译本目录的 `ota_transport.c`，发布包生成也共用 `tools/package_ota_release.py`。

## 数据源

默认读取公开仓库：

```text
https://github.com/zhanglazhuan/DeepStoa/releases/latest/download/manifest.json
```

在 `idf.py menuconfig` → `DeepStoa OTA` 修改默认地址。已有 Settings 的自定义
manifest URL 保留；开机检查已移除，更新只由用户手动检查；仅旧的内置 `192.168.137.1:8000/8010` 开发地址
迁移为空，使用新的 GitHub 默认地址。Settings 持久化结构大小不变。
访问 Release 时不追加版本/MAC 查询参数，不向 GitHub 推导或 POST 升级结果接口。

manifest 必填：`version`、`board`、`chip`、`url`、`size`、`sha256`。
版本必须为数字 `x.y.z`，只安装更高版本；board=`deepstoa-v1.1`、chip=`esp32s3`。
可选字段：`project`（必须匹配当前工程）、`date`、`changelog`、`mandatory`、`min_battery`。
省略 min_battery 时为 30；0 也沿用 30% 的默认门槛。

## 升级流程

1. 检查：工作线程通过 HTTPS 获取 manifest，处理最多 8 次重定向；请求和重定向均不允许降级到 HTTP。
2. 确认：显示新版本、大小、发布说明；实测电量至少达到门槛或充电信号有效，才允许更新。
   电量未知且没有有效充电信号时阻止升级；服务在开始安装前再次检查，避免绕过界面。
3. 下载：流式写入非运行槽，镜像头碎片化也可处理。检查工程名、版本、芯片、精确长度、完整 HTTP 接收和文件 SHA256。
4. 验证：进度先到 95%，显示 Verifying，镜像和启动分区验证成功后才到 100% / READY。
5. 重启：可选择 Restart now 或 Later；Later 保留 READY，重新进入 Update 可继续重启，不重复下载。
6. 首次启动：`ota_init()` 只建立队列/定时器。主界面和必需系统服务初始化后调用
   `ota_mark_system_ready()`，LVGL 定时器运行到 15 秒后检查堆完整性和 NVS，才取消回滚。
   显示/存储启动失败会调用 `ota_reject_pending_boot()`；崩溃或未确认即重启由 bootloader 回滚。
   不以联网成功或 SD 卡插入作为启动确认条件。

网络和 Flash 操作在单一工作任务中执行，不从工作线程调用 LVGL / `lv_async_call()`。
HTTPS 操作超时为 30 秒；流读取遇到 `-ESP_ERR_HTTP_EAGAIN` 时在同一连接继续读取，
连续 3 次读取超时才失败，不重复写入或计算已经接收的字节。真实连接错误或不完整 EOF
仍然失败并保留原启动分区；目前未实现跨连接的 HTTP Range 断点续传。
结果通过队列由 UI 定时器交付；页面退出时取消其检查回调，服务缓存仍可供重新打开页面使用。
进度为原子数据，UI 每秒按变化更新，避免重复触发墨水屏刷新。失败重试会重建进度轮询。
系统时间沿用正式时间服务的 RTC/持久化时间/SNTP，不启动第二套 SNTP；
时间尚未建立时工作线程最多等待 20 秒，然后报告错误，始终保留 TLS 证书验证。

## 构建和发布正式固件

从仓库根目录，在 ESP-IDF 环境中运行。发布版本必须高于设备当前版本，例如：

```powershell
idf.py build
python tools/package_ota_release.py --tag v0.1.1
```

先将根目录 `version.txt` 更新为 `0.1.1`。它是正式工程唯一的版本来源，必须提交到 Git；
构建时拒绝不同的 `PROJECT_VER` 覆盖和 sdkconfig 版本覆盖。旧构建目录若残留版本参数，
运行 `idf.py -U PROJECT_VER reconfigure` 清除后再 build。
脚本从构建信息和镜像中读取实际版本，
不根据 tag 猜版本。可用 `--repo owner/repo` 指定仓库、`--changelog-file release-notes.txt`
提供发布说明、`--min-battery 30` 设置电量门槛。

日常开发不必每次修改都递增版本；准备发布时递增 `x.y.z`（修复递增末位、功能递增中位、
重大变更递增首位）。每个已发布版本对应固定 Git tag 和不可替换的发布附件。
量产批次记录所烧录的版本、Git 提交和固件 SHA256；不同批次可以烧录不同版本，
设备按自身运行固件的版本判断是否有更新。量产首次烧录使用完整串口烧录文件，
后续 OTA 仅使用应用固件 `DeepStoa.bin`，二者来自同一次构建。

输出 `dist/ota/v0.1.1/`：

- `DeepStoa.bin`
- `manifest.json`（project=`DeepStoa`，指向该固定 tag 的固件 URL）
- `SHA256SUMS.txt`

在 GitHub 对应公开仓库创建正式 Release，tag 与脚本参数一致，上传这三个文件，
并将该 Release 设为 latest。默认 OTA 地址读取 latest manifest，但其中固件 URL 固定到 tag，
避免发布期间下载到不匹配的镜像。脚本只生成本地附件，不发布 Release。

**不要用 `t_ota.bin` 代替正式固件**：测试工程名为 `deepstoa_t_ota`，正式工程为 `DeepStoa`。
项目标识检查会拒绝互刷；新打包脚本也检查二进制版本、项目、芯片目标和 3 MiB 容量。
历史固件若没有此次升级逻辑，需先通过串口刷入本版，之后才可测试正式 GitHub OTA。

现有双 OTA 分区、bootloader 回滚和根证书 bundle 继续使用。未启用 Secure Boot / 签名，
同源 manifest 中的 SHA256 是完整性校验，不是发布者数字签名。私有仓库仍需后续增加
asset API 和鉴权适配，并防止 token 被转发至跨域下载目标。

## 验证

```powershell
python debug/t_ota/tools/test_ota.py
python tools/tests/test_ota_service.py
idf.py build
```

主机测试使用实际共用下载核心，覆盖重定向、碎片化镜像、大小和哈希不符、镜像失败、
启动分区切换顺序；服务测试覆盖队列交付、回调取消、电量门槛、重试、稍后重启和启动确认。
端到端仍需在正式 Settings 页面实测正常升级、断网重试、关闭并重开页面、稍后重启，
以及更高版本故意启动失败后的 bootloader 回滚。
