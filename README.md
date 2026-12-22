# SmartEnvHub Phase 2 — ESP32 固件最小闭环

本目录是 Phase 2 的 ESP32（`esp32dev`，Arduino framework）固件：通过 Wi-Fi + SNTP +
MQTT 5.0/QoS1 接收后端 `fan.setPower` 命令，先 ACK、再写风扇 GPIO、再发送
`command_result` 和完整的 retained `state` 快照。除 `fan.setPower` 外，不提供其他
远程控制能力。

**Phase 3 启动前准备（模块化重构）**：按职责把原 `src/main.cpp` 拆成
`include/app/*.h` 声明 + `src/app/*.cpp` 实现；协议与行为未改。`src/main.cpp` 缩为
17 行，`setup()`/`loop()` 仅调用 `app::App::instance()` 的 `begin()` / `loop()`。

**验证边界（请先读）**：2026-12-22 已在本机实际完成（重构后重新执行）`pio run -e esp32dev` 编译、
`pio test -e host` 协议/命令状态机单元测试以及协议 JSON Schema 校验。**没有**烧录或连接
真机，没有在本固件上实测 Wi-Fi 关联、SNTP 校时、真实 MQTT5 broker 握手/PUBACK、
实际 LWT 或 GPIO 电压。详细数字和未验证项见下文“本地验收记录”与“未验证项与风险”。

## 目录

| 路径 | 内容 |
| --- | --- |
| `platformio.ini` | 固定 pioarduino `55.03.313`（Arduino-ESP32 `3.3.13`）；`esp32dev` 与 `host` 两个 env |
| `src/main.cpp` | 最小入口（17 行）：`setup()` / `loop()` 仅调用 `app::App::instance().begin()` / `loop()` |
| `include/app/App.h`、`src/app/App.cpp` | 顶层 `App` 单例：启动顺序、`Topics` / `CommandHandler` 编排、上线握手、心跳、入站命令派发、重连退避 |
| `include/app/AppConfig.h`、`src/app/AppConfig.cpp` | **集中配置入口**：引脚、Wi-Fi/SNTP、broker host/port、设备 ID、心跳与 MQTT 调优的类型化常量；运行前校验 |
| `include/app/WifiTime.h`、`src/app/WifiTime.cpp` | Wi-Fi STA 连接、掉线重连与 15 s 踢线，SNTP 请求与校时门禁 |
| `include/app/MqttTransport.h`、`src/app/MqttTransport.cpp` | wolfMQTT 2.2.0 传输：MQTT 5 CONNECT（含属性/LWT）、QoS1 发布/订阅、收包分片重组与队列、入站 liveness 时间戳 |
| `include/app/FanControl.h`、`src/app/FanControl.cpp` | 上电安全输出：GPIO26 风扇（仅 `begin()` / `setPower()`）和 GPIO25 蜂鸣器（只拉低，无控制 API）；不碰 GPIO12 |
| `lib/app_core/src/app/Protocol.{hpp,cpp}` | 主题/ID 规则、可用 host 编译的 JSON envelope 构造器、完整默认状态 |
| `lib/app_core/src/app/CommandHandler.{hpp,cpp}` | 纯逻辑命令校验、去重/重放、ACK→执行→结果/状态批次生成 |
| `lib/wolfMQTT/` | 随仓库携带的 wolfMQTT `2.2.0` 源（GPL-3.0-or-later），启用 `WOLFMQTT_V5` |
| `include/secrets.example.h` | 不入库的凭据示例（复制为 `include/secrets.h`）：Wi-Fi/SNTP/MQTT 用户名密码/设备 ID，无真实密钥；broker host/port 在 `include/app/AppConfig.h` |
| `scripts/load_build_config.py` | 从环境变量注入 `APP_*` 字符串及 `APP_MQTT_PORT` / `APP_HEARTBEAT_INTERVAL_MS` 整数；为 PlatformIO LDF 补 Arduino-ESP32 Network include 路径 |
| `scripts/validate_outputs.py` | 用 `jsonschema` 将测试生成的载荷对照 `docs/protocol/schemas` 校验 |
| `test/test_protocol/test_main.cpp` | Unity host 单元测试（不依赖 Arduino/ESP32） |
| `.gitignore` | 忽略 `.pio/`、`include/secrets.h`、`*.log` 等生成物 |

