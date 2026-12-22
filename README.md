# SmartEnvHub Phase 3 — ESP32 环境遥测与运行配置

本目录是 Phase 3 的 ESP32（`esp32dev`，Arduino framework）固件。在保留 Phase 2
风扇安全控制闭环（Wi-Fi + SNTP + MQTT 5.0/QoS1，先 ACK、再写 GPIO26、再发送
`command_result` 与完整 retained `state`）的基础上，新增 AHT20/BMP280/GY-302
环境采样、LD2410C OUT 布尔存在检测、`telemetry` 周期上报，以及 retained `config`
的版本门禁、`config_applied` 回执和 NVS 持久化。仍无除 `fan.setPower` 外的远程
控制能力。

模块化结构保持 Phase 2 的拆分：`src/main.cpp` 仍为 19 行，`setup()`/`loop()` 仅调用
`app::App::instance()` 的 `begin()` / `loop()`；Phase 3 的纯逻辑放在 `lib/app_core`
并新增 15 个 host Unity 用例（总计 30 个）。

**验证边界（请先读）**：2026-12-22 已在本机实际完成 Phase 3 的 `pio run -e esp32dev`
编译、`pio test -e host` 单元测试（30/30）以及 21 条生成载荷的 JSON Schema 校验。
**没有**烧录或连接真机：未实测 Wi-Fi 关联、SNTP 校时、真实 MQTT5 broker 握手/PUBACK、
LWT、GPIO 电压，也**未实测**任何 I²C 传感器读数、I²C 地址扫描结果、LD2410C OUT
电平/极性或 NVS 断电恢复。详细数字和未验证项见下文。

## 目录

| 路径 | 内容 |
| --- | --- |
| `platformio.ini` | 固定 pioarduino `55.03.313`（Arduino-ESP32 `3.3.13`）；`esp32dev` 与 `host` 两个 env |
| `src/main.cpp` | 最小入口（19 行）：`setup()` / `loop()` 仅调用 `app::App::instance().begin()` / `loop()` |
| `include/app/App.h`、`src/app/App.cpp` | 顶层 `App` 单例：启动顺序、`Topics` / `CommandHandler` 编排、上线握手、心跳、入站命令/配置派发、遥测与故障事件调度、重连退避 |
| `include/app/AppConfig.h`、`src/app/AppConfig.cpp` | **集中配置入口**：风扇/蜂鸣器引脚、Phase 3 I²C/存在检测引脚与地址、Wi-Fi/SNTP、broker host/port、设备 ID、心跳与 MQTT 调优的类型化常量；运行前校验 |
| `include/app/WifiTime.h`、`src/app/WifiTime.cpp` | Wi-Fi STA 连接、掉线重连与 15 s 踢线，SNTP 请求与校时门禁 |
| `include/app/MqttTransport.h`、`src/app/MqttTransport.cpp` | wolfMQTT 2.2.0 传输：MQTT 5 CONNECT（含属性/LWT）、QoS1 发布/订阅、收包分片重组与队列、入站 liveness 时间戳 |
| `include/app/FanControl.h`、`src/app/FanControl.cpp` | 上电安全输出：GPIO26 风扇（仅 `begin()` / `setPower()`）和 GPIO25 蜂鸣器（只拉低，无控制 API）；不碰 GPIO12 |
| `include/app/SensorHub.h`、`src/app/SensorHub.cpp` | ESP32 传感器适配层：共享 I²C 初始化/扫描、AHT20/BMP280/BH1750 寄存器时序与状态机、LD2410C OUT（仅 GPIO27 布尔输入）；失败只失效对应 metric |
| `include/app/ConfigStore.h`、`src/app/ConfigStore.cpp` | Arduino `Preferences` NVS：仅保存 appliedVersion + 两个间隔，带 magic/layout/CRC32 与回读校验；损坏或缺失回退默认值 |
| `lib/app_core/src/app/Protocol.{hpp,cpp}` | 主题/ID 规则、可用 host 编译的 JSON envelope 构造器、完整默认状态 |
| `lib/app_core/src/app/CommandHandler.{hpp,cpp}` | 纯逻辑命令校验、去重/重放、ACK→执行→结果/状态批次生成 |
| `lib/app_core/src/app/Telemetry.{hpp,cpp}` | host 可测的 5 metric 快照/范围校验、`telemetry`、`sensor_fault`、`config_applied` 构造器 |
| `lib/app_core/src/app/SensorMath.{hpp,cpp}` | AHT20 CRC-8/帧解码、BMP280 calibration/压力 Bosch 补偿、BH1750 转换等转换纯函数 |
| `lib/app_core/src/app/ConfigController.{hpp,cpp}` | 严格解析 config、版本门禁（仅严格更大版本应用）、校验/持久化失败语义与 `ConfigDecision` |
| `lib/app_core/src/app/TelemetryRuntime.{hpp,cpp}` | wrap-safe 遥测调度（无补发）与每 metric 30 s `sensor_fault` 限流 |
| `lib/wolfMQTT/` | 随仓库携带的 wolfMQTT `2.2.0` 源（GPL-3.0-or-later），启用 `WOLFMQTT_V5` |
| `include/secrets.example.h` | 不入库的凭据示例（复制为 `include/secrets.h`）：Wi-Fi/SNTP/MQTT 用户名密码/设备 ID，无真实密钥；broker host/port、传感器引脚/地址在 `include/app/AppConfig.h` |
| `test/test_phase3/test_main.cpp` | Phase 3 新增 15 个 Unity host 用例：转换/补偿、invalid 读数、payload schema 形状、调度/限流、config 版本语义 |
| `scripts/load_build_config.py` | 从环境变量注入 `APP_*` 字符串及 `APP_MQTT_PORT` / `APP_HEARTBEAT_INTERVAL_MS` 整数；为 PlatformIO LDF 补 Arduino-ESP32 Network include 路径 |
| `scripts/validate_outputs.py` | 用 `jsonschema` 校验 `.pio/schema-validation/*.jsonl` 中所有测试生成的载荷（也可显式传文件） |
| `test/test_protocol/test_main.cpp` | Phase 2 Unity host 单元测试（15 个，不依赖 Arduino/ESP32；保持全部通过） |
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

