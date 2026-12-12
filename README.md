# ESP32-C6 办公室节能控制网关

面向 `ESP32-C6-DevKitC-1-N8`、Aqara D1 单火三开 `QBKG25LM`、LG 红外空调、DS3231、BH1750、SHT31 与 433 MHz 遥控器的独立办公室节能控制系统。当前维护的网关目标是 **Stage 5**（硬件诊断）和 **FULL**（完整功能），另有独立的 ESP32-C6 Zigbee Router 子项目；运行不依赖 Aqara 网关、Zigbee2MQTT、Home Assistant、外部 MQTT 或常开 PC。

> 安全警告：QBKG25LM 直接连接市电。安装、拆卸和测量必须断电，并由具备资质的电工执行。ESP32 开发板不能与开关的市电端子有任何电气连接；两者只通过 Zigbee 通信。

## 接手开发

从 [当前状态](docs/STATUS.md)、[交接指南](docs/HANDOVER.md) 和 [文档索引](docs/INDEX.md) 开始。Windows 用 `build-stage5.bat` 或 `build-full.bat`；Linux / Codex Cloud 见 [构建与环境](docs/CLOUD_ENVIRONMENT.md)。机器人客户端独立维护在 [xiaozhi-esp32](https://github.com/cylim76/xiaozhi-esp32)，通过局域网控制 API 与网关联动。

## 可行性结论

- ESP32-C6 集成 2.4 GHz Wi-Fi 与 IEEE 802.15.4，ESP Zigbee SDK 自 0.5.4 起明确加入了 C6 单芯片 Wi-Fi/Zigbee gateway coexist 支持。本工程启用 `CONFIG_ESP_COEX_SW_COEXIST_ENABLE`，Wi-Fi 使用 `WIFI_PS_MIN_MODEM`，并调用 `esp_coex_wifi_i154_enable()`。
- 这不是“同时双接收”：C6 的两个协议共享射频和单天线，由软件仲裁分时使用。Espressif 对正式 Wi-Fi Zigbee 网关仍推荐 ESP32-S3 + ESP32-H2 双 SoC/双天线，以获得同时接收能力。因此本方案在功能上可行，但高 Wi-Fi 占空比、弱信号和拥挤 2.4 GHz 环境下的丢包率/配对率必须在现场验证。
- 当前主线固定为 **ESP-IDF 5.5.4 + esp-zigbee-lib 2.0.5**，Coordinator 与专用 Router 都使用同一代 2.x API。ESP-IDF 5.5.1 仅作为历史构建记录保留；Stage 1～4 的旧二进制已从当前树移除，但仍可从 Git 历史恢复。
- 上游资料把 QBKG25LM 的 Zigbee model 标识为 `lumi.switch.l3acn3`，并通过标准 ZCL On/Off Cluster `0x0006` 控制。`state_left` 等只是 Zigbee2MQTT 的上层属性名，不是 Zigbee 命令。端点编号及其左/中/右关系必须由本项目的 Stage 3 在实机上采集，不能直接照搬上游映射。
- 经验证的开源转换器还会向 Aqara 厂商 Cluster `0xFCC0`、属性 `0x0009`（UINT8）、厂商码 `0x115F` 写入 `1`。Stage 3 只记录 Active Endpoints、Simple Descriptors 和 Cluster；Stage 4 也只有在用户根据实机日志明确确认三个不同的 On/Off server 端点后，才解锁控制和执行该初始化。

官方依据：

- [ESP Zigbee SDK 发布说明](https://github.com/espressif/esp-zigbee-sdk/blob/main/RELEASE_NOTES.md)
- [ESP-IDF ESP32-C6 RF coexistence](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c6/api-guides/coexist.html)
- [Espressif mDNS 组件文档](https://github.com/espressif/esp-protocols/blob/master/docs/mdns/en/index.rst)
- [QBKG25LM 转换器定义](https://github.com/Koenkk/zigbee-herdsman-converters/blob/master/src/devices/lumi.ts)
- [Aqara 自定义 Cluster/属性定义](https://github.com/Koenkk/zigbee-herdsman-converters/blob/master/src/lib/lumi.ts)
- [QBKG25LM 设备资料与配对步骤](https://www.zigbee2mqtt.io/devices/QBKG25LM.html)

## 已实现功能

- 首次启动提供临时 WPA2 配置热点；完成 STA 配网后热点关闭。
- 移动端配置页写入 Wi-Fi SSID/密码和至少 12 位的管理密码，随后重启为 STA 模式。
- Wi-Fi 断线指数退避自动重连；串口打印连接状态和 IPv4 地址。
- STA 地址由 DHCP 获取；联网后发布可配置的 `http://<设备名>.local` mDNS 地址，默认 `http://lightgw.local`。页面同时显示 IPv4、STA MAC 和 RSSI，mDNS 不可用时可继续使用当前 IPv4。
- 运行中长按 BOOT 3 秒，或从管理页确认「重新配置 Wi-Fi」，即可开启临时 WPA2 热点。网关试连并获取 IP 后才保存新网络，保留管理认证和 Zigbee 配对。
- 管理密码使用随机盐 + PBKDF2-HMAC-SHA256 保存；新凭据使用 8,192 次迭代，旧版 120,000 次凭据在首次成功登录后异步迁移。控制页面使用表单登录和仅存于 RAM 的会话令牌，避免 ESP32-C6 在每个 API 请求上重复执行高成本派生。
- 管理页支持版本化 JSON 配置备份/恢复：覆盖 56 条定时、两组 LG OFF 码及 BH1750/SHT31/RainMaker 非敏感扩展设置，导入采用 SHA-256 校验、两阶段确认及 `runtime_nvs` 掉电回滚日志；不会导出密码、RainMaker 凭据、Zigbee 密钥/配对/端点映射。
- Coordinator 建网、180 秒允许入网、设备 announce、Active Endpoint/Simple Descriptor/model 发现。
- Stage 3 的 QBKG25LM 诊断发现模式；Stage 4 的三路映射人工确认门禁、On/Off 控制、初始状态读取、属性上报和命令后回读。
- Web、调度器和后续云端入口统一经过 Device Control Service；每个命令拥有 ID，并区分 `PENDING`、`SENT`、`CONFIRMED`、`FAILED` 与实际状态 `UNKNOWN`。
- 网关提供独立的局域网设备控制 API，可供未来的小智机器人调用三路照明、全部照明及已学习的空调场景。机器人密钥只显示一次，NVS 仅保存 SHA-256 摘要；接口、认证和命令结果语义见 [本地控制 API](docs/guides/LOCAL_CONTROL_API.md)。
- 当前维护和发布的网关固件仅为 **Stage 5** 与 **FULL**。Stage 1～4 的历史兼容源码不再作为构建或发布目标；自动检查只构建 Stage 5、FULL 和生产 C 测试固件。
- Zigbee 状态按 IEEE/短地址/端点隔离并记录更新时间；过期、回读超时、设备重新 announce 或短地址复用时，旧 OFF 不得确认本次关灯成功。
- Zigbee 2.x 栈网络数据保存在 `zigbee_nvs` 分区；升级时从旧 `zb_storage` 非破坏迁移，旧分区保留用于回退。应用设备表、Wi-Fi 和定时设置保存在 NVS。
- 左/中/右、全部灯光、空调 1、空调 2、空调组各自最多 8 条计划；每条保存目标、启用状态、时分、星期、有限重试及补执行窗口。灯光使用目标端点的明确 OFF，空调只重放已确认保存的 OFF 学习码。
- DS3231 可选 RTC 使用原生 I²C 驱动，检查 OSF 后才恢复 UTC。系统时间一经 RTC、NTP 或管理员手动设置验证有效，不会因 Wi-Fi 离线而过期；每天北京时间 02:00 尝试 NTP，并在成功后回写 RTC。
- Web 时间管理区显示北京时间、UTC、来源、有效性、RTC/OSF、最近及下次 NTP；管理员可在无互联网时手动设置 ESP32 与在线的 DS3231。
- 默认定时关闭，启动/重启不会主动改变继电器状态。
- Stage 5 使用 ESP-IDF 原生 RMT：GPIO19 学习解调后的原始 mark/space，连续三次稳定后才允许确认；GPIO18 通过异步队列重放，支持两组关机码、可调载波/占空比和独立空调定时。
- 红外码存放于 Stage 5 专用 64KB NVS 分区。38kHz 是默认配置/估计值，不会被标记为接收头实测载波；页面严格区分“任务已提交”“RMT 已发送”和“空调实际状态未知”。
- Stage 5 的 GPIO20 可连接 3.3 V 供电的 RXB5 433 MHz OOK 接收器；RMT RX 提供固定 RAM 原始波形采集、三帧一致性学习及 EV1527/PT2262 候选识别。Web“遥控器”页最多保存 6 个单按键遥控器，每个可独立配置单击、双击、长按对应出口/企划/会议室/全部照明的明确开或关，也可选「单键开关」在每次独立短按时切换指定照明；普通接收和按键动作不写 Flash。硬件接线和验收见 [RF433 测试计划](docs/testing/RF433_TEST_PLAN.md)。
- Web 诊断页显示 Free Heap、Minimum Free Heap、Largest Free Block、每个 FreeRTOS 任务的 Stack High Water Mark，以及固定容量的关键内存事件；每 60 秒也会把资源摘要写入串口日志。

## 工程结构

```text
main/
  main.c                 初始化顺序
  stage_config.h         单源码 Stage 1～5 功能边界
  diagnostics.c          Heap、任务栈、关键内存事件、复位和最近错误诊断
  backup_restore.c       JSON 导入导出、范围检查、事务日志与启动回滚
  backup_integrity.c     SHA-256 完整性校验
  settings.c             NVS、PBKDF2 管理密码、定时配置
  wifi_manager.c         首次/重新配网、DHCP、mDNS、STA 重连
  rtc_manager.c          DS3231 I2C、UTC 读写和 OSF 检查
  time_manager.c         北京时间、NTP、RTC/手动时间来源和有效性
  web_server.c           鉴权 HTTP API
  zigbee_manager.c       Coordinator、发现、Aqara 协议、端点反馈
  zigbee_state_cache.c   多设备/端点隔离、有效期、回读超时
  device_control.c       Web/调度器共用的异步命令队列
  device_state.c         命令生命周期与结果历史
  local_api_auth.c       机器人 API 密钥摘要、轮换与撤销
  local_api_token.c      API 密钥格式、SHA-256 与恒定时间校验
  scheduler.c            唯一自动关闭执行器、有限重试/补执行
  ir_receiver.c          RMT RX、长帧采集、LG 候选识别
  ir_transmitter.c       RMT TX、载波、原始码重放和安全限制
  ir_storage.c           两组红外码与空调定时的独立 NVS
  ir_manager.c           三次学习、带任务 ID 的异步发射与结果
  rf433_decoder.c        433 MHz OOK 原始帧与常见协议候选识别
  rf433_gesture.c        单击、双击、长按的消歧状态机
  rf433_storage.c        六个遥控器编码与动作的版本化 NVS 存储
  rf433_manager.c        GPIO20/RMT RX、三帧学习、动作分派与诊断状态
  web/index.html         内置移动端页面
config/
  sdkconfig.*            Stage 5 与固件变体配置
  partitions/            NVS、应用、Zigbee、IR 与 coredump 分区表
router/                  独立 Zigbee Router 子项目、脚本和依赖缓存
docs/                    架构、指南、设计与测试文档
firmware/                Stage 5、FULL 与 Router 可烧录发布文件
```

完整文档导航见 [文档索引](docs/README.md)。

## 构建环境

建议从干净目录安装固定版本，不使用系统中其他 IDF：

当前 Windows 工作目录统一整理为：

```text
D:\RPA\ESP32\
  projects\
    esp32lightctl\   网关、Router 与 RF433 源码
    ai_robot\        预留的小智机器人项目
  tools\
    esp-idf-5.5.4\   当前主线开发环境
    esp-idf-5.5.1\   历史兼容环境
    drivers\         USB 串口驱动
    references\      参考源码
    archives\        SDK/组件下载归档
```

日常只构建最终 FULL 固件时，直接在项目目录运行 `build-full.bat`。脚本会自动定位上述 ESP-IDF、Ninja 和 ESP32-C6 工具链，并只使用 `build-full` 构建目录。Stage/Variant 脚本仍保留用于回归和诊断，不需要在本地长期保存其构建目录。

### Windows

```bat
git clone --recursive --branch v5.5.4 https://github.com/espressif/esp-idf.git D:\RPA\ESP32\tools\esp-idf-5.5.4
cd /d D:\RPA\ESP32\tools\esp-idf-5.5.4
set IDF_GITHUB_ASSETS=dl.espressif.cn/github_assets
install.bat esp32c6
export.bat

cd /d D:\RPA\ESP32\projects\esp32lightctl
build-full.bat
```

### Linux/macOS

```sh
git clone --recursive --branch v5.5.4 https://github.com/espressif/esp-idf.git ~/esp/esp-idf-v5.5.4
cd ~/esp/esp-idf-v5.5.4
./install.sh esp32c6
. ./export.sh

cd /path/to/esp32lightctl
idf.py -B build-stage5 -D LIGHTGW_STAGE=5 build
idf.py -B build-full -D LIGHTGW_VARIANT=FULL build
```

Component Manager 会严格解析 `main/idf_component.yml` 中的 `esp-zigbee-lib =2.0.5` 和官方 `mdns =1.14.1`。本地已经下载的 `managed_components` 可用于离线构建，但不会提交到 Git；干净克隆会按上述固定版本下载依赖。不要把约束改成 `*` 或直接使用 SDK main 分支。

### 本地编译验证记录

历史和当前构建记录保存在 [构建说明](docs/guides/BUILD.md)。2026-12-03 已使用 ESP-IDF 5.5.4 与 `esp-zigbee-lib 2.0.5` 对当前 Stage 5 和 FULL 执行真实编译；[firmware/SHA256SUMS.txt](firmware/SHA256SUMS.txt) 对应仓库内当前发布文件。编译成功不等同于本次二进制已经完成全部硬件回归。

Phase A 的控制边界见 [系统架构](docs/architecture/ARCHITECTURE.md) 和 [设备控制](docs/architecture/DEVICE_CONTROL.md)。可烧录 C 测试工程位于 `tests/phase_a_app`。

构建目标的 `idf.py size` / `size-components` 结果、运行时内存测试方法、RainMaker 前后基线与 8 MB 双 OTA 候选规划见 [内存资源报告](docs/testing/MEMORY_RESOURCE_REPORT.md)。静态构建结果不代表运行时内存余量已经通过硬件验证。

Flash/NVS 写入点、分区用途、非破坏性恢复策略和迁移风险见 [存储审计](docs/testing/STORAGE_AUDIT.md)；本轮编译、QEMU C 测试、接口检查及未验证项见 [质量测试报告](docs/testing/QUALITY_TEST_REPORT.md)。开发修改后应运行 `check-all.bat`；它会执行源码存储策略检查、Web/变体接口检查、时间模型、JavaScript 解析、C6 测试固件以及 Stage 5/FULL 的 build/size/size-components。Node.js 不在 PATH 时通过 `NODE_EXE` 指定完整路径。

模块化构建见 [固件变体](docs/architecture/FIRMWARE_VARIANTS.md)，运行时启停见 [扩展模块管理](docs/architecture/MODULE_MANAGEMENT.md)，传感器接线与语义见 [传感器接线](docs/guides/SENSOR_WIRING.md) 和 [环境监测](docs/design/ENVIRONMENT_MONITORING.md)，安全移除与回退见 [回退说明](docs/architecture/ROLLBACK.md)。RainMaker Classic 的设计、账户绑定和实测边界见 [RainMaker 设计](docs/design/RAINMAKER_DESIGN.md)、[RainMaker 设置](docs/guides/RAINMAKER_SETUP.md) 和 [RainMaker 测试计划](docs/testing/RAINMAKER_TEST_PLAN.md)。软件构建状态与真实云端/硬件状态必须分开记录。

配置备份格式、敏感数据排除项、事务回滚和更换开发板后的重新配对流程见 [配置备份与恢复](docs/guides/BACKUP_RESTORE.md)。

本轮 P0～P6 遗漏审计和逐项验收见 [遗漏审计](docs/architecture/OMISSION_AUDIT.md)；软件、模拟、构建及资源结果见 [质量测试报告](docs/testing/QUALITY_TEST_REPORT.md) 和 [构建说明](docs/guides/BUILD.md)，实物项目只在 [硬件测试记录](docs/testing/HARDWARE_TEST_RECORD.md) 中登记。

## USB 烧录与监控

### Windows 驱动和一次性准备

1. 使用支持数据传输的 USB 线，先在 Windows“设备管理器 → 端口 (COM 和 LPT)”确认端口号。
2. 乐鑫原厂板的原生 USB 口通常由 Windows 10/11 自动识别为 USB Serial/JTAG；能够出现 COM 端口时不需要重复安装驱动。
3. 使用 CP2102/CP2102N USB-UART 的副厂板需要 Silicon Labs CP210x Universal Windows Driver；使用 CH340/CH341 的板需要相应 WCH 驱动。应以板载 USB-UART 芯片型号为准。
4. 安装 ESP-IDF 5.5.4 及 ESP32-C6 工具链。本仓库脚本会优先自动加载 `D:\RPA\ESP32\tools\esp-idf-5.5.4`；也可以在新命令行窗口手动执行其 `export.bat`。

当前电脑的示例目录：

```bat
cd /d D:\RPA\ESP32\projects\esp32lightctl
call D:\RPA\ESP32\tools\esp-idf-5.5.4\export.bat
```

### 主网关

先按需编译，再烧录。FULL 是日常使用目标，Stage 5 用于硬件诊断：

```bat
build-full.bat
flash.bat COM9 full
monitor.bat COM9 full
```

如果仓库内已有预编译 `firmware/full` 文件，可直接执行 `flash.bat COM9 full`。普通 `flash` 不擦除 NVS、Zigbee 持久化分区或定时配置。

验证 Stage 5 时使用：

```bat
build-stage5.bat
flash.bat COM9 stage5
monitor.bat COM9 stage5
```

### 专用 Zigbee Router

Router 是独立固件，不使用 Stage/Variant 命令。当前示例端口为 COM8：

```bat
router\build.bat
router\flash.bat COM8
router\monitor.bat COM8
```

仓库的 `firmware/router/` 同时保存三个预编译文件及 SHA-256；因此只需要恢复现有 Router 时，可下载仓库后直接执行 `router\flash.bat COM8`。脚本优先使用 `router/build`，没有构建目录时自动使用预编译文件。

只有第一次把一块普通/旧网关开发板转换成 Router 时才使用：

```bat
router\flash.bat COM8 fresh
```

`fresh` 会清除**所指定端口开发板的整个 Flash**，包括原组网数据。必须先核对 COM 端口，严禁对办公室主网关使用。已经入网的 Router 日常升级只执行不带 `fresh` 的命令，以保留其网络身份。详细入网、状态和测试边界见 [Zigbee Router 指南](docs/guides/ZIGBEE_ROUTER.md)。

### 图形化烧录工具

也可使用 Espressif Flash Download Tool 或经过确认的卖家工具。每种固件都必须使用自己构建目录中的三个匹配文件，不能把主网关和 Router 的应用或分区表混用。

| 地址 | 主网关 FULL | Zigbee Router |
|---:|---|---|
| `0x0000` | `firmware/full/bootloader.bin` | `firmware/router/bootloader.bin` |
| `0x8000` | `firmware/full/partition-table.bin` | `firmware/router/partition-table.bin` |
| `0x10000` | `firmware/full/esp32c6_light_gateway.bin` | `firmware/router/esp32c6_zigbee_router.bin` |

建议参数：ESP32-C6、8 MB、DIO、80 MHz、460800 baud；线材或串口不稳定时降为 115200 baud。烧录地址由当前分区表确定，若以后分区表变更，应以对应构建目录中的 `flash_args` 为准，不要凭经验猜测地址。

### 下载模式、监视和清除警告

脚本通常会自动复位进入下载模式。若一直停在 `Connecting...`：按住 **BOOT**，短按 **RESET**，松开 **BOOT** 后重新执行烧录。正常运行不需要按住 BOOT，也不应永久短接下载引脚。

Linux 示例：

```sh
idf.py -p /dev/ttyACM0 flash monitor
```

退出 monitor：`Ctrl+]`。

以下命令会彻底清除主网关的 Wi-Fi、管理密码、设备表和 Zigbee 网络，并要求所有设备重新配对；除明确执行恢复出厂/重新建网外不要使用：

```bat
idf.py -p COM7 erase-flash flash monitor
```

## 首次配置

1. 打开串口监视器，寻找类似日志：

   ```text
   W wifi: Provisioning AP 'LightGW-A1B2C3' started
   ```

2. 手机连接该热点，浏览器打开网关提示的配网页。
3. 输入办公室 Wi-Fi、设备名称（默认 `lightgw`）、管理用户名和至少 12 位管理密码。设备名仅允许小写字母、数字和中间连字符，例如 `lightgw-office1`。固件不会在日志或状态 API 中回显 Wi-Fi 密码。
4. 点「试连并保存」。网关拿到 IP 后才保存并重启，失败时可以在配网页重试。串口出现 DHCP 地址和 `mDNS started` 日志，在同一局域网访问 `http://<设备名>.local`；若客户端或网络不支持 mDNS，则使用日志/页面显示的当前 IPv4。
5. 在页面内的管理员登录表单输入刚设置的凭据。旧固件升级后的第一次登录可能需要约两分钟完成一次旧哈希校验；成功后会异步迁移，后续登录和 API 请求不会重复执行旧版高成本校验。

更换 Wi-Fi 时，在网关正常运行后长按 **BOOT（GPIO9）约 3 秒**，或在管理页「网络访问」点「重新配置 Wi-Fi」。连接 `LightGW-XXXXXX` 后，用原管理员账号登录，只需填写新的 Wi-Fi 名称和密码。若试连时手机因热点换信道而断开，请重新连接热点后打开网关提示的配网页。在试连成功前重启网关，可恢复尝试原来的 Wi-Fi。

如果办公室 Wi-Fi 使用开放认证、WPA-Enterprise/802.1X、强制门户或仅 5 GHz，本版 STA 配置不适用。当前阈值为 WPA2-PSK，WPA2/WPA3 personal mixed AP 可按现场结果调整。

办公室部署多台网关时必须分配不同设备名，例如 `lightgw-office1`、`lightgw-office2`。`.local` 解析依赖客户端 mDNS 支持、局域网组播和防火墙策略；解析失败不是 HTTP 服务失效，应改用页面或串口显示的 DHCP IPv4。

## QBKG25LM 配对与测试

1. 先按 [测试计划](docs/testing/TEST_PLAN.md) 完成 Wi-Fi/Web 和 Coordinator 基础检查，并确认页面显示 Zigbee PAN、信道 15。
2. 点击“开放配对 180 秒”。
3. 在 QBKG25LM 上长按按键约 10 秒，直到蓝灯闪烁后停止，松手等待。如果它仍属于旧网，必须先从旧 Coordinator 删除或执行设备复位。
4. 串口应依次看到：

   ```text
   Device announce short=0x....
   DIAG short=0x.... active_endpoint=...
   DIAG short=0x.... ep=... input_cluster=0x0006
   QBKG25LM model found at 0x....; control remains locked until physical channel mapping is confirmed
   ```

5. 保存 Stage 3 完整日志，确认三个 On/Off server 端点及其与左/中/右继电器的实际对应关系。仅在 Stage 4 页面再次输入并明确确认该映射后，开关控件才会解锁。
6. 用实体按键切换三路，确认页面在数秒内随 `0x0006/OnOff` 属性报告更新。
7. 断开 ESP32 USB 电源 30 秒再上电：确认 PAN ID/设备仍在、不自动改变灯状态，并能重新读取三路状态。
8. 配置多条关灯时间（例如每天 17:00、19:30、20:30、21:30、23:59），逐条确认当天仅执行一次；获得可信时间后断开办公室网络，确认计划继续按北京时间执行。没有可信 RTC/NTP/手动时间时必须跳过。
9. 连续执行至少 200 次三路切换，同时对网页做刷新/局域网 ping；记录命令超时、Zigbee 重试、Wi-Fi 断线和 coredump。

## 无线共存验证建议

- 本工程默认 Zigbee 信道 15（`main/app_config.h`）。部署前用 Wi-Fi 扫描和 802.15.4 抓包确认现场干扰；常见做法是在 Wi-Fi 信道确定后选择重叠较少的 Zigbee 15、20 或 25。
- Zigbee 网络形成后不要只修改固件信道常量；已有设备不会自动迁移。测试阶段可 `erase-flash` 后重建网络。
- 在办公室 AP 满负载下载、空闲、弱信号三个条件下分别测试入网和开关延迟。单芯片/单天线无法保证与双芯片网关相同的并发接收性能。
- 若出现大量 `NO_ACK`、入网失败或实体按键上报丢失：先固定 Wi-Fi 2.4 GHz 信道、降低 Wi-Fi 流量、调整 Zigbee 信道和天线位置；仍不满足指标时，硬件层面的可靠方案是双 SoC/双天线，而不是在应用层无限重试。

## 安全边界

- 临时配网热点当前使用固件内置的固定 WPA2 配网口令，只在首次/重新配网期间开启，配网完成即关闭；管理密码只保存 PBKDF2 派生值。固定热点密码方便现场维护，但安全性低于随机一次性密码，因此不应让配网热点长期开放。
- 当前页面的表单登录和 RAM 会话令牌提供**访问控制**，但 HTTP 本身不是 TLS。登录时凭据仍以明文 HTTP 在局域网传输，同网段主动嗅探者可能获得凭据。生产网络应使用受信 VLAN/访客隔离，或另行设计 HTTPS/安全反向代理。
- 配置导出/导入只允许在受信局域网、隔离 VLAN 或其他安全通道使用；SHA-256 能检测文件损坏但不是防恶意修改的数字签名。
- 默认开发构建的 NVS 没有静态加密，Wi-Fi 密码会由 ESP-IDF Wi-Fi/NVS 组件保存在 flash。若“安全保存”包含对拆机读取 flash 的防护，量产前必须启用 ESP32-C6 Flash Encryption，并按 Espressif 的量产流程保护/烧录 eFuse 密钥。该过程可能不可逆，本工程不会在普通 `flash` 命令中擅自烧 eFuse。
- 不要把管理密码、Wi-Fi 密码或量产密钥提交到源码、`sdkconfig.defaults` 或日志。

## 已验证与未验证边界

本仓库只会把成功完成的本机构建记录为“编译验证”。以下行为必须有实体 `ESP32-C6-DevKitC-1-N8 + QBKG25LM + 办公室 AP` 才能确认，不能由编译代替：

- QBKG25LM 不同固件批次是否都接受 `0xFCC0/0x0009=1`；
- 三路实体按键是否每次产生标准 On/Off 属性报告；
- 单火负载类型、最小功率、防闪烁模式和断电恢复表现；
- 现场 RF 环境中的长时间共存可靠性；
- NTP/DNS/防火墙策略与办公室 Wi-Fi 的兼容性。
- 客户端、交换机/AP 和防火墙对 mDNS 组播的支持，以及断线重连、DHCP 地址变化后的解析更新。

遇到问题请保留从复位开始的完整 `idf.py monitor` 日志，尤其是 Zigbee announce、Simple Descriptor、read/report response、Wi-Fi disconnect reason 和 backtrace。

Stage 5 的低压接线、电源边界和红外硬件验证分别见 [红外接线](docs/guides/IR_WIRING.md) 与 [红外测试计划](docs/testing/IR_TEST_PLAN.md)。LG 协议识别结果只是候选判断，最终必须以学习码重放和空调实际响应为准。

DS3231 接线、电平风险、UTC/北京时间规则及手动设置流程见 [RTC 时间管理](docs/guides/RTC_TIME.md)。不同成品模块的上拉和充电电路并不相同，连接前必须检查。

统一硬件验证状态见 [硬件测试记录](docs/testing/HARDWARE_TEST_RECORD.md)。不得因固件成功生成而把未执行的实体测试改成 `PASS`。