## 构建、测试与烧录

前置：PlatformIO Core（本机 `6.2.1`）、Python（JSON Schema 校验另需
`pip install jsonschema`）。首次构建要从网络下载固定版本的 pioarduino 工具链。

```powershell
cd E:\Demo\school_demo\graduation_thesis\hardware_code

# 1) 实际固件编译（下面数字来自本机这次真实执行）
pio run -e esp32dev

# 2) host 侧协议/命令状态机单测
pio test -e host

# 3) 将上一步生成的载荷逐条对照项目 JSON Schema
python scripts/validate_outputs.py

# 可选：仅在上板时执行；本次没有执行
# pio run -e esp32dev -t upload
# pio device monitor -b 115200
```

`pio run -e esp32dev` 使用 `extra_scripts = pre:scripts/load_build_config.py`。
该脚本从环境变量（`APP_WIFI_SSID` 等，见下）生成编译宏，并把 Arduino-ESP32 3.x
自带的 `libraries/Network/src` 加入 include 路径，以解决 `WiFiGeneric.h` 引用
`Network.h` 但 `Networking` 库不在 WiFi 编译依赖图中的问题。

### 本地验收记录（2026-12-22，Windows，仅编译与 host 测试）

| 命令 | 结果 | 证据 |
| --- | --- | --- |
| `pio run -e esp32dev` | **SUCCESS**，退出码 0，耗时 47.75 s；零 warning/error | `.pio/build-log.txt`；固件 `.pio/build/esp32dev/firmware.bin` |
| `pio test -e host` | **PASSED**，15/15 用例通过，7.34 s（Unity 2.6.1） | `.pio/host-test-log.txt` |
| `python scripts/validate_outputs.py` | **OK**：16 条生成载荷通过 5 个协议 schema 校验（重构后重新执行） | `.pio/validate-outputs-log.txt` |

固件尺寸与内存（PlatformIO 构建输出）：

- RAM：20.3%（66,492 / 327,680 bytes）；Flash：77.3%（1,012,674 / 1,310,720 bytes）。
- `firmware.bin`：1,025,472 bytes；`firmware.factory.bin`（合并镜像）：1,091,008 bytes。
- 实际使用的平台/工具链：pioarduino `esp32dev @ 55.3.313`，
  `framework-arduinoespressif32 @ 3.3.13`，`framework-arduinoespressif32-libs @ 5.5.0`，
  `toolchain-xtensa-esp-elf @ 14.4.0+20261030`，`tool-esptoolpy @ 5.6.0`，
  `ArduinoJson @ 7.4.3`。

另用占位环境变量（`APP_WIFI_SSID=env-override-check`、`APP_MQTT_HOST=192.0.2.10`、
`APP_MQTT_PORT=1884`、`APP_DEVICE_ID=env-override-check`、`APP_HEARTBEAT_INTERVAL_MS=45000`
等）做了一次覆盖配置编译：**SUCCESS**，39.17 s，Flash 1,012,738 B；生成的
`firmware.bin` 中可找到对应占位主机、设备 ID 与用户名（`.pio/env-override-build-log.txt`）。
随后恢复默认配置重编 **SUCCESS**，40.15 s，尺寸回到上表数值
（`.pio/final-default-build-log.txt`）；工作区和最终构建产物为默认配置，不含该次测试值。

> **关于 Flash 数字变化**：旧版默认构建在 `APP_WIFI_SSID=""` 下编译，
> `configurationIsValid()` 被内联常量折叠为 `false`，`fatalConfigurationStop()` 的
> 无限循环让编译器把 `setup()` 中其后的联网初始化全部当作不可达代码删除（连
> `WiFi.begin` 都没有链接），所以旧记录的 44.1% 偏小、不代表填入配置后的固件。
> 现在校验在 `AppConfig.cpp` 独立编译，联网启动路径始终留在固件中。用占位配置编译
> 重构前提交作对照：Flash 1,008,898 B（77.0%）、RAM 66,452 B（20.3%）；重构后
> +3,776 B Flash、+40 B RAM，仍在默认分区上限内。两版都未做真机验证。

`.pio/` 是生成物且被 git 忽略；上述日志是工作区本机证据，不是可复现的 CI 记录。
测试生成的实际 payload 在 `.pio/schema-validation/messages.jsonl`。

