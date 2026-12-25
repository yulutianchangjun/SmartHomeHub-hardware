# SmartHomeHub 固件 — ESP32 本地配网、EMQX MQTT 5.0 与本地自动化

本目录是 SmartHomeHub 终端的 ESP32（`esp32dev`，Arduino framework）固件。它保留了
Phase 2–4 已实现的风扇控制、环境采样与 `telemetry`、运行配置、DEVICE 本地自动化及
MQTT 5.0 线上协议，Phase 7 增加设备本地配网/NVS 与抽象接口；**Phase 8 再增加
B1/B2/B3 本地面板、SSD1306 离线状态显示、WS2812B 氛围灯和配网页预填**。Phase 8
没有增加新的线上消息类型，也没有改变协议 schema 或后端行为；线上仍只有既有主题
与消息契约。详细边界见 [PHASE8_VERIFICATION.md](../docs/development/PHASE8_VERIFICATION.md)。

**网络拓扑（不是“固件连 Spring 后端”）**

```text
ESP32 固件 ── Wi-Fi STA ── MQTT 5.0（明文 TCP）──▶ EMQX MQTT Broker ◀── MQTT ── Spring Boot 后端
       ╰──────────── 不访问任何 HTTP API；没有后端地址或登录配置 ────────────╯
```

固件是 **EMQX 的 MQTT 客户端**。配网里填写的 `brokerHost` / `brokerPort` /
`brokerUsername` / `brokerPassword` 都是 EMQX（或部署者提供的兼容 MQTT 5.0 broker）
的地址和凭据，**不是** Spring Boot 服务的地址、端口或登录凭据。设备与后端只通过
EMQX 的主题交换业务消息；固件不调用后端的 HTTP API，也不负责部署或配置 EMQX。
代码中名为 `EmqxBrokerConfig` / `kEmqxBrokerConfig` / `config.emqxBroker` 的类型与
字段表达的就是这一边界。`APP_MQTT_HOST` 和配网页的 `brokerHost` 可以是 EMQX 的
可配置域名（裸主机名）或局域网 IPv4；**默认值为空**，仓库不包含真实 Wi-Fi/MQTT
密码、固定局域网地址或公共 broker。当前只支持明文 MQTT TCP（常见为 1883），
不支持 `mqtts://`、TLS/8883、WebSocket 或 HTTP。

**配网入口（真实 ESP32 路径）**：首次启动若没有有效 NVS 网络记录且编译期默认值
也不可用，设备**不会停住或卡死**，而是打开无密码的临时 SoftAP 和内置 WebServer
配网门户（`Esp32WifiProvisioning`，使用 Arduino-ESP32 自带的 `WebServer`、
`DNSServer`，未新增第三方依赖）。用手机或电脑连接该 AP，在浏览器中填写 Wi-Fi、
EMQX broker、deviceId、SNTP，保存后写入 NVS、回读校验并重启。正常运行时可在
115200 串口输入 `provision` 重新打开配网，`clear` 清除 NVS 网络记录；也支持
`help`、`status`、`reboot`。详见下文“配置与本地配网”。

**验证边界（请先读）**：截至 Phase 8，本轮在 Windows 本机只完成了 `pio test -e host`
（**93/93**）与 `pio run -e esp32dev` 交叉编译。**没有**烧录、串口真机启动、连接
真实 EMQX、手机浏览器操作配网门户、真实 Wi-Fi 关联/DHCP、SNTP 校时、MQTT
握手/PUBACK、LWT 或 GPIO 电压测量；也**未实测** I²C 传感器、LD2410C、SSD1306、
WS2812B、实体按键或 NVS 掉电恢复。详细数字和未验证项见下。

模块概览：`src/main.cpp` 仍是 19 行，`setup()` / `loop()` 仅调用 `app::App::instance()`
的 `begin()` / `loop()`。共享纯逻辑在 `lib/app_core`；ESP32 硬件适配在 `src/app/`。
host Unity 用例共 93 个：Phase 2 15、Phase 3 15、Phase 4 15、Phase 7 21、Phase 8 新增 27。

## 目录

| 路径 | 内容 |
| --- | --- |
| `platformio.ini` | 固定 pioarduino `55.03.313`（Arduino-ESP32 `3.3.13`）；`esp32dev` 与 `host` 两个 env |
| `src/main.cpp` | 最小入口（19 行）：`setup()` / `loop()` 仅调用 `app::App::instance().begin()` / `loop()` |
| `include/app/App.h`、`src/app/App.cpp` | 顶层单例：安全上电、启动选择（NVS/编译默认/配网门户）、通过接口驱动 Wi-Fi/时钟/存储/MQTT；流程编排、配网模式、串口命令、遥测和自动化调度、重连退避 |
| `include/app/AppConfig.h`、`src/app/AppConfig.cpp` | 集中、类型化的**编译期默认值**与校验：引脚、Wi-Fi/SNTP、`EmqxBrokerConfig`、设备 ID、MQTT 调优。默认无凭据、无 broker 地址 |
| `include/app/Esp32Clock.h`、`src/app/Esp32Clock.cpp` | `IClock` 的 ESP32 实现：`millis()`、实时/运行时钟、硬件随机数 |
| `include/app/Esp32NvsStore.h`、`src/app/Esp32NvsStore.cpp` | `INvsStore` 的 ESP32 实现：包装 Arduino `Preferences` 字节块读写 |
| `include/app/Esp32WifiProvisioning.h`、`src/app/Esp32WifiProvisioning.cpp` | `IWifiProvisioning` 的 ESP32 实现：临时 SoftAP + DNS + WebServer 门户（GET `/`、POST `/save`、POST `/clear`） |
| `include/app/WifiTime.h`、`src/app/WifiTime.cpp` | 实现 `IWifiLink`：Wi-Fi STA 连接、掉线重连踢线与 SNTP 校时门禁 |
| `include/app/MqttTransport.h`、`src/app/MqttTransport.cpp` | 实现 `IMqttTransport`：wolfMQTT 2.2.0 的 MQTT 5 CONNECT/LWT、QoS1、收包重组；使用 `EmqxBrokerConfig` |
| `include/app/FanControl.h`、`src/app/FanControl.cpp` | 上电安全输出：GPIO26 风扇（仅 `begin()`/`setPower()`）与 GPIO25 蜂鸣器（只拉低）；不碰 GPIO12 |
| `include/app/SensorHub.h`、`src/app/SensorHub.cpp` | ESP32 传感器适配层：共享 I²C、AHT20/BMP280/BH1750、LD2410C OUT（仅 GPIO27 布尔输入） |
| `include/app/ConfigStore.h`、`src/app/ConfigStore.cpp` | Arduino `Preferences`：运行配置 `appliedVersion` + 两个间隔，magic/layout/CRC32、回读校验；不使用配网键 |
| `include/app/AutomationStore.h`、`src/app/AutomationStore.cpp` | Arduino `Preferences`：automation 原始快照/版本，独立键与 CRC；不使用配网键 |
| `lib/app_core/src/app/IClock.h`、`INvsStore.h`、`IWifiLink.h`、`IMqttTransport.h`、`IWifiProvisioning.h` | “类似 Java interface”的纯声明：应用层依赖的抽象端口，各有真实 ESP32 实现与 host fake |
| `lib/app_core/src/app/ProvisioningConfig.{hpp,cpp}` | 配网设置解析/严格校验与版本化 NVS 记录编解码（双 CRC32、字段顺序、长度上限） |
| `lib/app_core/src/app/ProvisioningStore.hpp`、`ProvisioningStore.cpp` | NVS 配网存储：staging→擦除旧记录→写新记录→回读校验/失败回退；`resolveStartupNetwork()` 启动选择 |
| `lib/app_core/src/app/ProvisioningSession.hpp`、`ProvisioningSession.cpp` | 门户与 App 共用的 host 可测编排：表单→校验→保存/清除→延迟重启调度 |
| `lib/app_core/src/app/ReconnectScheduler.hpp`、`ReconnectScheduler.cpp` | wrap-safe 重连退避（1 s 起翻倍、60 s 上限、0–25% 抖动、链路事件重置） |
| `lib/app_core/src/app/LocalControl.{hpp,cpp}` | Phase 8 host 可测面板状态机：40 ms 去抖、B1/B2/B3 菜单与确认/取消、15 s 超时、颜色/亮度预置、OLED 八行文案 |
| `include/app/Esp32Buttons.h`、`src/app/Esp32Buttons.cpp` | Phase 8 三个按键输入（B1=GPIO32、B2=GPIO33、B3=GPIO12，低有效内部上拉），只上报去抖后按下沿 |
| `include/app/Esp32OledDisplay.h`、`src/app/Esp32OledDisplay.cpp` | Phase 8 SSD1306 128×64 I²C（与传感器共享 21/22）显示适配，0x3C/0x3D 探测，无屏不阻塞 |
| `include/app/Ws2812AmbientLight.h`、`src/app/Ws2812AmbientLight.cpp` | Phase 8 单像素 WS2812B（GPIO23）适配，按 ambientPower/亮度缩放并去重 |
| `lib/app_core/src/app/Protocol.{hpp,cpp}`、`CommandHandler`、`Telemetry`、`SensorMath`、`ConfigController`、`TelemetryRuntime`、`Automation` | Phase 2–4 原有共享逻辑，保持协议形状与语义；host 可编译 |
| `lib/wolfMQTT/` | 随仓库携带的 wolfMQTT `2.2.0` 源（GPL-3.0-or-later），启用 `WOLFMQTT_V5` |
| `include/secrets.example.h` | 可选的编译期预置示例，复制为被忽略的 `include/secrets.h`；无真实密钥。**日常配网不编辑此文件** |
| `test/test_protocol/test_main.cpp` | Phase 2 Unity host 用例 15 个 |
| `test/test_phase3/test_main.cpp` | Phase 3 Unity host 用例 15 个 |
| `test/test_phase4/test_main.cpp` | Phase 4 Unity host 用例 15 个 |
| `test/test_phase7/test_main.cpp` | 本轮 Phase 7 新增 21 个 host 用例：表单解析/校验、NVS 记录完整性、存储失败注入与回退、启动选择、非阻塞会话/重启、重连、接口可替换性 |
| `test/test_phase8/test_main.cpp` | Phase 8 新增 27 个 host 用例：去抖、按钮状态机、超时、颜色/亮度确认与预览、OLED 菜单/传感器无效读数/`Presence`、配对；`test_phase8` 可通过 `pio test -e host -f test_phase8` 单跑 |
| `scripts/load_build_config.py` | 可选：从 `APP_*` 环境变量注入编译宏，并补 Arduino-ESP32 Networking include 路径；不设置 env 不会失败 |
| `scripts/validate_outputs.py` | 用 `jsonschema` 校验 `.pio/schema-validation/*.jsonl` 中的样例载荷 |
| `.gitignore` | 忽略 `.pio/`、`include/secrets.h`、`*.log` 等生成物 |

