#pragma once
// seat_heat HTTP 接口（挂到 web_api.h 的路由表）。
//   GET  /api/seatheat/stats
//   POST /api/seatheat/config   任意子集：enabled,bus,id,dlc,base(逗号十六进制),
//                               valueByte,valueMask,valueShift,offValue,onValue,
//                               periodMs,checksum,counterByte,counterShift,maxOnSeconds
//   POST /api/seatheat/set      on=0|1, level=1..3(可选)
//   POST /api/seatheat/occupied occ=0|1

static bool seatHeatArgU32(const char *name, uint32_t minv, uint32_t maxv, uint32_t &out) {
  if (!server.hasArg(name)) return false;
  String s = server.arg(name);
  s.trim();
  uint32_t v;
  if (s.startsWith("0x") || s.startsWith("0X")) v = (uint32_t)strtoul(s.c_str() + 2, nullptr, 16);
  else v = (uint32_t)strtoul(s.c_str(), nullptr, 10);
  if (v < minv || v > maxv) return false;
  out = v;
  return true;
}

static bool seatHeatParseBase(const String &s, uint8_t out[8], uint8_t &dlc) {
  uint8_t n = 0;
  int i = 0;
  while (i < (int)s.length() && n < 8) {
    while (i < (int)s.length() && (s[i] == ' ' || s[i] == ',')) i++;
    if (i >= (int)s.length()) break;
    char buf[3] = {0, 0, 0};
    buf[0] = s[i++];
    if (i < (int)s.length() && s[i] != ' ' && s[i] != ',') buf[1] = s[i++];
    out[n++] = (uint8_t)strtoul(buf, nullptr, 16);
  }
  dlc = n ? n : 8;
  return n > 0;
}

static void httpSeatHeatStats() {
  portENTER_CRITICAL(&seatHeatMux);
  SeatHeatCfg c = seatHeatCfg;
  const bool on = seatHeatOn, occ = seatHeatOccupied;
  const uint8_t level = seatHeatLevel;
  const uint32_t ok = seatHeatTxOk, fail = seatHeatTxFail, stMs = seatHeatStatusMs;
  const uint8_t stVal = seatHeatStatusVal;
  char reason[40];
  strncpy(reason, seatHeatReason, sizeof(reason));
  portEXIT_CRITICAL(&seatHeatMux);
  char idbuf[8];
  snprintf(idbuf, sizeof(idbuf), "0x%03X", c.canId);
  String json;
  JsonWriterArduino jw(json);
  jw.boolean("ok", true);
  jw.boolean("enabled", c.enabled);
  jw.u32("bus", c.bus);
  jw.string("id", idbuf);
  jw.u32("dlc", c.dlc);
  jw.u32("valueByte", c.valueByte);
  jw.u32("valueMask", c.valueMask);
  jw.u32("valueShift", c.valueShift);
  jw.u32("offValue", c.offValue);
  jw.u32("onValue", c.onValue);
  jw.u32("periodMs", c.periodMs);
  jw.boolean("checksum", c.checksum);
  jw.u32("counterByte", c.counterByte);
  jw.u32("counterShift", c.counterShift);
  jw.u32("maxOnSeconds", c.maxOnSeconds);
  jw.boolean("on", on);
  jw.boolean("occupied", occ);
  jw.u32("level", level);
  jw.u32("txOk", ok);
  jw.u32("txFail", fail);
  jw.string("reason", reason);
  const uint32_t now = (uint32_t)millis();
  jw.u32("statusAgeMs", stMs ? now - stMs : 0);
  jw.u32("statusVal", stVal);
  jw.finish();
  server.send(200, "application/json", json);
}

static void httpSeatHeatConfig() {
  portENTER_CRITICAL(&seatHeatMux);
  SeatHeatCfg c = seatHeatCfg;
  portEXIT_CRITICAL(&seatHeatMux);
  uint32_t v = 0;
  if (server.hasArg("enabled")) { bool b; if (!httpBoolArg("enabled", b)) { server.send(400, "application/json", "{\"error\":\"bad-enabled\"}"); return; } c.enabled = b; }
  if (seatHeatArgU32("bus", 0, 2, v)) c.bus = (uint8_t)v;
  if (seatHeatArgU32("id", 1, 0x7FF, v)) c.canId = (uint16_t)v;
  if (seatHeatArgU32("dlc", 1, 8, v)) c.dlc = (uint8_t)v;
  if (server.hasArg("base")) { uint8_t b[8] = {}; uint8_t d = 8; if (seatHeatParseBase(server.arg("base"), b, d)) { memcpy(c.base, b, 8); if (!server.hasArg("dlc")) c.dlc = d; } }
  if (seatHeatArgU32("valueByte", 0, 7, v)) c.valueByte = (uint8_t)v;
  if (seatHeatArgU32("valueMask", 1, 0xFF, v)) c.valueMask = (uint8_t)v;
  if (seatHeatArgU32("valueShift", 0, 7, v)) c.valueShift = (uint8_t)v;
  if (seatHeatArgU32("offValue", 0, 0xFF, v)) c.offValue = (uint8_t)v;
  if (seatHeatArgU32("onValue", 0, 0xFF, v)) c.onValue = (uint8_t)v;
  if (seatHeatArgU32("periodMs", 50, 5000, v)) c.periodMs = (uint16_t)v;
  if (server.hasArg("checksum")) { bool b; if (!httpBoolArg("checksum", b)) { server.send(400, "application/json", "{\"error\":\"bad-checksum\"}"); return; } c.checksum = b; }
  if (seatHeatArgU32("counterByte", 0, 0xFF, v)) c.counterByte = (uint8_t)v;
  if (server.hasArg("counterByteOff")) c.counterByte = 0xFF;
  if (seatHeatArgU32("counterShift", 0, 4, v) && (v == 0 || v == 4)) c.counterShift = (uint8_t)v;
  if (seatHeatArgU32("maxOnSeconds", 0, 7200, v)) c.maxOnSeconds = (uint16_t)v;
  if (!seatHeatCfgValid(c)) { server.send(400, "application/json", "{\"error\":\"invalid-config\"}"); return; }
  if (!seatHeatSave(c)) { server.send(503, "application/json", "{\"error\":\"save-failed\"}"); return; }
  httpSeatHeatStats();
}

static void httpSeatHeatSet() {
  bool on = false;
  if (server.hasArg("on") && !httpBoolArg("on", on)) { server.send(400, "application/json", "{\"error\":\"bad-on\"}"); return; }
  else if (!server.hasArg("on") && server.hasArg("level")) { on = true; }
  uint8_t level = 0;
  uint32_t v = 0;
  if (seatHeatArgU32("level", 1, 3, v)) level = (uint8_t)v;
  if (!seatHeatSet(on, level)) { server.send(409, "application/json", "{\"error\":\"not-enabled\"}"); return; }
  httpSeatHeatStats();
}

static void httpSeatHeatOccupied() {
  bool occ;
  if (!httpBoolArg("occ", occ)) { server.send(400, "application/json", "{\"error\":\"bad-occ\"}"); return; }
  seatHeatSetOccupied(occ);
  httpSeatHeatStats();
}