host 测试覆盖：主题与 UUID/messageId 规则；完整默认状态；availability/LWT 与上线
快照；ACK/result/event 形状；合法、过期、参数错误、不支持命令；ACK→执行→result→
完整 state 次序；目标 power 不变也发 state；重复 `messageId` 缓存重放且不二次执行；
成功后同 `commandId` 新 `messageId` 的重放；拒绝不改状态；GPIO 写失败保持状态并回
`COMMAND_EXECUTION_FAILED`；ACK 未发出时 `abortPending` 允许重试；最近 32 条缓存上限。
host 测试仅链接 `lib/app_core`，不编译 `src/main.cpp` 或 `src/app/` 适配层，
因此 **不验证** 真实网络/SDK transport 行为。

`validate_outputs.py` 校验的是 C++ builder/handler 生成的 JSON 样例（availability、
command_ack、command_result、event、state 五类，共 16 条），不是 ESP32 二进制本身。

## 配置（凭据不入库）

### 改哪里

| 要改什么 | 位置 | 说明 |
| --- | --- | --- |
| **本地 LAN 测试的 broker host / port** | `include/app/AppConfig.h` 的 `APP_MQTT_HOST` / `APP_MQTT_PORT` | `APP_MQTT_HOST` 默认 `"192.168.1.10"` 只是占位。DHCP 改了 broker 主机地址后，只改这一行并重新编译烧录。`APP_MQTT_HOST` 写裸主机名或 IPv4，不能带 `mqtt://`、端口或路径（校验会拒绝空白及 `@ ? # :`、斜杠）。 |
| **未来公网 IP** | 同上 | 计划公网 IP：**43.108.33.215**。示例：`#define APP_MQTT_HOST "43.108.33.215"`，并按公网/端口转发设置 `APP_MQTT_PORT`（默认 1883）。默认值保持本地占位地址，方便未上公网时本地编译。 |
| Wi-Fi SSID/密码、SNTP 服务器、MQTT 用户名/密码、设备 ID | `include/secrets.h`（不入库）或构建环境 `APP_*` | 见下。 |
| 引脚、心跳、MQTT 超时/重连调优 | `include/app/AppConfig.h` 的 `kAppConfig` 常量与 `kMqttTuning` | `APP_FAN_GPIO=26`、`APP_BUZZER_GPIO=25`（`static_assert` 固定为已验证引脚且禁止 GPIO12）、`APP_HEARTBEAT_INTERVAL_MS=30000`。 |

配置优先级（高→低）：环境变量 `APP_*` → `include/secrets.h` → `AppConfig.h` 默认值。

### 方式一：本地 secrets.h（推荐）

复制示例为被 `.gitignore` 忽略的本地头文件，再填入真实值：

```powershell
Copy-Item include\secrets.example.h include\secrets.h
# 编辑 include\secrets.h，不要把 include\secrets.h 提交到 git
```

`include/secrets.h` 由 `include/app/AppConfig.h` 通过 `__has_include("secrets.h")`
自动包含，里面只有凭据示例里的值；**broker host/port 不在此文件，去
`include/app/AppConfig.h` 改**。

### 方式二：环境变量（优先级最高，不会回写源码）

在构建前设置（由 `scripts/load_build_config.py` 注入；不设置则使用头文件/默认值）：

```powershell
$env:APP_WIFI_SSID = 'your-ssid'
$env:APP_WIFI_PASSWORD = 'your-wifi-password'
$env:APP_MQTT_HOST = '192.168.1.10'   # LAN；以后改公网可设 '43.108.33.215'
$env:APP_MQTT_PORT = '1883'
$env:APP_MQTT_USERNAME = 'device-esp32-main'
$env:APP_MQTT_PASSWORD = 'your-mqtt-password'
pio run -e esp32dev
```

支持的字符串环境变量：`APP_WIFI_SSID`（必填非空）、`APP_WIFI_PASSWORD`、
`APP_MQTT_HOST`（必填非空；默认 `192.168.1.10`；仅裸主机名或 IPv4，明文 TCP，无 TLS）、
`APP_MQTT_USERNAME`、`APP_MQTT_PASSWORD`（匿名 broker 时两者留空）、
`APP_DEVICE_ID`（默认 `esp32-main`；3–32 位小写字母/数字/连字符且以字母数字开头，
需与后端登记一致）、`APP_SNTP_SERVER`（必填非空，默认 `pool.ntp.org`）、
`APP_FIRMWARE_VERSION`（默认 `0.2.0-p2`）。