## 构建、测试与烧录

前置：PlatformIO Core（本机 `6.2.1`）、Python（JSON Schema 校验另需
`pip install jsonschema`）。首次构建要从网络下载固定版本的 pioarduino 工具链。

```powershell
cd E:\Demo\school_demo\graduation_thesis\hardware_code
$pio = 'E:\DevTools\platformIO\Home\penv\Scripts\pio.exe'

# 1) 实际固件编译（默认配置没有任何真实凭据）
& $pio run -e esp32dev

# 2) 全部 host 单元测试（4 个 suite）
& $pio test -e host

# 可选：只跑本轮配网/接口测试
& $pio test -e host -f test_phase7

# 3) 校验 Phase 2–4 已生成的载荷样例（协议 builder 未改）
python scripts/validate_outputs.py

# 可选：仅在上板时执行；本轮没有执行
# & $pio run -e esp32dev -t upload
# & $pio device monitor -b 115200
```

`pio run -e esp32dev` 使用 `extra_scripts = pre:scripts/load_build_config.py`。
该脚本只在环境变量存在时注入 `APP_*` 编译宏，并把 Arduino-ESP32 3.x 的
`libraries/Network/src` 加入 include 路径。**不设置任何环境变量也能编译**；这样
的默认二进制没有 Wi-Fi SSID 和 broker 地址，首次启动会按设计进入本地配网门户。
上板调试请打开 115200 串口查看实际 AP 名、门户 URL 和 `[config]`/`[mqtt]` 日志。

### 本地验收记录（2026-12-23，Windows，本轮，仅编译与 host 测试）

| 命令 | 结果 | 证据 |
| --- | --- | --- |
| `pio test -e host` | **PASSED**（最终复跑）：66/66 用例通过；`test_protocol` 15（3.86 s）、`test_phase3` 15（4.00 s）、`test_phase4` 15（3.78 s）、`test_phase7` 21（3.83 s），总计 15.465 s | `.pio/phase7-host-test-final.log` |
| `pio run -e esp32dev` | **SUCCESS**（最终增量重建），退出码 0，耗时 29.40 s；此前全量构建 44.61 s，构建日志未发现 warning/error | `.pio/phase7-esp32-build-final.log`；`.pio/build/esp32dev/firmware.bin` |

固件尺寸与内存（最终一次 `pio run -e esp32dev` 的 PlatformIO 输出）：

- RAM：**15.9%**（**52,196** / 327,680 bytes）；Flash：**88.6%**（**1,161,154** /
  1,310,720 bytes）。
- `firmware.bin`：1,182,944 bytes；`firmware.factory.bin`（合并镜像）：1,248,480 bytes。
- 实际使用的平台/工具链仍为 pioarduino `esp32dev @ 55.3.313`、
  `framework-arduinoespressif32 @ 3.3.13`、`framework-arduinoespressif32-libs @ 5.5.0`、
  `toolchain-xtensa-esp-elf @ 14.4.0+20261030`、`tool-esptoolpy @ 5.6.0`、
  `ArduinoJson @ 7.4.3`。

本轮只验证了**默认配置**的编译与 host 测试：`APP_WIFI_SSID=""`、`APP_MQTT_HOST=""`，
没有执行 `upload`，没有重新执行 `APP_*` 环境变量覆盖构建，也没有验证真实网络。
`.pio/` 是生成物且被 git 忽略，上述日志是本机工作区证据，不是 CI 记录。
host 测试（包括 `test_phase7`）只链接 `lib/app_core` 并用 fake 时钟/存储/门户/传输，
**不编译或运行 `src/main.cpp`、`src/app/*.cpp` 适配层**；适配层只通过了 ESP32 交叉编译。
`validate_outputs.py` 校验的是既有 C++ builder 生成的 JSON 样例，不是 ESP32 二进制；
本轮未改变线上协议或样例生成器。

## 配置与本地配网（凭据不入库）

### 三步走：上电 → 手机/电脑配网 → 保存重启

1. **第一次启动**：若 NVS 没有有效网络记录，且编译期默认值也不可用（仓库默认即
   如此），固件在 `App::begin()` 中先完成风扇/蜂鸣器上电 LOW 安全输出，然后进入
   **非阻塞配网模式**。它开启一个临时、**开放（无 WPA 密码）**的 SoftAP，SSID 为
   `SmartHomeHub-Setup-` + ESP32 eFuse MAC 末 6 位大写十六进制；准确名字以 115200
   串口的 `[provision] SoftAP SSID=...` 为准。此时不启动 Wi-Fi STA、SNTP 或 MQTT，
   主循环持续处理门户请求（门户启动失败每 3 s 重试，不阻塞）、串口和看门狗。
2. **连接并打开门户**：手机或电脑连接该临时 AP（手机提示“无互联网”时选择保持
   连接），浏览器通常会自动弹出 captive portal；若不自动弹出，打开串口打印的
   `http://<设备AP地址>/`（ESP32 默认通常是 `http://192.168.4.1/`）。固件内置
   WebServer 在 80 端口提供页面，DNSServer 将查询导向配网地址；没有额外安装依赖。
3. **填写并保存**：表单字段如下。点击“保存并重启”会 `POST /save`；解析、校验、
   写入并回读验证 NVS 成功后才在约 1.5 s 后重启；失败页面返回 400，旧 NVS 记录
   不变，不会把非法值写入。1.5 s 待重启窗口内配置被锁定，不再接受保存/清除。
   重启后，设备以保存的凭据连接 Wi-Fi STA，待 SNTP 校时成功后连接所填的 **EMQX
   MQTT broker**（不是 Spring 后端），沿用 Phase 2–4 的协议流程。

| 门户字段（POST form key） | 规则（门户与编译期默认共用同一套校验） |
| --- | --- |
| `wifiSsid`（必填） | 1–32 字节，可打印，区分大小写 |
| `wifiPassword`（可空） | 留空=开放 Wi-Fi；否则 8–63 个可打印 ASCII 或 64 位十六进制。不回显、不记录 |
| `brokerHost`（必填） | **EMQX MQTT broker** 的裸主机名或 IPv4，最长 253；不带 `mqtt://`、端口、路径、空白或 `@ ? # /`；可以为 LAN 地址或可配置域名。提示占位 `broker.emqx.io` 只是占位，**不是默认连接值** |
| `brokerPort`（必填） | 十进制 1–65535；表单默认 `1883`。必须是 EMQX 的**明文** MQTT 监听端口（本固件无 TLS） |
| `brokerUsername` / `brokerPassword`（可空） | 各自最长 128；EMQX 侧配置的 MQTT 凭据，允许匿名时留空（仅开发）。不是 Spring 登录凭据；不回显/不记录 |
| `deviceId`（必填） | 3–32 位小写字母/数字/连字符，字母数字开头；默认占位 `esp32-main`。须与后端登记一致，用于 `smarthome/v1/devices/<id>` 主题及 `device-<id>` clientId |
| `sntpServer`（默认 `pool.ntp.org`） | 非空裸主机名或地址，最长 253；用于 SNTP 校时门禁 |

应用层把请求体交给与 host 测试共用的 `ProvisioningSession` / `parseProvisioningForm`：
精确支持上述 8 个 `application/x-www-form-urlencoded` 键；未知、重复、空/畸形字段、
末尾多余 `&`、超 4096 字节的请求体都被拒绝，且只有完整校验成功后才替换输出。
门户 HTML 使用 `<input type="password">` 且不回填任何凭据；结果页只显示固定文案和
“字段+规则”的错误，不回显值。固件不把表单体、Wi-Fi 密码或 MQTT 密码写入串口日志。

### 重新配网、清除与串口命令

串口（115200，8N1）在正常模式和配网模式都非阻塞读取，每次一行（≤96 字节；超长
丢弃，`\r` 忽略；命令去首尾空白并转小写）：