### 本地验收记录（2026-12-22，Windows，Phase 3，仅编译与 host 测试）

| 命令 | 结果 | 证据 |
| --- | --- | --- |
| `pio run -e esp32dev` | **SUCCESS**，退出码 0，耗时 43.96 s；零 warning/error | `.pio/build-log.txt`；固件 `.pio/build/esp32dev/firmware.bin` |
| `pio test -e host` | **PASSED**：30/30 用例通过（`test_phase3` 15 个 4.006 s，`test_protocol` 15 个 3.602 s；总计 7.608 s，Unity 2.6.1） | `.pio/host-test-log.txt` |
| `python scripts/validate_outputs.py` | **OK**：21 条生成载荷通过 6 个协议 schema 校验（availability=2, command_ack=6, command_result=4, event=5, state=2, telemetry=2） | `.pio/validate-outputs-log.txt` |

整理完 `src/main.cpp` 的入口注释后，又以同一镜像做了一次最终增量构建确认：
**SUCCESS**（21.28 s，RAM/Flash 仍为 68,428 / 1,070,222 bytes）。

固件尺寸与内存（PlatformIO 构建输出）：

- RAM：20.9%（68,428 / 327,680 bytes）；Flash：81.7%（1,070,222 / 1,310,720 bytes）。
- `firmware.bin`：1,085,056 bytes；`firmware.factory.bin`（合并镜像）：1,150,592 bytes。
- 实际使用的平台/工具链：pioarduino `esp32dev @ 55.3.313`，
  `framework-arduinoespressif32 @ 3.3.13`，`framework-arduinoespressif32-libs @ 5.5.0`，
  `toolchain-xtensa-esp-elf @ 14.4.0+20261030`，`tool-esptoolpy @ 5.6.0`，
  `ArduinoJson @ 7.4.3`。

**本轮 Phase 3 未重新执行环境变量覆盖构建**（此前 Phase 2 的覆盖验证记录见 git 历史）；
本轮只验证了默认配置的 `pio run -e esp32dev` 与 `pio test -e host`。`APP_*` 注入机制
本轮未改动，但新增的运行时 config/NVS 与传感器路径没有用环境变量覆盖配置编译过。
最终构建产物是默认配置（`APP_WIFI_SSID=""`），不含任何测试凭据。

> **关于 Flash 数字变化**：Phase 2 重构后默认构建为 Flash 1,012,674 B（77.3%）/
> RAM 66,492 B（20.3%）。Phase 3 默认构建为 1,070,222 B / 68,428 B，即 +57,548 B
> Flash、+1,936 B RAM；增长来自共享 I²C（Wire）、Preferences NVS、ArduinoJson
> config/telemetry 与新增 host-test 纯逻辑等。仍远低于 `esp32dev` 默认分区上限，
> 但同样只经过交叉编译，未做真机验证。

`.pio/` 是生成物且被 git 忽略；上述日志是工作区本机证据，不是可复现的 CI 记录。
规范化日志为 `.pio/build-log.txt`、`.pio/host-test-log.txt`、
`.pio/validate-outputs-log.txt`。测试生成的实际 payload 在
`.pio/schema-validation/messages.jsonl` 与 `.pio/schema-validation/phase3.jsonl`
（后者含 2 条 telemetry、2 条 config_applied、1 条 sensor_fault 样例）。