整型环境变量：`APP_MQTT_PORT`（默认 1883，范围 1–65535）、
`APP_HEARTBEAT_INTERVAL_MS`（默认 30000，范围 5000–600000）；脚本按十进制解析，
越界时直接报构建错误。`APP_FAN_GPIO` / `APP_BUZZER_GPIO` 只在
`include/app/AppConfig.h` 中定义，由 `static_assert` 固定为 26/25，不提供环境变量覆盖。
旧版 `APP_MQTT_URI` 已移除，统一改为分别设置 `APP_MQTT_HOST` 与 `APP_MQTT_PORT`。

`deviceId` 决定主题前缀 `smarthome/v1/devices/<deviceId>` 和 MQTT ClientId
`device-<deviceId>`。若必填配置为空/非法，固件在 `App::begin()` 中打印配置错误并停在
安全循环，不启动 Wi-Fi/MQTT，GPIO 保持 LOW。**`include/secrets.h` 和真实凭据不得入库；
`secrets.example.h` 只有占位值。**

## 引脚与上电安全

唯一依据：`docs/hardware/GPIO_MAPPING.md`。

| 信号 | GPIO | 有效电平 | 固件行为 |
| --- | --- | --- | --- |
| 风扇控制 | GPIO26 | 高 = 开 | `FanControl::begin()` 最先尽量写 LOW、设 OUTPUT、再锁存 LOW；仅 `fan.setPower` 经 `FanControl::setPower()` 会改变它 |
| 有源蜂鸣器 | GPIO25 | 高 = 响（原理图注释为 S8050 NPN 驱动） | 启动即写 LOW 并保持，不提供远程蜂鸣器能力 |
| B3 / strapping | GPIO12 | — | 固件不 `pinMode`、不读写、不初始化 |

`FanControl::begin()` 在配置校验和联网之前执行：两个输出先写 LOW 再使能输出锁存，
GPIO26 有外部下拉，GPIO25 没有外部下拉故优先拉低。启动默认 `DeviceState.fanPower=false`。
`FanControl::setPower()` 用 `gpio_set_level` 写 GPIO26，返回非 `ESP_OK` 时结果为 failure，
不更新 `fanPower`。**上电瞬间的真实毛刺/电平与带载能力未在硬件上测量。**

**没有实现/驱动**：ambient_light（无 PWM/灯控）、buzzer 响铃、display、mode 切换。
它们在 `state` 中仅报告 `DEVICE_STATE.md` 的默认安全值，不代表已实现这些外设。

## 协议实现

### 连接、SNTP 与 MQTT 5.0

- 主题前缀：`smarthome/v1/devices/<deviceId>`；见 `Protocol.cpp`。
- 订阅（每次连接成功后重新订阅，全部 QoS1）：`command`、`config`、`automation`。
- 发布（全部 QoS1）：

| 主题后缀 | retain | 载荷 |
| --- | --- | --- |
| `command/ack` | 否 | `command_ack`：接受/拒绝 |
| `command/result` | 否 | `command_result`：终端成功或失败结果 |
| `state` | **是** | 完整 `state` 快照 |
| `availability` | **是** | `availability`：`online` + `reason` |
| `event` | 否 | `device_boot`（每次启动一次）和每 30 s 的 `heartbeat` |

只有 `state` 与 `availability` 被标为 retained；`config`/`automation` 仅订阅，不发布。

- Wi-Fi STA：`WiFi.begin(APP_WIFI_SSID, APP_WIFI_PASSWORD)`，`setAutoReconnect(true)`，
  链路断开时关闭 MQTT/传输并等待重连；另每 15 s 尝试 `WiFi.reconnect()`。
- SNTP：Wi-Fi 获得连接后 `sntp_set_sync_status(RESET)` + `configTime(0, 0, APP_SNTP_SERVER)`。
  只有 `sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED` **且**系统时间
  `time(nullptr) >= 946684800`（2000-01-01 UTC）才允许发起 MQTT CONNECT；链路重断会
  清除同步标志并重新等待。SNTP 未成功时永远不 publish availability online=true。