| 串口命令 | 行为 |
| --- | --- |
| `help` | 列出 `help`、`status`、`provision`、`clear`、`reboot` |
| `status` | 配网模式显示门户状态/AP/URL/最后错误；正常模式显示 online、deviceId、`EMQX broker=host:port`、Wi-Fi/broker 凭据是否已配置和 `credentials=hidden`，不打印任何密钥 |
| `provision` | 正常模式下关闭 STA/MQTT 会话并进入配网模式，打开 SoftAP 门户（已打开时仅打印现有 AP/URL）；用于重配 Wi-Fi 或 broker |
| `clear` | 正常模式：删除 NVS 网络记录并回读确认后进入配网模式；若删除校验失败则报告失败、配置不变。配网模式下：交给门户同一个清除流程，成功后约 1.5 s 重启；重启后若没有有效编译期默认值则再次进入配网，若编译期默认值有效则使用它。待重启锁定期不可重复清除 |
| `reboot` | 刷新串口并重启 |

门户页面另有“清除已保存的配置”按钮 → `POST /clear`（带浏览器确认框）。清除只
删除配网键 `net_cfg` 和生产暂存键 `net_cfg_new`，不触碰 Phase 4 的运行配置
`runtime_cfg`、`automation_cfg`。无有效 NVS 且无有效编译期默认时，任何重启都会
再次进入配网模式。**安全边界**：临时 AP 是开放热点，门户是本地明文 HTTP；仅在
近距离、可信环境、短时间内使用，保存后设备自动重启关闭 AP；不适用于公共 Wi-Fi。
NVS 中的凭据是明文存储（未启用 Flash/NVS 加密），依赖设备物理访问控制；写读校验
与回退只保证持久化一致性，不提供加密。

### NVS 保存/加载/回退细节

- 最新有效网络记录保存于 `Preferences` 命名空间 `smartenv` 的 key `net_cfg`；
  写入时先写 `net_cfg_new` 并回读比对，再擦除旧的 `net_cfg` 并确认不存在，随后写
  新的 `net_cfg`、回读逐字节比对，最后删除 staging。若擦除后写入/回读失败，则
  回滚恢复旧记录（无可恢复记录时删除 live key）。若存储持续故障导致回滚写入/删除
  也失败，函数仍返回失败且 App 不采用新配置，但无法保证下一次启动看到的残留状态；
  fake 故障注入覆盖的是回滚成功路径，未验证真实掉电/介质损坏下的恢复能力。
  `clear()` 删除两个键并验证两者均不存在，幂等；失败不会报告成功。
- 记录是固定 36 字节小端头 + 7 个长度前缀字节字段（顺序为 `wifiSsid`、
  `wifiPassword`、`brokerHost`、`brokerUsername`、`brokerPassword`、`deviceId`、
  `sntpServer`），最大 926 字节；头部带 magic `0x53455037`、layout 1、头自身
  CRC32 与载荷 CRC32。加载时逐项核对长度、CRC、截断/尾随字节并重新跑完整字段
  校验；无效负载不会部分采用，缺失/损坏/IO 错误不会破坏调用者的输出。
- 启动选择 `resolveStartupNetwork()`：**有效 NVS 记录优先**；否则尝试编译期默认值，
  仅当整体校验通过才使用（日志标 `compiled defaults`）；两者都不可用时进入配网，
  日志仅报告出错字段规则，不回显值。损坏的 NVS 不会被直接信任，也不会让主循环停住。
- `ProvisioningSession::poll()` 在门户未运行时立即返回；会话延迟重启用 `IClock`
  的 wrap-safe 差值，host 测试覆盖毫秒计数回绕。`App::serviceProvisioningLoop()`
  每轮仅 poll 一次或有界地检查重试时刻，并 `delay(2/5 ms)` 让出 CPU。

### 编译期默认值（可选，仅预置安装/开发）

日常使用无需改代码或创建 secrets；直接烧录默认固件，通过门户配置。若要在没有 NVS
记录时直接使用预置配置（例如镜像烧录前预置测试 broker），可用以下编译期入口。
优先级（高→低）：

```text
运行时有效 NVS 配网记录  >  编译期默认值（环境变量 APP_* > include/secrets.h > AppConfig.h 默认值）  >  本地配网门户
```

`APP_MQTT_HOST`、`APP_MQTT_PORT`、`APP_MQTT_USERNAME`、`APP_MQTT_PASSWORD`、
`APP_DEVICE_ID`、`APP_SNTP_SERVER` 的默认值分别是 `""`、`1883`、`""`、`""`、
`"esp32-main"`、`"pool.ntp.org"`；`APP_WIFI_SSID`、`APP_WIFI_PASSWORD` 默认为空。
`APP_FIRMWARE_VERSION` 当前为 `0.4.0-p4`。`include/app/AppConfig.h` 是唯一集中定义
编译期默认值的地方；`APP_MQTT_HOST` 可为 EMQX 的局域网 IPv4 或可配置域名，只写
裸主机名或 IPv4（`mqtt://`、`host:port`、路径和其余非法格式会被启动校验拒绝）。
**不要填 Spring Boot 后端地址。** 不要把真实 Wi-Fi/MQTT 密码提交到仓库；仓库内
只有 `include/secrets.example.h` 的占位文本。

方式一（可选）：复制示例后编辑本地被忽略的头文件：

```powershell
Copy-Item include\secrets.example.h include\secrets.h
# 编辑 include\secrets.h；不要把 include\secrets.h 提交。只修改自己本地需要的预置项。
# 还必须填写有效的 APP_MQTT_HOST 等 Wi-Fi/broker 项，否则启动校验失败仍会进入配网。
```

方式二（可选，优先级最高，不会回写源码）：在构建前设置需要的环境变量，未设置的项
回落到 secrets.h/默认值：

```powershell
$env:APP_WIFI_SSID = 'your-ssid'
$env:APP_WIFI_PASSWORD = 'your-wifi-password'
$env:APP_MQTT_HOST = 'your-emqx-host.example'   # EMQX broker 裸主机名或 IPv4，不是后端 HTTP
$env:APP_MQTT_PORT = '1883'                     # EMQX 明文 MQTT 监听端口
$env:APP_MQTT_USERNAME = 'device-esp32-main'
$env:APP_MQTT_PASSWORD = 'your-emqx-mqtt-password'
& 'E:\DevTools\platformIO\Home\penv\Scripts\pio.exe' run -e esp32dev
```

`load_build_config.py` 接受的字符串键为 `APP_WIFI_SSID`、`APP_WIFI_PASSWORD`、
`APP_MQTT_HOST`、`APP_MQTT_USERNAME`、`APP_MQTT_PASSWORD`、`APP_DEVICE_ID`、
`APP_SNTP_SERVER`、`APP_FIRMWARE_VERSION`（脚本不验证字符串内容，启动时统一用配网
相同规则校验）。整数键 `APP_MQTT_PORT`（1–65535）与 `APP_HEARTBEAT_INTERVAL_MS`
（5000–600000）由脚本按十进制解析，越界/非整数会在构建时报错。字符串或编译期默认值
不完整/非法时，固件只打印规则错误并进入非阻塞配网门户，**不会停在不动或连接未知
broker**。本轮未测试任何真实凭据或 `APP_*` 覆盖构建。

## 引脚与上电安全

唯一依据：`docs/hardware/GPIO_MAPPING.md`。

| 信号 | GPIO | 有效电平 | 固件行为 |
| --- | --- | --- | --- |
| 风扇控制 | GPIO26 | 高 = 开 | `FanControl::begin()` 最先尽量写 LOW、设 OUTPUT、再锁存 LOW；仅 `fan.setPower` 经 `FanControl::setPower()` 会改变它 |
| 有源蜂鸣器 | GPIO25 | 高 = 响（原理图注释为 S8050 NPN 驱动） | 启动即写 LOW 并保持，不提供远程蜂鸣器能力 |
| B3 / strapping | GPIO12 | — | 固件不 `pinMode`、不读写、不初始化 |
| 共享 I²C 总线 | SDA=GPIO21，SCL=GPIO22 | — | `SensorHub::begin()` 以 `SensorConfig` 的 100 kHz 初始化 `Wire`，扫描 0x08–0x77 并记录发现的地址；不改变 GPIO26/25 安全输出 |
| LD2410C OUT | GPIO27 | **未验证**：配置默认假设高 = 存在（`presenceActiveHigh=true`） | 仅 `pinMode(27, INPUT)` + `digitalRead(27)` 得到布尔 presence；**不启用 UART2、不碰 GPIO16/17、不解析距离** |

`FanControl::begin()` 在配置校验和联网之前执行：两个输出先写 LOW 再使能输出锁存，
GPIO26 有外部下拉，GPIO25 没有外部下拉故优先拉低。启动默认 `DeviceState.fanPower=false`。
`FanControl::setPower()` 用 `gpio_set_level` 写 GPIO26，返回非 `ESP_OK` 时结果为 failure，
不更新 `fanPower`。**上电瞬间的真实毛刺/电平与带载能力未在硬件上测量。**

**没有实现/驱动**：ambient_light 的灯控/PWM 调节、buzzer 响铃、display、mode 切换。
它们在 `state` 中仅报告 `DEVICE_STATE.md` 的默认安全值，不代表已实现这些外设。
Phase 3 的 illuminance 遥测来自 BH1750 环境光传感器，与可控 `ambient_light` 状态无关。

## Phase 3：传感器层、遥测与运行配置

### 传感器驱动（仅编译验证；以下硬件事实均未经真机确认）

- **共享 I²C**：SDA=GPIO21、SCL=GPIO22、100 kHz；启动时扫描地址并逐条打印
  `[i2c] found address 0x..`，仅作为现场确认线索，不代表本仓库已实际扫描到这些器件。
  SSD1306 等其它总线上器件不在此阶段驱动。
