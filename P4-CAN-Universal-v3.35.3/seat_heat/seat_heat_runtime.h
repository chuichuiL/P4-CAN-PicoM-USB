#pragma once
// seat_heat — 通用“车身请求帧”注入器（面板可配 ID/字节/档位，无需改固件）。
//
// 目的：车机屏幕里没有座椅加热/方向盘加热按钮时，用这块 P4-CAN 板按周期把
// “请求帧”打到对应总线，让 VCFRONT/VCRIGHT 去驱动加热丝。
//
// 三个必须知道的前提：
//   1. 这是“发请求”，不是改车辆配置。控制器若在自己的 config 里没开这项，
//      收到请求也可能拒绝。认不认必须实测，别当成必然能用。
//   2. ID/字节/档位不是猜的。先用 reverse/seat_heat_probe.py 在车上抓包，
//      找出“按按钮前后稳定翻转”的帧，再把参数填进来。
//   3. 默认 enabled=false。不配置就完全不动总线，不影响任何现有功能。
//
// 硬性安全门控（面板不能放宽）：
//   - 无人不加热：occup 必须为 true 才发 on。
//   - 自动熄火：连续加热超过 maxOnSeconds 强制关。
//   - 传输不可用（bus-off / USB 被动 / 非 running）立即停发。

#include <Preferences.h>
#include "../p4_can.h"

struct SeatHeatCfg {
  uint8_t  version = 1;
  bool     enabled = false;
  uint8_t  bus = 0;              // 0=BODY 1=CHASSIS 2=PARTY
  uint16_t canId = 0;            // 请求帧 ID
  uint8_t  dlc = 8;
  uint8_t  base[8] = {};         // 基础载荷（抓包里除档位外的字节照抄）
  uint8_t  valueByte = 0;        // 档位落在哪个字节
  uint8_t  valueMask = 0x03;     // 档位占几位
  uint8_t  valueShift = 0;       // 档位起始位 0..7
  uint8_t  offValue = 0;
  uint8_t  onValue = 1;          // 低档；level=2/3 直接按档位写
  uint16_t periodMs = 200;
  bool     checksum = true;      // 末字节加和校验（dlc>=8 时才写）
  uint8_t  counterByte = 0xFF;   // 4bit 计数所在字节，0xFF=不用
  uint8_t  counterShift = 4;     // 0 或 4
  uint16_t maxOnSeconds = 1800;
};

static portMUX_TYPE seatHeatMux = portMUX_INITIALIZER_UNLOCKED;
static SeatHeatCfg seatHeatCfg;
static bool     seatHeatLoaded = false;
static bool     seatHeatOccupied = false;
static bool     seatHeatOn = false;
static bool     seatHeatOffPending = false;
static uint8_t  seatHeatLevel = 0;      // 0=off 1..3=档位
static uint32_t seatHeatOnSinceMs = 0;
static uint32_t seatHeatLastTxMs = 0;
static uint8_t  seatHeatOffLeft = 0;
static uint32_t seatHeatTxOk = 0, seatHeatTxFail = 0;
static char     seatHeatReason[40] = "idle";
static uint32_t seatHeatStatusMs = 0;
static uint8_t  seatHeatStatusVal = 0xFF;

static void seatHeatSetReason(const char *r) {
  strncpy(seatHeatReason, r ? r : "", sizeof(seatHeatReason) - 1);
  seatHeatReason[sizeof(seatHeatReason) - 1] = 0;
}

static bool seatHeatCfgValid(const SeatHeatCfg &c) {
  if (c.bus > 2) return false;
  if (c.canId == 0 || c.canId > 0x7FFu) return false;
  if (c.dlc < 1 || c.dlc > 8) return false;
  if (c.valueByte >= c.dlc) return false;
  if (c.valueMask == 0) return false;
  if (c.valueShift > 7) return false;
  if (c.valueMask > (uint8_t)(0xFFu >> c.valueShift)) return false;
  if ((uint8_t)((c.onValue | c.offValue) & ~c.valueMask)) return false;
  if (c.counterByte != 0xFF && (c.counterByte >= c.dlc)) return false;
  if (c.counterShift != 0 && c.counterShift != 4) return false;
  if (c.periodMs < 50 || c.periodMs > 5000) return false;
  if (c.maxOnSeconds > 7200) return false;
  return true;
}