- MQTT 5.0 由 `lib/wolfMQTT`（`WOLFMQTT_V5`）通过明文 TCP 实现（未使用 Arduino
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
  retained → 完整 retained `state` → 首次 `device_boot` event（每此启动一次）→ 进入主循环，
  每 `APP_HEARTBEAT_INTERVAL_MS` 发 `heartbeat` event。所有消息信封 `source="esp32"`。
- 重连退避：初始 1 s，逐次翻倍到 60 s 上限，带 0–25% 的随机抖动；成功上线后重置为 1 s。
  除下文所说的缓存重放复用原出站消息外，每条新出站消息使用新 UUID `messageId`
  （`esp32-` + UUIDv4，符合 schema 的 `^[A-Za-z0-9._:-]{8,64}$`）。
- 收包：库按 8192-byte RX buffer 回调可能分片，固件按 topic/total_len/buffer_pos 重组；
  超过 4096-byte 协议上限的载荷被丢弃（仍回 PUBACK），空 topic/长度不一致也丢弃。
  入站队列最多 8 条，满时丢最旧一条（不使用 `COMMAND_BUSY`）。所有 inbound PUBLISH 在
  库回调第一时间刷新 `MqttTransport` 的本地 `lastInboundAtMs_` 时间戳（即使 topic 未知
  或 JSON 无效），并进入日志；当前不基于它改变心跳周期或主动离线。
- 收到的 `config`/`automation` 不解析、不应用；只记录日志并刷新上述本地入站时间戳。
  仅 `command` 进入 `fan.setPower` 处理。TLS/证书校验、MQTT 用户名密码以外的认证、
  持久化会话、配置/自动化/其他组件控制均不在本阶段实现范围。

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
- **无实时网络验证**：未实测 Wi-Fi、DHCP、SNTP 同步与校时后的墙钟；未实测与本项目
  后端/MQTT5 broker 的 CONNECT/CONNACK properties、Clean Start/session expiry、QoS1
  PUBACK、retained `state`、LWT 实际下发、重连/退避、心跳与长稳运行。`src/main.cpp`
  与 `src/app/*.cpp` 只通过了交叉编译，未在本机运行。
- **库行为未集成测试**：wolfMQTT 2.2.0 是随仓库携带的第三方源码（GPL-3.0-or-later，
  见 `lib/wolfMQTT/LICENSE`、`COPYING`），已启用 `WOLFMQTT_V5` 并实际编译进固件；其
  MQTT5 属性编码、SUBACK/PUBACK 行为和自动 keepalive 仅在源码层核对，未做 broker 环回
  验证。升级/替换该库需重新检查这些点并遵守 GPLv3。
- **明文传输**：仅 `mqtt://` 明文 TCP，无 TLS；生产环境需要额外 TLS 方案后再使用。
- **不持久化**：去重/命令缓存与 `fanPower` 只在 RAM；重启后默认 fan off、缓存清空，
  无法识别重启前的重复命令，也不恢复上次风扇状态。
- **状态展示范围**：`ambient_light`、`buzzer`、`display`、`mode` 只是默认占位值，无远程
  控制、无对应外设驱动；不要据此宣称这些能力已实现。
- **队列满**：入站队列满时丢最旧消息，不会发送 `COMMAND_BUSY`；协议允许可选处理，
  但高突发下可能丢命令（后端按协议重试）。
- **字段名偏差**：见上文，现行 schema 的 `data.state` 与任务口述的 `reportedState`
  不一致，本实现选择遵循 schema。
- **构建依赖网络**：首次构建需下载固定 pioarduino 平台/工具链；离线环境需预热
  PlatformIO 缓存。所有验证均在本机 Windows 完成，其他 OS/工具链未测。

## 真机验收建议（尚未执行）

上板后至少核对：串口启动顺序（GPIO LOW → Wi-Fi → SNTP → MQTT 5 CONNECT）；broker
看到保留的 `availability` online=true 与完整 `state`；订阅/收发主题及 QoS1；发一条
未过期 `fan.setPower(true)`，确认 ACK→GPIO26 变高→`command_result`→state→（保留）
顺序与字段；`fan.setPower` 后等离线阈值验证 LWT `online=false, reason="lwt"` 的 retained
消息且每次重连 `messageId` 不同；过期/参数错误/未知命令只出现 `accepted=false` ACK 且
GPIO26 不变；重复消息不二次动作；掉电重启后 fan 回到 off。此前这些均不能标记为已验。
