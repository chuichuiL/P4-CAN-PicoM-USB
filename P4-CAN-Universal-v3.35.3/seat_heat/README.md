# seat_heat — 座椅加热 / 方向盘加热注入（骨架，未实测）

## 现在的结论

这套固件能动的只有**写死的报文**：0x293（EAP 变道使能）、0x3FD（R79/EU 解锁）、
0x370（扭矩）、0x3E9（灯光请求）、0x3F8（电池预热）等。它没有通用 RAW TX 接口，
所以「能不能解锁座椅加热」取决于两件事，跟 EAP 那条路不一样：

1. **硬件**：后排座椅加热的加热丝在绝大多数 3/Y 上都在（当年 SR+ 就是 App 里
   花 300 刀 OTA 开通的）；方向盘加热看生产批次，大概 2020 年 10 月之后的车才有
   加热丝。硬件没有，CAN 发什么都不会热。
2. **配置**：加热开关是否出现、车身控制器 VCFRONT/VCRIGHT 是否肯驱动，取决于
   gateway 里的 vehicle config，而不是总线上有没有那一帧。这是报文注入**改不动**的部分。

## 三条路，按代价从低到高

| 路径 | 适用 | 说明 |
| --- | --- | --- |
| 特斯拉 App → 升级 | 硬件在位、配置锁定 | 后排座椅加热历史上就是内购项，买断永久随车，别折腾板子 |
| 服务模式/工具确认 | 硬件在位但无按钮 | 本固件有「Service mode entry」，但那只是进模式，不等于能改 config |
| 换件 + 改配置 | 硬件不在位 | 方向盘要换带加热丝的轮毂总成，再让服务端写 config |

## 想实测 CAN 侧能不能骗开

```bash
python3 reverse/seat_heat_probe.py status     # 先看车型 / 硬件提示
python3 reverse/seat_heat_probe.py arm        # RAW_TRANSITION, PRE/POST 各 5s
python3 reverse/seat_heat_probe.py marker A   # 打完立刻点屏幕上的加热按钮
python3 reverse/seat_heat_probe.py pull cap_A.csv
python3 reverse/seat_heat_probe.py analyze cap_A.csv
```

`analyze` 会列出「只在 POST 出现」的 ID 和「PRE/POST 稳定翻转」的字节位。
拿到候选位后，在车上再做一次 开→关，同一 byte/bit 反向翻转，才敢认定。

## 抓到位之后怎么接线

1. 把 `seat_heat_pure.h` 里的 `SEATHEAT_ID_REQUEST` / `_BYTE` / `_SHIFT` / `_MASK`
   和状态帧那几个常数换成实测值。
2. 照 `lighting/` 的结构加 `seat_heat_runtime.h`（帧模板池、TX barrier、NVS、统计）
   和 `seat_heat_web.h`（`/api/seatheat/stats`、`/api/seatheat/set`），
   在 `web_api.h` 的路由表里注册。
3. 门控必须带 `occupied`（压力传感器）和 `statusFresh`：无人值守干烧是这类功能
   最现实的坏法——座椅 NTC 保护在车身控制器里，你绕开它的请求链路它不一定兜底。

## 现实预期

即使抓到请求位、车身控制器也认了，你得到的也只是「空调界面没有按钮、但座椅在热」，
没有档位显示、没有按设定温度自动关，且 OTA 后可能被清。**官方内购 > 抓包注入**，
后者只在「这车本来就有硬件、官方又不卖给你」时才值得做。