static uint8_t seatHeatChecksum(uint16_t id, const uint8_t *d) {
  uint16_t s = (uint16_t)(id >> 8) + (uint16_t)(id & 0xFFu);
  for (uint8_t i = 0; i < 7u; ++i) s += d[i];
  return (uint8_t)s;
}

static void seatHeatLoad() {
  SeatHeatCfg c = SeatHeatCfg{};
  Preferences p;
  if (p.begin("features", true)) {
    if ((size_t)p.getBytesLength("seatheat") == sizeof(SeatHeatCfg))
      p.getBytes("seatheat", &c, sizeof(c));
    p.end();
  }
  if (!seatHeatCfgValid(c)) c = SeatHeatCfg{};
  portENTER_CRITICAL(&seatHeatMux);
  seatHeatCfg = c;
  seatHeatLoaded = true;
  portEXIT_CRITICAL(&seatHeatMux);
}

static bool seatHeatSave(const SeatHeatCfg &c) {
  if (!seatHeatCfgValid(c)) return false;
  Preferences p;
  bool ok = false;
  if (p.begin("features", false)) {
    ok = (size_t)p.putBytes("seatheat", &c, sizeof(c)) == sizeof(c);
    p.end();
  }
  if (ok) {
    portENTER_CRITICAL(&seatHeatMux);
    seatHeatCfg = c;
    if (!c.enabled) { seatHeatOn = false; seatHeatLevel = 0; seatHeatOffPending = true; seatHeatOffLeft = 3; }
    portEXIT_CRITICAL(&seatHeatMux);
  }
  return ok;
}

static void seatHeatSetOccupied(bool occ) {
  portENTER_CRITICAL(&seatHeatMux);
  seatHeatOccupied = occ;
  portEXIT_CRITICAL(&seatHeatMux);
}

// 开关入口：on=1 开（level 可给 1..3），on=0 关。
static bool seatHeatSet(bool on, uint8_t level) {
  portENTER_CRITICAL(&seatHeatMux);
  if (!seatHeatCfg.enabled) { portEXIT_CRITICAL(&seatHeatMux); return false; }
  if (on) {
    if (level > 3) level = 1;
    if (level == 0) level = seatHeatCfg.onValue & seatHeatCfg.valueMask;
    if (!seatHeatOn) seatHeatOnSinceMs = (uint32_t)millis();
    seatHeatOn = true;
    seatHeatLevel = level;
    seatHeatOffPending = false;
  } else {
    if (seatHeatOn) { seatHeatOffPending = true; seatHeatOffLeft = 3; }
    seatHeatOn = false;
    seatHeatLevel = 0;
  }
  portEXIT_CRITICAL(&seatHeatMux);
  return true;
}

static void seatHeatObserve(uint8_t bus, uint32_t id, uint8_t dlc, const uint8_t *data, uint32_t ms) {
  if (!data || dlc > 8u || id > 0x7FFu) return;
  portENTER_CRITICAL(&seatHeatMux);
  const SeatHeatCfg c = seatHeatCfg;
  portEXIT_CRITICAL(&seatHeatMux);
  if (c.canId && id == c.canId && c.valueByte < dlc) {
    seatHeatStatusVal = (uint8_t)((data[c.valueByte] >> c.valueShift) & c.valueMask);
    seatHeatStatusMs = ms;
  }
}