Phase 2 的 15 个用例继续全部通过：主题与 UUID/messageId 规则、完整默认状态、
availability/LWT 与上线快照、ACK/result/event 形状、合法/过期/参数错误/不支持命令、
ACK→执行→result→完整 state 次序、重复 `messageId` 缓存重放且不二次执行、成功后同
`commandId` 新 `messageId` 重放、拒绝不改状态、GPIO 写失败保持状态并回
`COMMAND_EXECUTION_FAILED`、ACK 未发出时 `abortPending` 允许重试、32 条缓存上限。

Phase 3 新增 15 个用例：AHT20 CRC-8/状态/换算与错误帧；BMP280 calibration 解析、
原始帧拆分、Bosch 压力补偿与退化系数保护（不输出内部温度）；BH1750 换算；
`telemetry` 五 metric 结构、valid=false 时无 value 且保留 unit、NaN/越界回落为
invalid；`sensor_fault` 码/消息规范化与限流；`config_applied` 成功/失败形状及顶层
`correlationId`；`telemetry/environment` 主题且非 retained；严格版本语义（仅更大版本
应用、同级/旧级 success=true 且不改配置、越界/类型/多余字段失败为
`CONFIG_APPLY_FAILED` 并保留旧值、NVS 写失败不提交、应用失败恢复版本号回退）；
遥测调度不补发、wrap-safe；限流窗口、读操作无副作用、reset。

host 测试仅链接 `lib/app_core`，不编译 `src/main.cpp` 或 `src/app/` 适配层，
因此 **不验证** 真实网络/SDK transport、ESP32 Wire/Preferences 适配层行为。

`validate_outputs.py` 校验的是 C++ builder 生成的 JSON 样例（availability、
command_ack、command_result、event、state、telemetry 六类，共 21 条：旧 16 条 +
新增 5 条），不是 ESP32 二进制本身。运行后生成的 JSONL 不依赖 ESP32 真机。

## 配置（凭据不入库）

### 改哪里

| 要改什么 | 位置 | 说明 |
| --- | --- | --- |
| **本地 LAN 测试的 broker host / port** | `include/app/AppConfig.h` 的 `APP_MQTT_HOST` / `APP_MQTT_PORT` | `APP_MQTT_HOST` 默认 `"192.168.1.10"` 只是占位。DHCP 改了 broker 主机地址后，只改这一行并重新编译烧录。`APP_MQTT_HOST` 写裸主机名或 IPv4，不能带 `mqtt://`、端口或路径（校验会拒绝空白及 `@ ? # :`、斜杠）。 |
| **未来公网 IP** | 同上 | 计划公网 IP：**43.108.33.215**。示例：`#define APP_MQTT_HOST "43.108.33.215"`，并按公网/端口转发设置 `APP_MQTT_PORT`（默认 1883）。默认值保持本地占位地址，方便未上公网时本地编译。 |
| Wi-Fi SSID/密码、SNTP 服务器、MQTT 用户名/密码、设备 ID | `include/secrets.h`（不入库）或构建环境 `APP_*` | 见下。 |
| 引脚、心跳默认值、MQTT 超时/重连调优 | `include/app/AppConfig.h` 的 `kAppConfig` 常量与 `kMqttTuning` | `APP_FAN_GPIO=26`、`APP_BUZZER_GPIO=25`（`static_assert` 固定为已验证引脚且禁止 GPIO12）、`APP_HEARTBEAT_INTERVAL_MS=30000`。它是未加载 NVS 配置时的编译期默认心跳；运行时被 broker 下发并持久化的 `heartbeatIntervalMs` 覆盖。 |
| **运行时配置**（`telemetryIntervalMs`、`heartbeatIntervalMs`） | MQTT retained `config` 消息（由后端下发） | 设备已订阅 `smarthome/v1/devices/<id>/config`。合法新版本经 `ConfigController` 校验后写 NVS 并应用，回 `config_applied`。范围：telemetry 2000–3600000 ms、heartbeat 5000–600000 ms；详见下文“Phase 3：配置、NVS 与遥测”。 |
| **Phase 3 传感器引脚/I²C 地址/OUT 极性** | `include/app/AppConfig.h` 的 `kSensorConfig`（`SensorConfig` 类型） | 默认共享 I²C：`i2cSdaGpio=21`、`i2cSclGpio=22`、`i2cClockHz=100000`；AHT20 地址 `0x38`、BH1750 `0x23`、BMP280 `0x00` 表示启动时探测 `0x76`→`0x77`（芯片 ID `0x58`）；`presenceGpio=27`；`presenceActiveHigh=true` **是未经真机确认的假设**，上板后如模块 OUT 空闲高、检测时拉低则改为 `false`。这些引脚/地址由 `static_assert` 固定为文档规定值（SDA21/SCL22/OUT27，禁止 GPIO12/16/17）。 |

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
`APP_FIRMWARE_VERSION`（默认 `0.3.0-p3`）。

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
- `automation` 仍只订阅/参与 liveness，不解析、不执行。除 `fan.setPower` 与上述
  config 应用外无新增远程控制，也不发布任何未定义协议主题。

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
| `event` | 否 | `device_boot`（每次启动一次）、`heartbeat`（默认每 30 s，可被运行时配置改）、`sensor_fault`、`config_applied` |
| `telemetry/environment` | 否 | `telemetry`：5 个环境 metric（见 Phase 3 章节；默认每 5 s） |