- **AHT20 温湿度**（`SensorConfig.aht20Address=0x38`，典型值）：探测需读 status
  `0x71`；校准位 `0x08` 未置位时发 `0xBE 0x08 0x00` 初始化并等待后复查。每次采样发
  `0xAC 0x33 0x00`，约 90 ms 后读 7 字节帧（status + 5 data + CRC）；帧解码检查 CRC-8
  （多项式 `0x31`、初值 `0xFF`）、busy 位及校准位，再按 datasheet 公式换算成 °C / %RH。
  CRC/状态失败时 temperature 与 humidity 同时变 invalid。
- **BMP280 气压**：启动时读 `0xD0` 芯片 ID 确认为 `0x58`；`bmp280Address=0` 时按
  `0x76`→`0x77` 顺序探测。读 0x88..0x9F 的 24 字节 calibration 并解析 12 个系数；
  采样时强制模式 `0xF4=0x25`、`0xF5=0xA0` 配置，读 `0xF7` 起的 6 字节 burst，
  用 Bosch 双精度公式及 `t_fine` 补偿压力。**内部 ADC 温度只参与压力补偿，绝不当作
  空气温度上报**；对外只有 pressure（hPa）。
- **GY-302 / BH1750 照度**（`bh1750Address=0x23`）：初始化上电 `0x01`、连续高分辨率
  模式 `0x10`；每次读 2 字节原始值并按 `raw / 1.2` 转 lux。`0xFFFF` 视为传感器
  overflow 的 invalid 读数。
- **LD2410C**：只使用 GPIO27 的 OUT 布尔电平 `digitalRead`，不外接 UART 初始化代码，
  也不发送任何 UART 命令；GPIO16/17 从未被配置。`presenceActiveHigh` 默认 `true`
  **只是常见模块的假设**，须上板确认；若有效电平相反，改 `kSensorConfig` 该字段后重编。

`SensorHub` 的 `startSample()` 触发后由 `poll()` 在 ≥90 ms 后收样，不阻塞主循环里的
命令处理/MQTT 轮询。总线错误、CRC/状态失败、设备不在线或超出 schema 范围时：
**只有对应 metric** 写为 `valid=false`（代码如 `SENSOR_UNAVAILABLE`、`SENSOR_BUS_ERROR`、
`SENSOR_INVALID_FRAME`、`SENSOR_OUT_OF_RANGE`），不带任何旧值；其它可读 metric 照常
有效，安全控制与既有命令通道不因传感器故障改变。失败的器件会在下一次采样开始时尝试
重新初始化（初始化中含少量 delay 的 Arduino 调用，未在真机测其耗时）。

### 遥测发布（`telemetry/environment`）

- 主题：`smarthome/v1/devices/<deviceId>/telemetry/environment`，QoS1，**不 retain**。
  只有 Wi-Fi、SNTP 与 MQTT 在线后（`App::runOnlineLoop`）才采样/发布；SNTP 校时失败
  或 MQTT 断开时不采样、不排队、不补发。每次重新上线时调度器锚定到当前时刻，
  第一帧新遥测在下一个 `telemetryIntervalMs` 后发送，重连不会发出旧缓存值。
- 信封：`schemaVersion="1.0"`、新 UUID 的 `messageId`（`esp32-<uuidv4>`）、
  `timestamp`=当前 UTC epoch ms、`source="esp32"`、`type="telemetry"`、`data`。
  `data` **总是包含全部 5 个** metric 对象：`temperature`(celsius)、`humidity`(percent)、
  `pressure`(hPa)、`illuminance`(lux)、`presence`(boolean, unit=`boolean`)。
  每项含 `unit`、`valid`，仅 `valid=true` 时含 `value`；`valid=false` **没有 value**。
  范围限制与 `telemetry.schema.json` 一致（温度 −40..85，湿度 0..100，气压 300..1100，
  照度 0..65535）；NaN/越界在 builder 里再次归一为 invalid。
- 默认每 **`telemetryIntervalMs=5000` ms** 一帧；运行时由 config 调整
  （2000–3600000 ms）。调度是单次在途采样、不追赶；从触发采样时刻算下一周期。
  长轮询（200 ms）和采样窗口可能带来调度抖动，这不是硬实时周期保证。
- 每个 invalid metric 在上报该帧 telemetry 后尝试发一条 `sensor_fault` event：
  `source="esp32", type="event"`、`data.eventType="sensor_fault"`、`severity="WARN"`、
  `metric=<该 metric 名>`、`code`、`message`，符合 event schema。**同一 metric 两条
  `sensor_fault` 至少间隔 30 s**（首次可立即发）；不同 metric 各自限流；只有成功发布
  才计入限流窗口。故障恢复后不发额外事件，下一帧 telemetry 的 `valid=true` 即表示恢复。

### 配置、NVS 与 `config_applied`

- 订阅 `config`（retained，QoS1）不变。`ConfigController` 按 config/envelope schema
  严格解析：只允许 `configVersion`、`telemetryIntervalMs`(2000–3600000)、
  `heartbeatIntervalMs`(5000–600000)，必须是整数、范围内、无额外字段；
  `source="backend"`、`type="config"`、schemaVersion/timestamp/id 等均校验。
- **版本门禁**：仅 `configVersion` 严格大于当前 `appliedVersion` 的新配置才校验/应用/
  写 NVS。相等或更小的版本不改配置、不写 NVS，但仍回一条 `config_applied`
  `success=true`，其中 `data.configVersion` 是**当前已应用版本**。首次启动默认
  `appliedVersion=0`（无持久化配置），不会对外伪称已应用版本。
- **失败语义**：若更新版本校验失败，或 NVS 写入/回读失败，则回
  `config_applied success=false`、`data.error.code="CONFIG_APPLY_FAILED"`，旧配置与
  旧 `appliedVersion` 保持不变。`data.configVersion` 在新版本号本身合法时为该候选版本；
  版本字段缺失/非法时回退为当前已应用版本（当前为 0 时用 1，满足 schema 的 ≥1）。
  若入站信封缺少合法 `messageId` 则无法关联，只记录日志忽略、不发送 event；
  有合法 `messageId` 但其它 envelope/payload 字段不合法则按失败回执。
- `config_applied` 通过 `event` 主题（QoS1、不 retain）发布；是 event 信封：
  `data.eventType="config_applied"`、`severity="INFO"`（成功）或 `"ERROR"`（失败）、
  `success`、`configVersion`；成功且省略 `error`，失败包含
  `error={"code":"CONFIG_APPLY_FAILED","message":"..."}`。**顶层 `correlationId` 必须等于
  收到的 config 信封的 `messageId`**，每条回执使用新的 `messageId`。
- 应用顺序：先完成校验并写入 NVS（写入后回读比对 magic/layout/CRC/范围）→ 更新内存
  配置（`telemetryIntervalMs` 立即影响调度器；`heartbeatIntervalMs` 用于后续心跳）→
  发 `config_applied`。持久化失败不会先改内存。若配置已落盘但回执发布失败，传输层会
  断开重连；broker 重发 retained config 时因版本相同按“重复版本”再回一次
  success=true（不会重复写 NVS/改值）。QoS1 只保证设备到 broker 的一跳，非端到端事务。
- **NVS**（Arduino `Preferences`）：命名空间 `smartenv`，键 `runtime_cfg`，固定 24 字节
  记录（magic `0x53454333`、layout 1、reserved、appliedVersion、telemetryIntervalMs、
  heartbeatIntervalMs、CRC32 IEEE），只保存这一份必要运行配置，不保存传感器校准/风扇
  状态/命令去重缓存。启动时若记录缺失、损坏或校验失败，回退到默认
  `appliedVersion=0`、`telemetryIntervalMs=5000`、`heartbeatIntervalMs=APP_HEARTBEAT_INTERVAL_MS`
  （默认 30000）。**NVS 真机掉电恢复未验证。**
- `automation` 已纳入 DEVICE 本地自动化引擎（见下一节）。除 `fan.setPower`、config
  应用与本地规则触发的 fan 动作外无新增远程控制，也不发布任何未定义协议主题。

## Phase 4：DEVICE 本地自动化（仅编译与 host 测试）

### 输入、版本门禁与 NVS

- 订阅主题 `smarthome/v1/devices/<deviceId>/automation`（QoS1，retained 由 broker
  保留）。只接受 `source="backend"`、`type="automation"`、`schemaVersion="1.0"` 的
  envelope，并校验合法 `messageId`/`timestamp` 与 `data.automationVersion`、`rules`。
  完整快照校验包括：规则数 `≤16`、ruleId 合法且不重复、字段类型/未知字段拒绝、
  指标和操作符合法、迟滞约束（`eq`/`ne` 的非零迟滞拒绝；`presence` 只允许 `eq`/`ne`
  且无迟滞）、动作白名单与参数形状、动作能力掩码。通过后按
  `priority ASC, ruleId ASC` 排序保存。
- 动作白名单为六种：`fan.setPower`、`ambient_light.setPower`、
  `ambient_light.setBrightness`、`ambient_light.setColor`、`buzzer.setPower`、
  `display.setPower`。**本固件当前只启用 `fan.setPower`**
  （`kFanOnlyAutomationCapabilities`）；其余五种只在解析器里按协议校验，不启用不代表
  能执行。收到需要这些未启用能力的规则时整份快照失败为
  `AUTOMATION_APPLY_FAILED`，不会部分应用。
- 参数形状：布尔动作 `{"value":true|false}`；亮度 `value` 整数 0–100；
  `setColor` 为嵌套 `{"value":{"r":0..255,"g":0..255,"b":0..255}}`。注意文档
  `AUTOMATION_PROTOCOL.md` 正文表格写亮度 1–100，而其引用的 `command.schema.json`
  中 `paramsBrightness` 为 0–100；本实现采用 JSON Schema 的 0–100，并在此记录差异。