static void seatHeatService() {
  const uint32_t now = (uint32_t)millis();
  if (!seatHeatLoaded) seatHeatLoad();
  if (!canTxBarrierMutex || xSemaphoreTake(canTxBarrierMutex, 0) != pdTRUE) return;

  SeatHeatCfg c;
  bool occupied, on, offPending;
  uint8_t level, offLeft;
  uint32_t onSince;
  portENTER_CRITICAL(&seatHeatMux);
  c = seatHeatCfg; occupied = seatHeatOccupied; on = seatHeatOn;
  offPending = seatHeatOffPending; level = seatHeatLevel;
  offLeft = seatHeatOffLeft; onSince = seatHeatOnSinceMs;
  portEXIT_CRITICAL(&seatHeatMux);

  const bool transport = !canTxAdministrativeHold && !canUsbPassive() &&
                         p4CanAllRunning() && canTxBarrierState.epoch != 0u;

  if (on && c.maxOnSeconds && (uint32_t)(now - onSince) >= (uint32_t)c.maxOnSeconds * 1000u) {
    portENTER_CRITICAL(&seatHeatMux);
    seatHeatOn = false; seatHeatLevel = 0;
    seatHeatOffPending = true; seatHeatOffLeft = 2;
    portEXIT_CRITICAL(&seatHeatMux);
    on = false; offPending = true; offLeft = 2; level = 0;
    seatHeatSetReason("auto-off");
  }
  if (!c.enabled) { seatHeatSetReason("disabled"); xSemaphoreGive(canTxBarrierMutex); return; }
  if (!transport) { seatHeatSetReason("tx-unavailable"); xSemaphoreGive(canTxBarrierMutex); return; }
  if (on && !occupied) { seatHeatSetReason("no-occupant"); xSemaphoreGive(canTxBarrierMutex); return; }
  if (!on && (!offPending || offLeft == 0)) { seatHeatSetReason("idle"); xSemaphoreGive(canTxBarrierMutex); return; }
  if (now - seatHeatLastTxMs < c.periodMs) { xSemaphoreGive(canTxBarrierMutex); return; }

  CanFrame out = {};
  out.bus = c.bus;
  out.can_id = c.canId;
  out.can_dlc = c.dlc;
  for (uint8_t i = 0; i < 8u; ++i) out.data[i] = (i < c.dlc) ? c.base[i] : 0;
  const uint8_t value = on ? (uint8_t)(level ? level : c.onValue) : c.offValue;
  const uint8_t m = (uint8_t)(c.valueMask << c.valueShift);
  out.data[c.valueByte] = (uint8_t)((out.data[c.valueByte] & ~m) |
                                    (uint8_t)((value & c.valueMask) << c.valueShift));
  if (c.counterByte != 0xFF) {
    uint8_t cnt = (uint8_t)(((out.data[c.counterByte] >> c.counterShift) + 1u) & 0x0Fu);
    out.data[c.counterByte] = (uint8_t)((out.data[c.counterByte] & (uint8_t)~(0x0Fu << c.counterShift)) |
                                        (uint8_t)(cnt << c.counterShift));
  }
  if (c.checksum && c.dlc >= 8) out.data[7] = seatHeatChecksum(c.canId, out.data);

  const esp_err_t res = p4CanSendFrame(&out);
  portENTER_CRITICAL(&seatHeatMux);
  seatHeatLastTxMs = now;
  if (res == ESP_OK) {
    seatHeatTxOk++;
    if (!on) { if (seatHeatOffLeft) seatHeatOffLeft--; if (seatHeatOffLeft == 0) seatHeatOffPending = false; }
    seatHeatSetReason(on ? "heating" : "off-sent");
  } else {
    seatHeatTxFail++;
    seatHeatSetReason("tx-fail");
  }
  portEXIT_CRITICAL(&seatHeatMux);
  xSemaphoreGive(canTxBarrierMutex);
}

static void seatHeatTask(void *) {
  for (;;) { seatHeatService(); vTaskDelay(pdMS_TO_TICKS(10)); }
}
