#pragma once

// 座椅加热 / 方向盘加热请求注入 — 决策层骨架（主机可编译，无 Arduino/IDF 依赖）。
//
// 状态：TODO(verify) —— ID 与位分配**尚未在车上确认**。
// 本文件只固定结构，真正的常数必须由 reverse/seat_heat_probe.py 抓包得出后填入。
// 不要凭猜测烧车：填错位的后果是改写无关信号，轻则 DTC，重则让 VCFRONT/VCRIGHT
// 收到非法组合。
//
// 与 lighting/ 的同构点：都是「在 BODY 总线覆写一个请求位，然后读回车辆自报的
// 状态帧做闭环」。区别：灯光请求位是实测过的；座椅加热的请求位还没有实测数据。
//
// 通道假设（待抓包确认）：座椅加热属于 VCFRONT / VCRIGHT 车身域，走 BODY 总线；
// 方向盘加热若由转向柱模块 SCCM 驱动，也可能落在 CHASSIS。抓包时 A/B/C 三路都要看。

#include <stdint.h>
#include <string.h>

// ---------------------------------------------------------------------------
// 目标帧（占位，等抓包结果替换）
// ---------------------------------------------------------------------------

// 请求帧：屏幕按下加热按钮后，总线上稳定翻转的那一帧。
static constexpr uint16_t SEATHEAT_ID_REQUEST = 0x3D2;   // TODO(verify) 占位
static constexpr uint8_t  SEATHEAT_REQ_BYTE     = 1;      // TODO(verify)
static constexpr uint8_t  SEATHEAT_REQ_SHIFT    = 0;      // TODO(verify)
static constexpr uint8_t  SEATHEAT_REQ_MASK     = 0x03;   // TODO(verify) 常见 2bit 档位

// 状态帧：车自己广播的“加热实际在跑”反馈，用来做闭环与安全兜底。
static constexpr uint16_t SEATHEAT_ID_STATUS = 0x3F8;    // TODO(verify) 占位
static constexpr uint8_t  SEATHEAT_ST_BYTE   = 5;         // TODO(verify)
static constexpr uint8_t  SEATHEAT_ST_SHIFT  = 6;         // TODO(verify)

// 档位取值。3/Y 的前排座椅加热档位语义一般是 0=off,1=low,2=med,3=high；
// 后排同理但多为 0..3。填之前先在车机上把每一档都点一遍，核对状态帧变化。
static constexpr uint8_t SEATHEAT_LEVEL_OFF  = 0;
static constexpr uint8_t SEATHEAT_LEVEL_LOW  = 1;
static constexpr uint8_t SEATHEAT_LEVEL_MED  = 2;
static constexpr uint8_t SEATHEAT_LEVEL_HIGH = 3;

// ---------------------------------------------------------------------------
// 校验和：Tesla 车身帧是加和校验（见 tesla_can_fields_pure.h）
//   checksum = (id>>8) + (id&0xFF) + data[0..6]，取低 8 位，放 data[7]
// ---------------------------------------------------------------------------

static inline uint8_t seatHeatChecksum(uint16_t canId, const uint8_t *d) {
  uint16_t s = (uint16_t)(canId >> 8) + (uint16_t)(canId & 0xFFu);
  for (uint8_t i = 0; i < 7u; ++i) s += d[i];
  return (uint8_t)s;
}

static inline uint8_t seatHeatReadLevel(const uint8_t *d, uint8_t dlc) {
  if (!d || dlc <= SEATHEAT_REQ_BYTE) return 0xFF;
  return (uint8_t)((d[SEATHEAT_REQ_BYTE] >> SEATHEAT_REQ_SHIFT) & SEATHEAT_REQ_MASK);
}

static inline void seatHeatWriteLevel(uint8_t *d, uint8_t level) {
  const uint8_t m = (uint8_t)(SEATHEAT_REQ_MASK << SEATHEAT_REQ_SHIFT);
  d[SEATHEAT_REQ_BYTE] = (uint8_t)((d[SEATHEAT_REQ_BYTE] & ~m) |
                                   ((level & SEATHEAT_REQ_MASK) << SEATHEAT_REQ_SHIFT));
}

// 4bit 翻转计数通常在 data[6] 高半字节，和 0x293 的做法一致；
// 若抓包显示这帧没有计数器，把下面这个计数步进删掉。
static inline void seatHeatBumpCounter(uint8_t *d) {
  const uint8_t c = (uint8_t)(((d[6] >> 4) + 1u) & 0x0Fu);
  d[6] = (uint8_t)((d[6] & 0x0Fu) | (uint8_t)(c << 4));
}

// ---------------------------------------------------------------------------
// 决策：是否允许覆写
// ---------------------------------------------------------------------------
// 与固件其它模块一致的门控原则：
//   1. 只能在车辆已上电、且该功能在用户界面被显式请求时才发；
//   2. 车主不在车内（无人/驻车）时必须禁止 —— 座椅加热无人值守长时间干烧是
//      最典型的故障来源；
//   3. 状态帧超时必须停发并回到原厂值。
typedef struct {
  bool     featureEnabled;   // 控制台开关
  bool     hvacOn;           // 空调/12V 供电就绪
  bool     occupied;         // 座椅占用（压力传感器）
  bool     userRequested;    // 用户本次会话点过加热
  bool     statusFresh;      // 状态帧在时效内
  uint8_t  requestedLevel;   // 期望档位
} SeatHeatCtx;

static inline bool seatHeatMayTransmit(const SeatHeatCtx *c) {
  if (!c) return false;
  if (!c->featureEnabled || !c->hvacOn) return false;
  if (!c->occupied) return false;        // 无人不加热
  if (!c->userRequested) return false;   // 必须是一次显式动作
  if (!c->statusFresh) return false;     // 读不到反馈就不盲发
  if (c->requestedLevel > SEATHEAT_LEVEL_HIGH) return false;
  return true;
}

// 组装一帧请求。返回 false 表示该帧长度不足，调用方应丢弃。
static inline bool seatHeatCompose(uint8_t *d, uint8_t dlc, uint8_t level) {
  if (!d || dlc < 8) return false;
  seatHeatWriteLevel(d, level);
  seatHeatBumpCounter(d);
  d[7] = seatHeatChecksum(SEATHEAT_ID_REQUEST, d);
  return true;
}