- 版本语义（attempt 的 `acknowledge` 需能从入站信封可靠提取 `messageId` 和
  `automationVersion`，否则按协议忽略、不算可回执快照）：
  - `candidate > applied`：完整校验与能力检查；仅当 NVS 持久化成功并回读一致后，
    才以新快照替换、`automationVersion` 追平到新版本并重置全部规则运行态；automatic
    模式下立即用当前有效采样缓存评估（评估产生的动作/事件见下）。随后回
    `automation_applied success=true`。校验失败或持久化失败：保留旧快照、旧版本、
    旧运行态，回 `automation_applied success=false`，`error.code="AUTOMATION_APPLY_FAILED"`；
    失败回执里的 `automationVersion` 为尝试但未生效的候选版本（无法取得合法候选时用
    当前已应用版本，最低为 1）。
  - `candidate == applied` 或 `candidate < applied`：幂等回
    `automation_applied success=true`，`automationVersion` 为当前已应用版本；**不重置
    运行态、不重放、不写 NVS、不回退**。
- `automation_applied` 发到 `event` 主题（不 retain，QoS1），顶层
  `correlationId` **等于入站 automation 消息的 `messageId`**；data 含
  `eventType="automation_applied"`、`severity`（成功 INFO，失败 ERROR）、
  `automationVersion`、`success`；只有失败才带
  `error={"code":"AUTOMATION_APPLY_FAILED","message":"..."}`，成功省略 error。
- **NVS 持久化**（`AutomationStore`，Arduino `Preferences`）：命名空间 `smartenv`，
  独立键 `automation_cfg`；存储已应用快照的原始 JSON 正文（上限 4096 字节）及
  `automationVersion`。二进制记录含 magic `0x53454134`、layoutVersion 1、payload
  长度、header CRC32 与 payload CRC32；写入后回读比对并校验 CRC。启动时只有在长度、
  magic/layout、CRC、再次严格解析且 `automationVersion` 一致时才恢复该快照（按当前
  能力重新校验）；记录缺失、损坏、超限或不再满足能力时视为未持久化，恢复为空快照
  `automationVersion=0`。这只持久化 automation 快照；规则 `active`、冷却计时、
  上一次触发时间、`mode` 等运行态不持久化。**NVS 真机写入/掉电恢复未验证。**

### 评估、边沿、冷却与动作执行

- 只在收到新的 `valid=true` 遥测读数时评估对该 metric 的规则；invalid 或缺失的
  metric 不评估也不清除既有 `active`。自动模式下，有效读数会进入最新有效采样缓存；
  新快照应用或 manual→automatic 时用该缓存立即评估（不是旧遥测重新上报）。
- 数值操作符与迟滞：
  - `gt`: 进入 `value > threshold`，保持 `value > threshold - hysteresis`；
  - `gte`: 进入 `value >= threshold`，保持 `value >= threshold - hysteresis`；
  - `lt`: 进入 `value < threshold`，保持 `value < threshold + hysteresis`；
  - `lte`: 进入 `value <= threshold`，保持 `value <= threshold + hysteresis`；
  - `eq`/`ne`: 等于/不等于阈值，迟滞必须为 0；`presence` 只允许 `eq`/`ne` 布尔值。
  只有规则 `active` 状态发生边沿变化才产生动作与事件；同一采样中多条规则按
  `priority ASC, ruleId ASC` 顺序执行，后者可以覆盖前者写入的本地状态。
- 一次边沿执行该规则的 `onTrue`（或 `onFalse`）全部动作，按数组顺序执行；某个动作
  失败仍继续后续动作，仅当全部成功时 `success=true`；失败/不支持的动作返回
  `COMMAND_EXECUTION_FAILED` 及可读 message，但不会撤销前面已经成功的动作。
  每条边沿发送一条 `automation_executed` event（`severity` 为 INFO/ERROR，
  `ruleId`、`ruleVersion`、`edge="activated"|"deactivated"`、`success`，失败带
  `error{code,message}`）；它**没有**顶层 `correlationId`，发出后不清除 active。
  缺失或空 `onFalse` 只改变 active，不产生动作/事件、不耗冷却。
- 冷却：`cooldownMs` 只抑制动作/事件，不阻止 active 改变；被冷却抑制的边沿在冷却
  结束后**不补发**。规则第一次边沿允许触发；每次实际尝试调度边沿动作时，无论动作
  成功或失败，都记录 `lastTriggeredAt` 并消耗冷却。冷却窗口采用无符号毫秒差
  wrap-safe 比较。
- `mode`：`manual` 仍更新最新有效采样缓存、仍接收并持久化更高版本快照，但不评估规则；
  `automatic` 下有效采样才评估。同模式 `setMode` 是 no-op，不重置；manual→automatic
  会重置全部规则运行态并立即用当前有效缓存评估；新快照无论如何都重置全部运行态。
  `AutomationController` 的该模式逻辑由 host 单测覆盖，但**当前固件没有暴露切换
  mode 的远程命令/入口**，所以 ESP32 运行时实际一直处于默认 automatic；不要据此
  宣称手动模式已在设备上可切换。
- 动作执行不经过 MQTT `command/ack/result`，也不写 `CommandHandler` 去重缓存：
  `DeviceActionExecutor` 直接写 `DeviceState.fanPower` 并调用与命令路径相同的
  `FanControl::setPower()`（GPIO26）；成功后若有状态改变，由 App 发布完整 retained
  `state`。`ambient_light`、`buzzer`、`display` 没有真实执行器，不能假称已控制。
- 采样与本地自动化**不依赖 MQTT 在线**：离线时仍按遥测调度采样并执行 automatic 规则
  （只写本地 GPIO/state）；离线期间不发布 `automation_executed`/state，也不排队到重连
  补发（重连上线时现有流程会发 retained 最新 `state`）。上线时由 MQTT `automation`
  入站消息触发的 `handleAutomationMessage` 会发 `automation_applied`，若 immediate
  evaluation 产生动作则接着发 `automation_executed`（有新状态变化时再发 state）。
  没有真实 broker/真机时序验证。

## Phase 7：本地配网、配置持久化与接口抽象（仅交叉编译与 host fake 验证）

### 依赖方向与接口表

`App` 不再直接持有 Arduino `WiFi`/`Preferences` 或有线传输实现来完成正常联网：构造时
注入 `IClock&`、`INvsStore&`、`IWifiProvisioning&`，运行中只通过接口调用
`IWifiLink`、`IMqttTransport`；`ProvisioningSession` 也只依赖同样的端口，因此解析、
校验、保存、重启与退避调度可以在 host 上用确定性 fake 测试。`.h` 端口是真正含纯
虚函数的抽象基类（有虚析构），不是把原类改名。ESP32 适配器用 `override` 实现，
host 测试用 fake 实现。下表路径均相对 `hardware_code/`。

| 抽象接口（`.h`） | 关键纯虚声明 / 职责 | ESP32 实现（适配器） | host fake / 可测编排 |
| --- | --- | --- | --- |
| `IClock` — `lib/app_core/src/app/IClock.h` | `millis()`、`epochMs()`、`uptimeMs()`、`randomUint32()`、`fillRandomBytes()`；单调计时、墙钟、随机源 | `Esp32Clock` — `include/app/Esp32Clock.h`、`src/app/Esp32Clock.cpp` | `FakeClock`（可控毫秒/epoch，并可注入随机数） |
| `INvsStore` — `lib/app_core/src/app/INvsStore.h` | `read(key, vector<uint8_t>&)`→`NvsResult{kOk,kNotFound,kError}`；`write(key,data,length)`；`remove(key)`。只存字节块，记录格式由调用方负责 | `Esp32NvsStore` — `include/app/Esp32NvsStore.h`、`src/app/Esp32NvsStore.cpp`（`Preferences` 命名空间 `smartenv`） | `FakeNvsStore`（在内存中模拟键/值，并可注入读、写、擦除失败、回读损坏） |
| `IWifiLink` — `lib/app_core/src/app/IWifiLink.h` | `begin(nowMs)`、`poll(nowMs)`→`WifiLinkEvents{connected,linkUp,linkLost,timeSynced}`、`noteHealthy(nowMs)` | `WifiTime` — `include/app/WifiTime.h`、`src/app/WifiTime.cpp`（STA、重连踢线、SNTP 门禁） | `FakeWifiLinkPort`（接口可替换性测试） |
| `IMqttTransport` — `lib/app_core/src/app/IMqttTransport.h` | 嵌套 `Inbound{topic,payload}`、`PollResult{kTimeout,kMessage,kError}`；`connect(clientId,willTopic,willPayload)`、`close(graceful)`、`isInitialized()`、`isConnected()`、`publish(topic,payload,retain)`、`subscribe(filters)`、`poll(timeoutMs)`、`popInbound(Inbound&)` | `MqttTransport` — `include/app/MqttTransport.h`、`src/app/MqttTransport.cpp`（wolfMQTT MQTT 5.0；构造使用 `EmqxBrokerConfig`） | `FakeMqttPort`（接口可替换性测试）；原有命令/协议状态机测试不依赖网络 |
| `IWifiProvisioning` — `lib/app_core/src/app/IWifiProvisioning.h` | `begin(apName, IProvisioningRequestHandler&)`、`poll()`、`end()`、`isRunning()`、`accessPointName()`、`portalUrl()`；`IProvisioningRequestHandler::onSave(formBody)`/`onClear()`→`ProvisioningResponse{ok,cleared,restartScheduled,message}` | `Esp32WifiProvisioning` — `include/app/Esp32WifiProvisioning.h`、`src/app/Esp32WifiProvisioning.cpp`（SoftAP+DNS+WebServer；无额外库依赖） | `FakeProvisioningPortal`、`FakeRequestHandler`；`ProvisioningSession`（`lib/app_core/src/app/ProvisioningSession.{hpp,cpp}`）实现 handler 并把表单交给 `ProvisioningStore` |

