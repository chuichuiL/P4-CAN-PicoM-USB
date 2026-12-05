# P4-CAN Universal Unlock — Headless USB 版 (v3.35.3.10 noreboot-plus)

在 **Waveshare ESP32-P4-Pico / Pico-M（无板载 WiFi）** 上运行 P4-CAN Universal Unlock 固件，并通过 **USB 数据线**（而非 WiFi）打开原版仪表盘、控制车辆功能。

固件基线：**[VictorHall6055/P4can-universal-noreboot-plus](https://github.com/VictorHall6055/P4can-universal-noreboot-plus)** `3.35.3.10`（含 TLSSC 免重启、座椅记忆、灯光交互增强；上游为 CARyanChan/P4can-universal-noreboot 与 i520e3e4/p4can-unlock-more）。

本项目在 [06066060606060/P4can-universal-unlock](https://github.com/06066060606060/P4can-universal-unlock) 的衍生版本（GPL v3），在原作者固件基础上增加了：

- **无 WiFi（无 C6）支持**：去掉对 ESP32-C6 协处理器的依赖，直接跑在纯 P4 板子上。
- **USB 串口承载的完整仪表盘**：复用原固件的全部 Web API（100+ 端点），把 HTTP 传输层换成 USB 串口，浏览器里打开的就是原版仪表盘（支持中文/英文）。
- **首次启动选车型**：支持 5 种车型，首次开机在界面里选，或随时点「更改」切换。
- **座椅加热注入骨架（实验性，未实测）**：`seat_heat/` 下的实验代码，尚未实车验证。

> ⚠️ 面向有 EAP/FSD 订阅的特斯拉 Model 3 / Model Y 车主。车辆改装有风险，请自行评估、遵守当地法律法规。

## 特性

- Nag-killer（减少 AP 方向盘提醒）
- 高级 EAP / Auto Blinker（NOA 自动打转向灯）
- EU 解锁（绕过 R79 限制）
- 召唤解锁（TLSSC）
- 连续 AP、ISA 提示音抑制、关闭驾驶员监控
- FSD 可视化、踏板映射、电池预热、S3XY BLE 按键
- 国家/地图区域伪装、服务模式
- **USB 有线控制**（无需 WiFi/AP）

部分功能需要有效的 EAP/FSD 订阅。

## 硬件

- Waveshare **ESP32-P4-Pico / Pico-M**（ESP32-P4 rev v3.x，32MB Flash，板载 32MB PSRAM，无板载 WiFi）
- 3 × SN65HVD230 CAN 收发器（建议拆除 120Ω 终端电阻、开启高速模式）
- Type-C 数据线（接电脑，走 CH343 UART0）

## 接线

| CAN 总线 | 信号 | GPIO | 位置提示（P4-Pico-M） |
| --- | --- | --- | --- |
| CAN 1 BODY | TX / RX | GPIO20 / GPIO21 | 按丝印找 GPIO20 / GPIO21 |
| CAN 2 CHASSIS | TX / RX | GPIO22 / **GPIO23** | GPIO23 = 40-pin 排针**右侧从上往下第 10 个** |
| CAN 3 PARTY | TX / RX | GPIO26 / GPIO27 | 按丝印找 GPIO26 / GPIO27 |

每个总线接一个 SN65HVD230：TX/RX 接上表 GPIO，3.3V/GND 接开发板电源，CANH/CANL 并到车上对应总线的 CANH/CANL。建议拆除模块上的 120Ω 终端电阻（车上已有终端）。

> 排针脚号请以开发板丝印为准。部分批次的 40-pin 丝印沿用 Pico 风格 `GPxx` 标注，与 ESP32-P4 的实际 GPIO 编号可能不完全一致（例如 GPIO23 在右侧第 10 个位置，而该位置丝印可能写作 `RUN`）。
> 若接线不确定，可在仪表盘的「CAN GPIO」设置页核对/修改三路 CAN 的引脚（写入 NVS，掉电保留，改后需重启）。
> 以上为上游固件默认引脚（GPIO23 在 P4-Pico 上可用）。

## 编译

工具链：Arduino-ESP32 **3.3.12**，板型 `ESP32P4 Dev Module`。

```text
esp32:esp32:esp32p4:ChipVariant=postv3,FlashSize=32M,PartitionScheme=app5M_fat24M_32MB,PSRAM=enabled,USBMode=hwcdc,CDCOnBoot=cdc,FlashMode=qio
```

命令行：

```bash
arduino-cli compile --fqbn "esp32:esp32:esp32p4:ChipVariant=postv3,FlashSize=32M,PartitionScheme=app5M_fat24M_32MB,PSRAM=enabled,USBMode=hwcdc,CDCOnBoot=cdc,FlashMode=qio" .
```

> 中文界面已在 `index_html.h` 中内置（由 `zh-CN/dashboard_source.zh-CN.html` 生成）。

## 烧录

### 方式一：直接下载预编译固件（推荐，免编译）

到 [Releases](https://github.com/chuichuiL/P4-CAN-PicoM-USB/releases) 下载：

| 文件 | 说明 | 烧录地址 |
| --- | --- | --- |
| `P4-CAN-Universal-v3.35.3.ino.merged.bin` | 整片镜像（32MB，含 bootloader/分区表/app） | **0x0** |
| `P4-CAN-Universal-v3.35.3.ino.bin` | 仅应用分区（OTA/已有 bootloader 时用） | 0x10000 |

```bash
esptool --chip esp32p4 -p <PORT> -b 460800 write_flash 0x0 P4-CAN-Universal-v3.35.3.ino.merged.bin
```

### 方式二：自行编译后烧录

用 esptool 烧整片镜像（合并镜像烧到 `0x0`）：

```bash
esptool --chip esp32p4 -p <PORT> -b 460800 write_flash 0x0 <firmware>.merged.bin
```

（ESP32-P4 的 bootloader 在 0x2000，merged.bin 从 0x0 起为完整整片镜像。）

## 最简用法：零依赖，双击即用（推荐给普通用户）

`usb-dashboard/P4-CAN-USB控制台.html` 是一个**自包含单文件**，把串口桥接直接做进了网页（Web Serial）。
使用者**不需要安装 Python，也不需要命令行**：

1. 用 **Chrome 或 Edge** 打开这个 `.html` 文件（双击即可）。
2. 点右下角「**连接开发板**」，在弹出的串口列表里选开发板那个口。
3. 完事——页面就是完整中文仪表盘，实时控制。设置掉电保存。

> 需要 Chrome / Edge（Firefox、Safari 不支持 Web Serial）。
> 若某个浏览器提示无法访问串口，改用 Python 方式（见下）即可。

## USB 界面使用（Mac / Windows）

1. 用 Type-C 数据线连接开发板与电脑。
2. 运行 USB 界面程序：

```bash
# Mac
python3 usb-dashboard/p4can_dashboard.py

# Windows
python usb-dashboard\p4can_dashboard.py --port COM3
```

3. 浏览器自动打开 `http://127.0.0.1:8765`，即原版仪表盘（可在界面里控制所有参数）。

参数：

- `--port`：指定串口（默认自动检测；Windows 如 `COM3`，Mac 如 `/dev/cu.usbmodemXXXX`）
- `--baud`：默认 460800
- `--lang zh|en`：界面语言（默认中文）
- `--web`：HTTP 端口（默认 8765）

依赖：`pyserial`（`pip install pyserial`）。

## 车型选择（5 种）

首次开机会自动进入「选车型」界面；已配置的板子点车型卡片上的「更改」即可切换（切换后自动重启）。

- Model Y L
- Model Y Juniper
- Model Y Legacy
- Model 3 Highland
- Model 3 Legacy

三种车型 CAN 接线完全相同，换车只改软件设置。设置保存在板载 NVS，掉电不丢。

## 目录结构

```
P4can-universal-noreboot/   固件源码（Arduino sketch, v3.35.3.10 noreboot-plus）
  ├── P4can-universal-noreboot.ino
  ├── serial_webserver.h     串口承载 HTTP 的实现（headless 用）
  ├── web_api.h              原 Web API（全部端点复用）
  ├── seat_heat/             座椅加热注入（实验性）
  └── ...
usb-dashboard/              USB 控制界面（Python + 仪表盘资源）
  ├── p4can_dashboard.py
  └── web/                   原版仪表盘 HTML/字体/图标
LICENSE                     GNU GPL v3
```

## 免责声明

本项目仅供学习研究。车辆改装、诊断、报文注入存在安全与法律风险，可能导致保修失效、车辆故障或人身伤害。使用者需自行承担全部后果，并遵守所在地法律法规。

## 许可证与致谢

- 本项目基于 [06066060606060/P4can-universal-unlock](https://github.com/06066060606060/P4can-universal-unlock)（原作者），按其 **GNU GPL v3** 协议开源。原项目的所有权利归原作者所有。
- 本项目同样以 **GNU GPL v3 or later** 发布，见 [LICENSE](LICENSE)。
- 若你分发本项目的修改版，请同样保留 GPL v3 协议与原作者署名。