只有 `state` 与 `availability` 被标为 retained；telemetry 与 event 不 retained；
`config`/`automation` 仅订阅，配置回执发到 `event` 而不是 `config` 主题。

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
   retained → 完整 retained `state` → 首次 `device_boot` event（每此启动一次）→ 进入主循环。
  进入 online loop 后按当前 `heartbeatIntervalMs` 发 `heartbeat` event，按
  `telemetryIntervalMs` 采样并发布 `telemetry`（首个周期按上线时刻重新起算）。
  所有消息信封 `source="esp32"`。
- 重连退避：初始 1 s，逐次翻倍到 60 s 上限，带 0–25% 的随机抖动；成功上线后重置为 1 s。
  除下文所说的缓存重放复用原出站消息外，每条新出站消息使用新 UUID `messageId`
  （`esp32-` + UUIDv4，符合 schema 的 `^[A-Za-z0-9._:-]{8,64}$`）。
- 收包：库按 8192-byte RX buffer 回调可能分片，固件按 topic/total_len/buffer_pos 重组；
  超过 4096-byte 协议上限的载荷被丢弃（仍回 PUBACK），空 topic/长度不一致也丢弃。
  入站队列最多 8 条，满时丢最旧一条（不使用 `COMMAND_BUSY`）。所有 inbound PUBLISH 在
  库回调第一时间刷新 `MqttTransport` 的本地 `lastInboundAtMs_` 时间戳（即使 topic 未知
  或 JSON 无效），并进入日志；当前不基于它改变心跳周期或主动离线。
- 收到的 `config` 进入 `App::handleConfigMessage()` → `ConfigController::accept()`
  （版本门禁/持久化/`config_applied`，详见 Phase 3 章节）；`automation` 仍不解析、
  不应用，只记录日志并刷新上述本地入站时间戳。仅 `command` 能驱动 `fan.setPower`。
  TLS/证书校验、MQTT 用户名密码以外的认证、持久化会话（MQTT session，非 NVS 配置）、
  自动化/其他组件控制均不在本阶段实现范围。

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
- **Phase 3 传感器全部未上板**：未执行真实 I²C 扫描，AHT20 地址 0x38、BMP280 实际为
  0x76 还是 0x77、BH1750 是否应答 0x23 均未确认；AHT20 时序（上电/初始化等待、触发后
  90 ms 是否足够）、CRC/状态位、BMP280 calibration/ADC 读数、BH1750 量程、LD2410C OUT
  真实电平与 `presenceActiveHigh=true` 的默认假设都没有真机证据。若实际读数不符，先
  用逻辑分析仪/I²C 扫描和模块资料核对配置与驱动时序，不能把编译通过当作读数正确。
- **Phase 3 运行时行为仅 host 逻辑/schema 验证**：没有真实 broker 验证 retained config
  的到达/重发、30 s `sensor_fault` 限流、每秒/分钟级长稳发射与调度抖动、NVS 在真机
  掉电重启后的恢复（含写入失败/损坏回退）。`Preferences` 写入只在交叉编译中检查，
  未经硬件；`SensorHub` 的 Arduino/Wire 调用也没有硬件时序测试。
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
  `heartbeatIntervalMs`）写入 NVS 外，去重/命令缓存、`fanPower` 与遥测只在 RAM；
  重启后默认 fan off、缓存清空，无法识别重启前的重复命令，也不恢复上次风扇状态。
- **状态展示范围**：`ambient_light`、`buzzer`、`display`、`mode` 只是默认占位值，无远程
  控制、无对应外设驱动；不要据此宣称这些能力已实现。
- **队列满**：入站队列满时丢最旧消息，不会发送 `COMMAND_BUSY`；协议允许可选处理，
  但高突发下可能丢命令（后端按协议重试）。
- **字段名偏差**：见上文，现行 schema 的 `data.state` 与任务口述的 `reportedState`
  不一致，本实现选择遵循 schema。
- **构建依赖网络**：首次构建需下载固定 pioarduino 平台/工具链；离线环境需预热
  PlatformIO 缓存。所有验证均在本机 Windows 完成，其他 OS/工具链未测。

## 真机验收建议（尚未执行）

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