依赖注入入口是 `App(IClock& clock, INvsStore& nvsStore, IWifiProvisioning&
provisioningPortal)`（`include/app/App.h`）；`App::instance()` 在 ESP32 上组合三个
具体适配器。注意 `App.cpp` 与适配器的实际行为只被交叉编译，host 测试不链接它们。

### 本轮新增的 host 测试覆盖

`test/test_phase7/test_main.cpp` 用 Unity 运行 21 个独立用例（`pio test -e host -f
test_phase7` 单独运行同样通过）：

- **表单与校验**：必填/可选/默认值、百分号解码与 `+`→空格、畸形转义/重复键/未知键
  拒绝、最大长度、非法 host/端口/deviceId/密码/控制字符拒绝，错误文本不包含值。
- **记录与存储**：最大长度字段 round-trip、头部/载荷 CRC 与截断/尾随拒绝；保存、
  加载、清除与键隔离；缺失/损坏/IO 错误；staging 写或校验失败、擦除 live 失败、
  live 写/回读失败、首次保存失败的旧记录保留/回滚与无残留 staging；clear 删除失败
  检测。
- **启动/会话边界**：有效 NVS 优先于编译期默认、无效 NVS 回退默认或进入配网；
  `poll()` 不阻塞且重启仅在 1.5 s 到期后触发、计数回绕安全；门户启动失败不阻塞且
  稍后重试；非法/无法持久化的保存与失败清除不排重启；待重启期间保存/清除锁定。
- **重连与接口**：抖动范围/翻倍/60 s 上限、链路事件重置、wrap-safe；`IClock`、
  `INvsStore`、`IWifiLink`、`IMqttTransport` 的 host fake 可编译并替换实现。

未在 host 上执行的部分：`Esp32WifiProvisioning` 的 WebServer/DNSServer、真实 SoftAP
关联、`Preferences` 实际写读/掉电恢复、`WifiTime`、`MqttTransport` 的网络行为。上述
结论均来自 host fake 与交叉编译，**不能当作真机或真实 EMQX 集成验证**。

## Phase 8：本地面板、离线 OLED/氛围灯与配网页预填（仅 host 测试与交叉编译）

**硬件依据**：按原理图 B1 在 GPIO32、B2 在 GPIO33、B3 在 D12/GPIO12（低有效，内部
上拉）。0.96 寸 SSD1306 128×64 与 AHT20/BMP280/BH1750 共用 I²C GPIO21(SDA)/22(SCL)；
WS2812B 单灯数据经 SN74AHCT125D 接 GPIO23。OLED 在 0x3C 探测，失败再试 0x3D；未
找到/初始化失败只关闭显示，不阻止传感器、联网或按键主循环。**没有实体按钮、屏幕或
灯的真机证据，也没有测量 GPIO12 strapping 的电气影响**。

**按键/菜单**（`LocalControl` 纯逻辑；`App::serviceLocalPanel` 在主循环联网分支之前调用）：

- 去抖 40 ms，只接受稳定后的释放→按下沿；输入低电平表示按下。
- Dashboard 按 **B3** 进入 `RESET WIFI CONFIG?`：**B1 确认**（清 `ProvisioningStore`，
  成功后进入配网门户；失败不改配置）、**B2 取消**回 Dashboard、**B3** 继续到
  `AMBIENT LIGHT POWER`。该页 **B2 开灯 / B1 关灯**并回 Dashboard，**B3** 到颜色页。
- 颜色页 `COLOR SELECT`：B2 循环预览 8 色（RED/ORANGE/YELLOW/GREEN/CYAN/BLUE/
  PURPLE/WHITE，RGB 见 `kLocalColorOptions`），B1 确认颜色回 Dashboard，B3 不确认颜色
  直接到亮度页。亮度页 `BRIGHTNESS`：B2 循环预览 10/25/50/75/100%，B1 确认亮度回
  Dashboard，B3 回 Dashboard（保持原值）。菜单 15 s 无操作自动回 Dashboard。
- 确认后的灯功率/颜色/亮度直接改内存 `DeviceState` 并立即 `ambientLight_.apply`；
  在线时发布完整 state，离线不改网络缓存/不补发；没有新增命令或能力。

**离线显示/氛围灯**：`buildPanelLines` 固定 8 行 × 最多 21 列 ASCII；Dashboard 显示
`SmartHomeHub`、T/H、P/L、Presence、`FAN.. AMB.. <亮度>%`、RGB 与 `B3: MENU`，无效
读数显示 `--`。OLED 计时刷新最多每 200 ms 一次（内容相同不重画）。WS2812B 用
Adafruit NeoPixel（GRB、800 kHz）；`ambientPower=false` 熄灭，开灯按亮度
`(color * brightness + 50) / 100` 缩放，默认亮度 100、白色。App 每个 loop 调
`ambientLight_.apply(state_)` 且驱动缓存去重；进入配网模式后两者仍继续工作。

**配网页预填**：`IWifiProvisioning::setFormPrefill` 是带默认空实现的接口；ESP32 门户
渲染时预填当前 Wi‑Fi SSID、brokerHost、brokerPort、brokerUsername、deviceId、
SNTP server，两个密码框只以 placeholder 说明“已设置/留空保持”，不把密码值写进
HTML；提交空密码时沿用已保存密码。串口 `provision` 打开门户也使用当前配置。

**本轮依赖**：`platformio.ini` 声明 `Adafruit SSD1306` 与 `Adafruit NeoPixel`
（`Adafruit GFX Library` 由 SSD1306 自动拉取）；首次构建因未声明 SSD1306 失败，
补声明后 `pio run -e esp32dev` SUCCESS（319.40 s，RAM 53,964 B/16.5%、Flash
1,204,441 B/91.9%）。`pio test -e host` **93/93 PASSED**（phase8 27 项单跑也通过），
`python scripts/validate_outputs.py` OK，`git diff --check` exit 0。证据：
[docs/development/evidence/phase8](../docs/development/evidence/phase8/host-test.log)、
[PHASE8_VERIFICATION.md](../docs/development/PHASE8_VERIFICATION.md)。

## 协议实现

### 连接、SNTP 与 MQTT 5.0

本轮只替换了这些环节的配置来源与接口边界，**没有改变任何主题、JSON 信封、字段或
QoS/retain 语义，也没有新增配网/配置线上消息类型**；配网完全在设备本地门户/串口完成。

- 主题前缀：`smarthome/v1/devices/<deviceId>`；见 `Protocol.cpp`。
- 订阅（每次连接成功后重新订阅，全部 QoS1）：`command`、`config`、`automation`。
- 发布（全部 QoS1）：

| 主题后缀 | retain | 载荷 |
| --- | --- | --- |
| `command/ack` | 否 | `command_ack`：接受/拒绝 |
| `command/result` | 否 | `command_result`：终端成功或失败结果 |
| `state` | **是** | 完整 `state` 快照 |
| `availability` | **是** | `availability`：`online` + `reason` |
| `event` | 否 | `device_boot`（每次启动一次）、`heartbeat`（默认每 30 s，可被运行时配置改）、`sensor_fault`、`config_applied`、`automation_applied`、`automation_executed` |
| `telemetry/environment` | 否 | `telemetry`：5 个环境 metric（见 Phase 3 章节；默认每 5 s） |

只有 `state` 与 `availability` 被标为 retained；telemetry 与 event 不 retained；
`config`/`automation` 仅订阅，配置回执发到 `event` 而不是 `config` 主题。

- Wi-Fi STA（`WifiTime : IWifiLink`）：`WiFi.begin(activeNetwork_.wifiSsid,
  activeNetwork_.wifiPassword)`，`setAutoReconnect(true)`，链路断开时关闭
  MQTT/传输并等待重连；另每 15 s 尝试 `WiFi.reconnect()`。凭据字符串来自已校验的
  运行时 NVS 记录或编译期默认值，经 `App::applyNetworkConfig()` 稳定保存，不再是写死
  的 `APP_WIFI_SSID` 宏。
- SNTP（同一 `WifiTime`）：Wi-Fi 获得连接后 `sntp_set_sync_status(RESET)` +
  `configTime(0, 0, <activeNetwork_.sntpServer>)`。
  只有 `sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED` **且**系统时间
  `time(nullptr) >= 946684800`（2000-01-01 UTC）才允许发起 MQTT CONNECT；链路重断会
  清除同步标志并重新等待。SNTP 未成功时永远不 publish availability online=true。
- MQTT 5.0 由 `lib/wolfMQTT`（`WOLFMQTT_V5`）连接 `activeNetwork_` 中的
  **EMQX broker** `brokerHost:brokerPort`（`EmqxBrokerConfig`），通过明文 TCP 实现（未使用 Arduino
  `esp-mqtt`，该预编译库未开启 MQTT5）。每次连接尝试新建 `MqttClient`/TCP 连接，库
  的自动重连关闭，使用消息回调 + `MqttClient_WaitMessage(200 ms)` 轮询。
- CONNECT 固定项：协议级别 **5**、`clean_session=1`（MQTT5 Clean Start=1）、
  显式属性 `SESSION_EXPIRY_INTERVAL = 0`（session expiry 0）、keepalive 30 s、
  ClientId `device-<deviceId>`。CONNACK 若未协商到协议级别 5 或置了 session present
  位则拒绝该连接。
- LWT：每次 CONNECT **重新生成** `availability` 载荷和新的 `messageId`
  （`esp32-<uuidv4>`），QoS1、retain、`online=false`、`reason="lwt"`；该 `messageId`
  不复用于其他 CONNECT。失败重试同样使用更早尝试未用过的下一枚 messageId。
- 连接成功后的发布顺序：订阅三个主题并检查每个 SUBACK（QoS1）→ `availability`
  `online=true, reason="boot"`（本次上电首次成功上线）或 `"reconnect"`（之后重新上线），
   retained → 完整 retained `state` → 首次 `device_boot` event（每此启动一次）→ 进入主循环。
  进入 online loop 后按当前 `heartbeatIntervalMs` 发 `heartbeat` event，按
  `telemetryIntervalMs` 采样并发布 `telemetry`（首个周期按上线时刻重新起算）。
  所有消息信封 `source="esp32"`。
- 重连退避（共享核心 `ReconnectScheduler`，由 `IClock` 提供时间/随机数）：初始 1 s，
  逐次翻倍到 60 s 上限，带 0–25% 的随机抖动；成功上线/链路事件后重置为 1 s。
  除下文所说的缓存重放复用原出站消息外，每条新出站消息使用新 UUID `messageId`
  （`esp32-` + UUIDv4，符合 schema 的 `^[A-Za-z0-9._:-]{8,64}$`）。
- 收包：库按 8192-byte RX buffer 回调可能分片，固件按 topic/total_len/buffer_pos 重组；
  超过 4096-byte 协议上限的载荷被丢弃（仍回 PUBACK），空 topic/长度不一致也丢弃。
  入站队列最多 8 条，满时丢最旧一条（不使用 `COMMAND_BUSY`）。所有 inbound PUBLISH 在
  库回调第一时间刷新 `MqttTransport` 的本地 `lastInboundAtMs_` 时间戳（即使 topic 未知
  或 JSON 无效），并进入日志；当前不基于它改变心跳周期或主动离线。
- 收到的 `config` 进入 `App::handleConfigMessage()` → `ConfigController::accept()`
  （版本门禁/持久化/`config_applied`，详见 Phase 3 章节）；`automation` 进入
  `App::handleAutomationMessage()` → `AutomationController::accept()`（严格校验/版本
  门禁/NVS/`automation_applied`/本地动作/`automation_executed`，详见 Phase 4 章节）。
  仅 `command` 入站消息能驱动 `fan.setPower` 的 ACK→result 流程；本地 automation 只复用
  同一风扇输出与状态，不伪造 command/ack/result。TLS/证书校验、MQTT 用户名密码以外的
  认证、持久化 MQTT 会话（非 NVS 配置）、远程控制未实现外设等仍不在本阶段范围。

### 命令解析与严格校验

信封要求 `schemaVersion="1.0"`、合法 `messageId`、`correlationId`（后端命令 ID，
也是回包的 `correlationId`）、`timestamp`（epoch ms，≥2000-01-01）、
`source="backend"`、`type="command"`、`data` 对象，且不允许多余字段。`data` 仅允许
`component`、`action`、`params`、`expiresAt`。`params` 对 `fan.setPower` 仅允许且必须
有唯一成员 `value`，值必须为 JSON boolean（不接受 0/1、字符串等）。重复 JSON 对象键
（ArduinoJson 会折叠）也会被拒绝为参数无效。

处理优先级/结果：

| 情况 | 固件行为 |
| --- | --- |
| JSON 无效、根非对象、信封字段缺失/非法、`source` 非 `backend` 或 `type` 非 `command` | 记录日志并忽略（无法安全关联 `commandId`，不回包、不改状态） |
| 信封可关联，但 `data`/`params` 形状或类型不合法、出现额外字段 | `command_ack`：`accepted=false, code="COMMAND_PARAMS_INVALID"` |
| 合法命令数据，但 `component`/`action` 不是 `fan`/`setPower` | `command_ack`：`accepted=false, code="COMMAND_UNSUPPORTED"`，不执行 |
| 合法 `fan.setPower`，但 `nowMs() >= expiresAt`（相等即过期，在校验白名单/params 之后判断） | `command_ack`：`accepted=false, code="COMMAND_EXPIRED"`，不写 GPIO、不发 result/state |
| 合法未过期的 `fan.setPower` | 执行下面“成功执行顺序” |

拒绝仅发送 `command_ack`（`stage="received"`，含 `code` 与 `reason`），不改状态，
不发送 `command_result`。过期检查用 SNTP 墙钟的 `gettimeofday()` 毫秒值。

去重/幂等（仅 RAM，不持久化）：

- 最近 32 个已处理入站 `messageId`：完全相同的 `messageId` 重发时直接重发缓存的原
  `command_ack`（若有结果则原 `command_result`），**不再次写 GPIO**；重发的 `messageId`
  仍是原出站消息的 ID。
- 同一 `correlationId`（`commandId`）在已成功后换用新入站 `messageId`：回新的
  `accepted=true` ACK、新的 success `command_result`、当前完整 `state`，但**不再次执行**。
  缓存只保留最近 32 条，重启清空，重放结果依赖该 RAM 窗口。

### 成功执行顺序与字段（严格按 schemas）

1. 处理命令并生成 `command_ack`（`source="esp32"`，`correlationId = data.commandId`
   （即后端信封 `correlationId`），`data.accepted=true, stage="received", code=null,
   reason=null`）。先通过 QoS1 发布并等待 PUBACK；若 ACK 发送失败，调用
   `abortPending()` 清除本条、不写 GPIO，重连后同 `messageId` 重试按新命令处理。
2. ACK 已成功发布后，用 `gpio_set_level(26, power ? 1 : 0)` 写 GPIO。成功才更新
   `state.fanPower`。
3. `command_result`（QoS1，不 retain）：`correlationId = commandId`，`data` 含
   `component="fan"`、`action="setPower"`、`success=true`、`state={"power": <目标值>}`、
   `error=null`。
4. 随后立即发布**完整** retained `state` 快照，即使目标值与当前值相同也发。

**字段名偏差说明**：任务说明中写作 “`reportedState` 目标组件形态，见 schema”；现行
`docs/protocol/schemas/command_result.schema.json` 的 `resultData` 实际字段名是
`state`（`additionalProperties: false`），文档与全部 schema 中检索不到 `reportedState`。
本固件按 schema 输出 `data.state`（`{"power": bool}`），没有发明 `reportedState` 字段；
`validate_outputs.py` 已通过。若后端另要求 `reportedState`，需先修改契约/ schema，再
改 `Protocol.cpp` 的 builder。

成功 `command_result` 的 `state` 只是目标组件（风扇）的 `{"power": bool}`；其余组件
只在完整 `state` 消息中出现，完整 `state` 的 `data` 为：

```json
{
  "fan": {"power": false},
  "ambient_light": {"power": false, "brightness": 100, "color": {"r": 255, "g": 255, "b": 255}},
  "buzzer": {"power": false},
  "display": {"power": true},
  "mode": "automatic"
}
```

除 `fan.power` 可由命令改变外，这些值只是 `DEVICE_STATE.md` 的默认安全值。`device_boot`
带随机 `bootId` 与 `firmwareVersion`，`heartbeat` 带 `uptimeMs`；两者 `severity="INFO"`。
若 GPIO 写失败：发送 `command_result`，`success=false`、`state=null`、`error.code=
"COMMAND_EXECUTION_FAILED"` 且 `error.message="Fan GPIO write failed"`，不改状态、不发
成功 state 快照。

若 ACK 已发布但 result/state 发布中断：固件断开重连（重连恢复完整 state），且成功结果
保留在 RAM 缓存中，重试同 `messageId` 时重放缓存、不会再次驱动 GPIO；但**不能保证**
断线期间后端一定收到结果（QoS1 是设备↔broker 两跳，不是端到端事务）。

## 未验证项与风险

- **无真机证据**：没有 `pio run -t upload`、没有串口启动日志、没有示波器/万用表测量；
  上电毛刺、GPIO 驱动极性/带载、蜂鸣器实际静音均待上板确认。
- **Phase 7 本地配网只有 host fake 与 ESP32 交叉编译证据**：没有在真实 ESP32 上
  启动过 SoftAP/WebServer/DNSServer，没有用手机或电脑验证 captive portal 自动弹出、
  重定向、表单提交、页面显示、1.5 s 后重启、门户启动失败时的 3 s 重试或退出配网后的
  AP 关闭；没有验证真实 `Preferences` 对 `net_cfg`/`net_cfg_new` 的写读、擦除和掉电
  后的回退行为。`test_phase7` 注入的是内存 fake 存储/时钟/门户，且 host 不链接
  `App.cpp`/`Esp32*` 适配器；这些边界不能标为真机已验。
- **配网安全边界**：配网模式中的 SoftAP 是**开放热点**，门户与表单提交走本地明文
  HTTP；仅适合近距离、可信环境、配网后立即重启。NVS 中 Wi-Fi/MQTT 凭据是明文
  （未启用 Flash/NVS 加密）；固件不记录密码/表单，但物理接触与调试接口隔离仍需
  部署者负责。当前只支持 MQTT 用户名/密码与明文 TCP，不支持 TLS，无法连接仅开
  8883/TLS 的 EMQX 监听器；本仓库不包含、不部署也不自动配置 EMQX，只实现客户端，
  也不负责后端与 EMQX 之间的订阅/规则配置。
- **Phase 3 传感器全部未上板**：未执行真实 I²C 扫描，AHT20 地址 0x38、BMP280 实际为
  0x76 还是 0x77、BH1750 是否应答 0x23 均未确认；AHT20 时序（上电/初始化等待、触发后
  90 ms 是否足够）、CRC/状态位、BMP280 calibration/ADC 读数、BH1750 量程、LD2410C OUT
  真实电平与 `presenceActiveHigh=true` 的默认假设都没有真机证据。若实际读数不符，先
  用逻辑分析仪/I²C 扫描和模块资料核对配置与驱动时序，不能把编译通过当作读数正确。
- **Phase 3 运行时行为仅 host 逻辑/schema 验证**：没有真实 broker 验证 retained config
  的到达/重发、30 s `sensor_fault` 限流、每秒/分钟级长稳发射与调度抖动、NVS 在真机
  掉电重启后的恢复（含写入失败/损坏回退）。`Preferences` 写入只在交叉编译中检查，
  未经硬件；`SensorHub` 的 Arduino/Wire 调用也没有硬件时序测试。
- **Phase 4 本地自动化仅 host 逻辑/schema 与交叉编译验证**：未上板/未接真实 broker，
  因而没有实测 retained automation 下发/重发、`automation_applied` correlationId 与
  `automation_executed` 的现场时序、NVS 大记录（原始 JSON 快照）写入/断电恢复、离线
  采样时 GPIO 动作与上线后 retained state 同步、长稳下 cooldown/迟滞/调度抖动。host
  测试通过 mock 持久化/时间/动作验证引擎逻辑，不能替代这些硬件/集成验证。
- **Phase 4 执行能力与模式边界**：只有 `fan.setPower` 有真实执行器；其余五种动作仅在
  解析器白名单和（测试用）全能力模式中覆盖，实际能力掩码拒绝启用它们。`manual`/
  `automatic` 切换及 manual→automatic 立即重建由 `AutomationController::setMode` 实现
  并有 host 测试，但 ESP32 固件没有暴露修改 mode 的入站 command/其他路径，实际运行
  为默认 automatic。`automation_executed`/state 在离线期间不排队补发。
- **Phase3 环境覆盖构建未重跑**：本轮仅用编译器默认值构建；`APP_MQTT_HOST` 等构建
  环境覆盖的脚本在 Phase 2 验证过，Phase3 未再执行该构建路径。
- **配置应用边界**：NVS 记录损坏/缺失会回退到 `appliedVersion=0` 与默认参数，不保留
  旧值；此时后端若仍认为高版本已应用，retained config 重发同版本会被当新版本重新
  应用。`config_applied` 在配置已落盘后发布失败的情况只通过重连接收重发处理；
  QoS1 不是端到端事务，不能保证后端在断线瞬间收到回执。
- **无实时网络验证**：未实测 Wi-Fi、DHCP、SNTP 同步与校时后的墙钟；未实测与本项目
  后端/MQTT5 broker 的 CONNECT/CONNACK properties、Clean Start/session expiry、QoS1
  PUBACK、retained `state`、LWT 实际下发、重连/退避、心跳与长稳运行。`src/main.cpp`
  与 `src/app/*.cpp` 只通过了交叉编译，未在本机运行。
- **库行为未集成测试**：wolfMQTT 2.2.0 是随仓库携带的第三方源码（GPL-3.0-or-later，
  见 `lib/wolfMQTT/LICENSE`、`COPYING`），已启用 `WOLFMQTT_V5` 并实际编译进固件；其
  MQTT5 属性编码、SUBACK/PUBACK 行为和自动 keepalive 仅在源码层核对，未做 broker 环回
  验证。升级/替换该库需重新检查这些点并遵守 GPLv3。
- **明文传输**：仅 `mqtt://` 明文 TCP，无 TLS；生产环境需要额外 TLS 方案后再使用。
- **不持久化的其它状态**：除运行配置（`appliedVersion`/`telemetryIntervalMs`/
  `heartbeatIntervalMs`）、已应用 automation 快照（`automation_cfg` + 其
  `automationVersion`）以及本轮新增的本地网络配网记录（`net_cfg`，暂存键
  `net_cfg_new`）写入 NVS 外，去重/命令缓存、`fanPower`、规则 active/冷却计时/
  上次触发时间、mode 与遥测只在 RAM；重启后默认 fan off、规则运行态清空、缓存清空，
  无法识别重启前的重复命令，也不恢复上次风扇状态。
- **状态展示范围**：`ambient_light`、`buzzer`、`display` 只是默认占位值且没有对应
  外设驱动；本地 automation 仅 fan 动作真正执行；`mode` 字段无外部可切换入口，运行
  为默认 automatic。不要据此宣称这些能力已实现。
- **队列满**：入站队列满时丢最旧消息，不会发送 `COMMAND_BUSY`；协议允许可选处理，
  但高突发下可能丢命令（后端按协议重试）。
- **字段名偏差**：见上文，现行 schema 的 `data.state` 与任务口述的 `reportedState`
  不一致，本实现选择遵循 schema。
- **构建依赖网络**：首次构建需下载固定 pioarduino 平台/工具链；离线环境需预热
  PlatformIO 缓存。所有验证均在本机 Windows 完成，其他 OS/工具链未测。

## 真机验收建议（尚未执行）

Phase 7 配网还需上板验证：烧录默认固件并接 115200 串口，确认先拉低 GPIO26/25，
日志说明无可用网络配置并开启 `SmartHomeHub-Setup-XXXXXX` 开放 AP、给出 URL；用手机
或电脑实际连接，检查 captive portal 能否弹出/重定向并能用浏览器填表；提交合法
Wi-Fi 与真实 EMQX 的明文监听地址/端口/MQTT 凭据，确认页面成功、约 1.5 s 重启、
NVS 回读校验通过并连接 Wi-Fi 和 EMQX（后端经 EMQX 看到 availability/state 才证明
走 broker 而非 HTTP）。再验证：非法表单显示 400 且旧配置不变；串口 `provision`
重新打开门户/AP、`clear` 删除 `net_cfg` 并进入配网（清除后若存在有效编译期默认
则重启会使用默认值）；断电重启后仍用 NVS 有效记录；串口日志与门户页面不回显任何
密码；门户启动失败每 3 s 重试且不阻塞安全循环；仅在配网期间出现开放 AP。上述均
未执行；验证时不要将真实凭据写入日志、截图或提交到仓库。

上板后至少核对：串口启动顺序（GPIO LOW → Wi-Fi → SNTP → MQTT 5 CONNECT）；串口
`[i2c] found address ...` 日志并确认实际地址（必要时只改 `kSensorConfig` 的探测顺序/
配置）；用可信温湿度计/气压计/照度计在稳定环境交叉比对 AHT20、BMP280、BH1750 读数
与单位范围，确认 BMP280 内部温度未出现在 telemetry；遮挡/靠近 BH1750 验证量程变化；
用手/遮挡/离开 LD2410C 感应面分别验证 OUT 电平与 `presence` 布尔，若极性相反将
`presenceActiveHigh` 调整后重新编译；人为断开/拉低传感器总线观察只有相应 metric
`valid=false`（无旧值）且 `sensor_fault` 同 metric ≥30 s 才再发、其它 metric 与
命令控制不受影响；确认只初始化 SDA21/SCL22/GPIO27，GPIO16/17、GPIO12 未被触碰。
broker
看到保留的 `availability` online=true 与完整 `state`；订阅/收发主题及 QoS1；发一条
未过期 `fan.setPower(true)`，确认 ACK→GPIO26 变高→`command_result`→state→（保留）
顺序与字段；`fan.setPower` 后等离线阈值验证 LWT `online=false, reason="lwt"` 的 retained
消息且每次重连 `messageId` 不同；过期/参数错误/未知命令只出现 `accepted=false` ACK 且
GPIO26 不变；重复消息不二次动作；掉电重启后 fan 回到 off。此前这些均不能标记为已验。

Phase 3 还需上板验证：boot 后按默认 5 s 看到 5 个 metric 的 `telemetry/environment`
（QoS1、不 retain、新 UUID、`valid=false` 无 `value`）；断网/SNTP 失败期间不出现
遥测且重连不补发；retained `config`（严格递增版本）应用后发对应 `config_applied`
（`correlationId` 等于入站 `messageId`，success=true 无 error），周期随新
`telemetryIntervalMs` 变化、心跳随新 `heartbeatIntervalMs` 变化；下发等/低版本回
success=true 且 `configVersion` 为当前值、NVS 不被重写；非法范围/字段或 NVS 写入失败
回 success=false、`error.code="CONFIG_APPLY_FAILED"`、旧值不变；成功配置重启后仍生效。

Phase 4 还需上板验证：发布 retained `automation`（合法新版本、rules 仅用
`fan.setPower`）确认 `automation_applied` 的顶层 `correlationId` 等于入站 `messageId`，
随后按 `priority/ruleId` 顺序本地驱动 GPIO26 与完整 retained state，并发出字段/
`severity`/`ruleId`/`ruleVersion`/`edge`/`success` 正确的 `automation_executed`；
确认同级/旧级只回 success=true 当前版本、不重置 active、不重复动作、不重写 NVS；
非法/超 16 条/未知字段/未启用能力的更高版本回 `AUTOMATION_APPLY_FAILED` 且旧规则继续
按旧运行态工作；重启后确认 automation 快照与版本由 NVS 恢复；断网仍能由采样触发本地
fan 规则，上线后 state 同步且不补发离线自动化事件；验证迟滞/冷却边界、失败仍计入
冷却以及 `onFalse` 空不耗冷却；如要宣称 ambient/buzzer/display 自动化，必须先实现
对应执行器并启用能力掩码（当前未做）。
