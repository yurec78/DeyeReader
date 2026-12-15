#include <Arduino.h>
#include <SPI.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <mcp2515.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <time.h>
#include "secrets.h"

// MCP2515 на SPI:
//   MCP1 CS10 → InterCAN IN/OUT RJ45 1/2 @250k
//   MCP2 CS9  → NPB-1200 CN71 CANH11 / CANL12 @250k (окрема шина)
//   CS8 тримаємо HIGH
// WiFi + MQTT → Ubuntu Mosquitto (deye/battery/status)

#define ENABLE_CELL_WAKE 1
#define ENABLE_MCP_CHG 1
#define ENABLE_MQTT 1
#define PIN_SCK 12
#define PIN_MISO 13
#define PIN_MOSI 11
#define PIN_CS_INTER 10
#define PIN_CS_CHG 9
#define PIN_CS_UNUSED8 8
#define MQTT_PUBLISH_MS 2500
#define MQTT_CMD_TOPIC "deye/charger/cmd"
#define MQTT_SETTINGS_TOPIC "deye/charger/settings"
#define NPB_POLL_MS 500
#define NPB_ADDR_DEFAULT 0x03
#define NPB_CMD_VOUT 0x0060
#define NPB_CMD_IOUT 0x0061
#define NPB_CMD_TEMP 0x0062
#define NPB_CMD_VIN 0x0050
#define NPB_CMD_FAULT 0x0040
#define NPB_CMD_OP 0x0000
#define NPB_CMD_MODEL 0x0082
#define NPB_CMD_MODEL_B6 0x0083
#define NPB_CMD_CHGSTAT 0x00B8
#define NPB_CMD_SYSSTAT 0x00C1
#define NPB_CMD_CC 0x00B0
#define NPB_CMD_CV 0x00B1
#define NPB_CMD_FV 0x00B2
#define NPB_CMD_TC 0x00B3
#define NPB_CMD_CFG 0x00B4
#define NPB_CURVE_CC 18.00f
#define NPB_CURVE_CV 56.00f
#define NPB_CURVE_FV 54.40f
#define NPB_CURVE_TC 1.80f
// CUVE=1 charger, CUVS=00 custom, TCS=00 (без temp-comp — краще для LFP)
#define NPB_CURVE_CFG 0x0080u

MCP2515 mcp2515(PIN_CS_INTER);
#if ENABLE_MCP_CHG
MCP2515 mcpChg(PIN_CS_CHG);
#endif
struct can_frame canMsg;

struct Pack {
  bool present = false;
  float voltage = NAN, current = NAN, soc = NAN, soh = NAN;
  float cellMax = NAN, cellMin = NAN, tempMax = NAN, tempMin = NAN;
  float mosTemp = NAN, heatTemp = NAN;
  int maxChargeA = 0, maxDischargeA = 0;
  uint16_t cycles = 0;
  uint8_t mode = 0xFF, fault = 0xFF;
  uint8_t mosFlags = 0;
  uint16_t balBits = 0;
  float cells[16];
  uint16_t cellMask = 0;
  uint32_t cellGroupMs[4] = {};
  float cellHigh = NAN, cellLow = NAN;
  int cellHighIdx = -1, cellLowIdx = -1;
  float chargedKwh = NAN, dischargedKwh = NAN;
  uint16_t cntChgOvp = 0, cntDsgUvp = 0, cntShort = 0, cntMosOt = 0;
  uint16_t cntChgOc = 0, cntDsgOc = 0, cntChgOt = 0, cntDsgOt = 0;
  bool hasEnergy = false, hasCntA = false, hasCntB = false;
  char fw[16] = {0};
  char sn[16] = {0};
  char hw[16] = {0};
  uint32_t lastRxMs = 0;
};

Pack packs[2];
uint32_t rxInter = 0, rxChg = 0, lastPrint = 0, lastWake = 0, lastMqtt = 0;

#if ENABLE_MCP_CHG
struct Chg {
  bool present = false;
  uint8_t addr = NPB_ADDR_DEFAULT;
  float vin = NAN, vout = NAN, iout = NAN, temp = NAN;
  float cc = NAN, cv = NAN, fv = NAN, tc = NAN;
  uint16_t fault = 0, chgStatus = 0, sysStatus = 0, curveCfg = 0;
  uint8_t operation = 0xFF;
  uint32_t lastRxMs = 0;
  char model[13] = {};
};
Chg chg;
static uint32_t lastChgPoll = 0;
static uint32_t lastChgTxLog = 0;
static int8_t chgCmd = 0;  // 1 ON, -1 OFF, 2 curve, 0 idle
static float chgPendCc = NPB_CURVE_CC, chgPendCv = NPB_CURVE_CV;
static float chgPendFv = NPB_CURVE_FV, chgPendTc = NPB_CURVE_TC;

struct ChgGuardCfg {
  bool socStop = false;
  float socLimit = 92.0f;
  bool bmsGuard = false;
  float cellMaxV = 3.55f;
};
static ChgGuardCfg chgGuard;
static Preferences chgPrefs;
static float chgSessionKwh = 0, chgDayKwh = 0;
static uint32_t chgEnergyMs = 0;
static int chgEnergyYday = -1;
static bool chgWasOn = false;
static uint32_t lastGuardMs = 0;

static bool packHasOwnStd(const Pack &p);

static void queueChgOp(bool on) {
  if (on) chgSessionKwh = 0;
  chgCmd = on ? 1 : -1;
}
static void queueChgCurve(float cc, float cv, float fv, float tc) {
  chgPendCc = cc;
  chgPendCv = cv;
  chgPendFv = fv;
  chgPendTc = tc;
  chgCmd = 2;
}
static void queueChgCurveLfp() {
  queueChgCurve(NPB_CURVE_CC, NPB_CURVE_CV, NPB_CURVE_FV, NPB_CURVE_TC);
}

static void chgGuardSave() {
  chgPrefs.begin("chg", false);
  chgPrefs.putBool("soc_stop", chgGuard.socStop);
  chgPrefs.putFloat("soc_lim", chgGuard.socLimit);
  chgPrefs.putBool("bms_guard", chgGuard.bmsGuard);
  chgPrefs.putFloat("cell_max", chgGuard.cellMaxV);
  chgPrefs.end();
}

static void chgGuardLoad() {
  chgPrefs.begin("chg", true);
  chgGuard.socStop = chgPrefs.getBool("soc_stop", false);
  chgGuard.socLimit = chgPrefs.getFloat("soc_lim", 92.0f);
  chgGuard.bmsGuard = chgPrefs.getBool("bms_guard", false);
  chgGuard.cellMaxV = chgPrefs.getFloat("cell_max", 3.55f);
  chgPrefs.end();
  if (chgGuard.socLimit < 50.0f) chgGuard.socLimit = 50.0f;
  if (chgGuard.socLimit > 100.0f) chgGuard.socLimit = 100.0f;
  if (chgGuard.cellMaxV < 3.40f) chgGuard.cellMaxV = 3.40f;
  if (chgGuard.cellMaxV > 3.65f) chgGuard.cellMaxV = 3.65f;
}

static bool chgGuardApplyJson(const char *json) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) return false;
  if (doc["soc_stop"].is<bool>()) chgGuard.socStop = doc["soc_stop"].as<bool>();
  // JSON number = int/float/double — as<float>(), без is<float>() (інакше ліміт лишається 92)
  if (!doc["soc_limit"].isNull()) {
    float v = doc["soc_limit"].as<float>();
    if (v >= 50.0f && v <= 100.0f) chgGuard.socLimit = v;
  }
  if (doc["bms_guard"].is<bool>()) chgGuard.bmsGuard = doc["bms_guard"].as<bool>();
  if (!doc["cell_max"].isNull()) {
    float v = doc["cell_max"].as<float>();
    if (v >= 3.40f && v <= 3.65f) chgGuard.cellMaxV = v;
  }
  chgGuardSave();
  Serial.printf("CHG settings: soc_stop=%d@%.0f bms_guard=%d cell_max=%.3f\n",
                (int)chgGuard.socStop, chgGuard.socLimit, (int)chgGuard.bmsGuard,
                chgGuard.cellMaxV);
  return true;
}

static float masterSoc() {
  for (int i = 0; i < 2; i++) {
    if (packs[i].present && !isnan(packs[i].soc) && packHasOwnStd(packs[i]))
      return packs[i].soc;
  }
  for (int i = 0; i < 2; i++) {
    if (packs[i].present && !isnan(packs[i].soc)) return packs[i].soc;
  }
  return NAN;
}

static void updateChgEnergy() {
  const uint32_t now = millis();
  const bool on = chg.present && chg.operation == 0x01 && !(chg.fault & 0x0040);
  if (on && !chgWasOn) chgSessionKwh = 0;
  if (chgEnergyMs && on && !isnan(chg.vout) && !isnan(chg.iout) && chg.iout > 0.05f) {
    float dt_h = (now - chgEnergyMs) / 3600000.0f;
    float dkwh = chg.vout * chg.iout * dt_h / 1000.0f;
    chgSessionKwh += dkwh;
    chgDayKwh += dkwh;
  }
  chgEnergyMs = now;
  chgWasOn = on;

  time_t t = time(nullptr);
  if (t > 1700000000) {
    struct tm ti = {};
    localtime_r(&t, &ti);
    if (chgEnergyYday >= 0 && chgEnergyYday != ti.tm_yday) chgDayKwh = 0;
    chgEnergyYday = ti.tm_yday;
  }
}

static void runChgGuards() {
  if (!chg.present) return;
  if (millis() - lastGuardMs < 1000) return;
  lastGuardMs = millis();
  if (chg.operation != 0x01) return;

  if (chgGuard.socStop) {
    float soc = masterSoc();
    if (!isnan(soc) && soc >= chgGuard.socLimit) {
      Serial.printf("GUARD SOC %.1f%% >= %.0f%% → OFF\n", soc, chgGuard.socLimit);
      queueChgOp(false);
      return;
    }
  }

  if (!chgGuard.bmsGuard) return;

  for (int i = 0; i < 2; i++) {
    if (!packs[i].present) continue;
    if (packs[i].fault == 2) {
      Serial.printf("GUARD pack%d serious fault → OFF\n", i + 1);
      queueChgOp(false);
      return;
    }
    float cmax = !isnan(packs[i].cellMax) ? packs[i].cellMax : packs[i].cellHigh;
    if (!isnan(cmax) && cmax >= chgGuard.cellMaxV) {
      Serial.printf("GUARD pack%d cell_max %.3f >= %.3f → OFF\n", i + 1, cmax,
                    chgGuard.cellMaxV);
      queueChgOp(false);
      return;
    }
  }

  // NPB protection bits (без самого OP_OFF — він уже вимкнений)
  const uint16_t bad = (uint16_t)(chg.fault & 0x00BEu);  // OTP OVP OLP SHORT AC_FAIL HI_TEMP
  if (bad) {
    Serial.printf("GUARD NPB fault 0x%04X → OFF\n", (unsigned)chg.fault);
    queueChgOp(false);
    return;
  }
  if (chg.fault & 0x0040) {
    Serial.println("GUARD NPB OP_OFF → sync OFF");
    queueChgOp(false);
  }
}

static bool parseCurveArgs(const char *s, float *cc, float *cv, float *fv, float *tc) {
  float a = 0, b = 0, c = 0, d = 0;
  if (sscanf(s, "curve %f %f %f %f", &a, &b, &c, &d) != 4) return false;
  if (a < 1.0f || a > 18.0f) return false;
  if (b < 42.0f || b > 58.0f) return false;
  if (c < 42.0f || c > 58.0f) return false;
  if (d < 0.5f || d > 5.0f) return false;
  if (c > b) return false;
  *cc = a;
  *cv = b;
  *fv = c;
  *tc = d;
  return true;
}

static const char *chgModeStr();
static bool parseOnOff(const char *s, bool *on) {
  if (!s || !s[0] || !on) return false;
  if (!strcmp(s, "on") || !strcmp(s, "1") || !strcmp(s, "true")) {
    *on = true;
    return true;
  }
  if (!strcmp(s, "off") || !strcmp(s, "0") || !strcmp(s, "false")) {
    *on = false;
    return true;
  }
  return false;
}
#endif
// Біти 0/1/2 = бачили std …x0 / …x1 / …x2; біти 1/2 = ext-суфікс pack
uint8_t seenStdAddrMask = 0;
uint8_t seenExtSuffixMask = 0;
// Біти 0..3 = бачили cell-групи 0400/0401/0402/0403 (будь-який pack)
uint8_t seenCellGroupMask = 0;
uint8_t lastBareG1[8] = {0}, lastBareG3[8] = {0};
uint8_t lastBareG1Dlc = 0, lastBareG3Dlc = 0;
uint32_t lastBareG1Id = 0, lastBareG3Id = 0;
bool haveBareG1 = false, haveBareG3 = false;

#define EXT_ID_SLOTS 32
uint32_t extIdList[EXT_ID_SLOTS];
uint16_t extIdCnt[EXT_ID_SLOTS];
uint8_t extIdUsed = 0;

static void noteExtId(uint32_t id) {
  for (uint8_t i = 0; i < extIdUsed; i++) {
    if (extIdList[i] == id) {
      if (extIdCnt[i] < 60000) extIdCnt[i]++;
      return;
    }
  }
  if (extIdUsed < EXT_ID_SLOTS) {
    extIdList[extIdUsed] = id;
    extIdCnt[extIdUsed] = 1;
    extIdUsed++;
  }
}

static uint16_t le_u16(const uint8_t *d) { return (uint16_t)(d[0] | (d[1] << 8)); }
static int16_t le_i16(const uint8_t *d) { return (int16_t)(d[0] | (d[1] << 8)); }
static uint16_t be_u16(const uint8_t *d) { return (uint16_t)((d[0] << 8) | d[1]); }
static uint32_t le_u32(const uint8_t *d) {
  return (uint32_t)d[0] | ((uint32_t)d[1] << 8) | ((uint32_t)d[2] << 16) | ((uint32_t)d[3] << 24);
}
static float le_signed_div10(const uint8_t *d) { return le_i16(d) / 10.0f; }

static void asciiField(char *dst, size_t n, const uint8_t *data, int len) {
  memset(dst, 0, n);
  int j = 0;
  for (int i = 0; i < len && j < (int)n - 1; i++) {
    char c = (char)data[i];
    if (c < 32 || c >= 127) break;
    dst[j++] = c;
  }
}

static bool tempValid(float t) { return !isnan(t) && t > -35.0f && t < 120.0f; }

static uint32_t stdBaseId(uint32_t id) {
  unsigned addr = (unsigned)(id & 0x3u);
  if (addr == 1 || addr == 2) return id - addr;
  return id & ~0x1u;
}

// InterCAN std: молодші біти = адреса pack.
// Pro-B без DIP: один pack часто 0x151; два — 0x151+0x152 або 0x150+0x151.
// Важливо: схему 0/1 vs 1/2 вчимо ЛИШЕ з 0x150 (U/SOC). Кадр 0x110 має
// addr=0 і раніше перемикав схему → увесь master 0x151 падав у Pack2, Pack1 зникав.
static int packIndexFromStdId(uint32_t id) {
  unsigned addr = (unsigned)(id & 0x3u);
  uint32_t base = stdBaseId(id);
  if (base == 0x150u)
    seenStdAddrMask |= (uint8_t)(1u << addr);
  if (seenStdAddrMask & 0x4u) {  // є …x2 → схема 1/2
    if (addr == 1) return 0;
    if (addr == 2) return 1;
    if (addr == 0) return 0;
    return -1;
  }
  if (seenStdAddrMask & 0x1u) {  // є …x0 → схема 0/1 (як у Psynosaur)
    if (addr <= 1) return (int)addr;
    return -1;
  }
  // лише …x1 (типовий одиночний / master Pro-B)
  if (addr == 1) return 0;
  if (addr == 2) return 1;
  if (addr == 0) return 0;
  return -1;
}

static const char *modeStr(uint8_t m) {
  if (m == 0) return "idle";
  if (m == 1) return "charging";
  if (m == 2) return "discharging";
  return "?";
}
static const char *faultStr(uint8_t f) {
  if (f == 0) return "no fault";
  if (f == 1) return "minor";
  if (f == 2) return "serious";
  return "?";
}

#if ENABLE_MQTT
WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);

#if ENABLE_MCP_CHG
static void mqttCallback(char *topic, byte *payload, unsigned int len) {
  if (!topic) return;

  if (!strcmp(topic, MQTT_SETTINGS_TOPIC)) {
    char s[256];
    unsigned n = len < 255 ? len : 255;
    memcpy(s, payload, n);
    s[n] = 0;
    if (!chgGuardApplyJson(s)) Serial.println("MQTT settings: bad JSON");
    return;
  }

  if (strcmp(topic, MQTT_CMD_TOPIC) != 0) return;
  char s[96];
  unsigned j = 0;
  unsigned n = len < 95 ? len : 95;
  for (unsigned i = 0; i < n; i++) {
    char c = (char)payload[i];
    if (c == '\r' || c == '\n' || c == '\t') continue;
    s[j++] = (char)tolower((unsigned char)c);
  }
  s[j] = 0;
  while (j && s[j - 1] == ' ') s[--j] = 0;
  char *p = s;
  while (*p == ' ') p++;

  bool on = false;
  float cc, cv, fv, tc;
  if (p[0] == '{') {
    if (!chgGuardApplyJson(p)) Serial.println("MQTT cmd settings: bad JSON");
  } else if (!strcmp(p, "curve") || !strcmp(p, "curve lfp")) {
    queueChgCurveLfp();
    Serial.printf("MQTT cmd → NPB curve LFP\n");
  } else if (parseCurveArgs(p, &cc, &cv, &fv, &tc)) {
    queueChgCurve(cc, cv, fv, tc);
    Serial.printf("MQTT cmd → NPB curve %.2f/%.2f/%.2f/%.2f\n", cc, cv, fv, tc);
  } else if (parseOnOff(p, &on)) {
    queueChgOp(on);
    Serial.printf("MQTT cmd → NPB %s\n", on ? "ON" : "OFF");
  } else {
    Serial.printf("MQTT cmd unknown '%s'\n", p);
  }
}
#endif

static void cellStats(const Pack &p, float &sum, float &mn, float &mx, int &n) {
  sum = 0;
  mn = NAN;
  mx = NAN;
  n = 0;
  for (int i = 0; i < 16; i++) {
    if (!(p.cellMask & (1u << i)) || isnan(p.cells[i])) continue;
    float v = p.cells[i];
    sum += v;
    if (isnan(mn) || v < mn) mn = v;
    if (isnan(mx) || v > mx) mx = v;
    n++;
  }
}

static void fillPackJson(JsonObject o, const Pack &p) {
  o["present"] = p.present;
  if (!p.present) return;
  float cellSum = 0, cellMn = NAN, cellMx = NAN;
  int cellN = 0;
  cellStats(p, cellSum, cellMn, cellMx, cellN);
  if (p.fw[0]) o["fw"] = p.fw;
  if (p.sn[0]) o["sn"] = p.sn;
  if (p.hw[0]) o["hw"] = p.hw;
  if (!isnan(p.voltage)) o["voltage"] = roundf(p.voltage * 10.0f) / 10.0f;
  else if (cellN > 0) o["voltage"] = roundf(cellSum * 10.0f) / 10.0f;
  else o["voltage"] = nullptr;
  o["voltage_est"] = isnan(p.voltage) && cellN > 0;
  if (!isnan(p.current)) o["current"] = roundf(p.current * 10.0f) / 10.0f;
  else o["current"] = nullptr;
  if (!isnan(p.soc)) o["soc"] = roundf(p.soc * 10.0f) / 10.0f;
  else o["soc"] = nullptr;
  if (!isnan(p.soh)) o["soh"] = roundf(p.soh * 10.0f) / 10.0f;
  else o["soh"] = nullptr;
  o["mode"] = (p.mode == 0xFF) ? nullptr : modeStr(p.mode);
  o["fault"] = (p.fault == 0xFF) ? nullptr : faultStr(p.fault);
  if (!isnan(p.tempMax)) o["temp_max"] = roundf(p.tempMax * 10.0f) / 10.0f;
  if (!isnan(p.tempMin)) o["temp_min"] = roundf(p.tempMin * 10.0f) / 10.0f;
  if (!isnan(p.mosTemp)) o["mos_temp"] = roundf(p.mosTemp * 10.0f) / 10.0f;
  float cMax = !isnan(p.cellMax) ? p.cellMax : (!isnan(p.cellHigh) ? p.cellHigh : cellMx);
  float cMin = !isnan(p.cellMin) ? p.cellMin : (!isnan(p.cellLow) ? p.cellLow : cellMn);
  if (!isnan(cMax)) o["cell_max"] = roundf(cMax * 1000.0f) / 1000.0f;
  if (!isnan(cMin)) o["cell_min"] = roundf(cMin * 1000.0f) / 1000.0f;
  o["cycles"] = p.cycles;
  o["mos_flags"] = p.mosFlags;
  o["i_lim_chg"] = p.maxChargeA;
  o["i_lim_dsg"] = p.maxDischargeA;
  o["bal_bits"] = p.balBits;
  {
    JsonObject m = o["mos"].to<JsonObject>();
    m["chg"] = !!(p.mosFlags & 0x10);
    m["dis"] = !!(p.mosFlags & 0x20);
    m["pre"] = !!(p.mosFlags & 0x40);
    m["heat"] = !!(p.mosFlags & 0x80);
    m["par"] = !!(p.mosFlags & 0x01);
  }
  if (!isnan(p.cellHigh)) {
    o["cell_hi"] = roundf(p.cellHigh * 1000.0f) / 1000.0f;
    o["cell_hi_idx"] = p.cellHighIdx;
  }
  if (!isnan(p.cellLow)) {
    o["cell_lo"] = roundf(p.cellLow * 1000.0f) / 1000.0f;
    o["cell_lo_idx"] = p.cellLowIdx;
  }
  if (p.hasEnergy) {
    o["energy_chg_kwh"] = roundf(p.chargedKwh * 1000.0f) / 1000.0f;
    o["energy_dsg_kwh"] = roundf(p.dischargedKwh * 1000.0f) / 1000.0f;
  }
  if (tempValid(p.heatTemp))
    o["heat_temp"] = roundf(p.heatTemp * 10.0f) / 10.0f;
  JsonArray cells = o["cells"].to<JsonArray>();
  for (int i = 0; i < 16; i++) {
    if (p.cellMask & (1u << i))
      cells.add(roundf(p.cells[i] * 1000.0f) / 1000.0f);
    else
      cells.add(nullptr);
  }
}

static bool wifiReady() { return WiFi.status() == WL_CONNECTED; }
static uint32_t lastWifiAttempt = 0, lastMqttAttempt = 0;

static void ensureWifi() {
  if (wifiReady()) return;
  if (!WIFI_PASSWORD[0]) {
    static bool warned;
    if (!warned) {
      Serial.println("WiFi: задайте WIFI_PASSWORD у include/secrets.h");
      warned = true;
    }
    return;
  }
  if (lastWifiAttempt && millis() - lastWifiAttempt < 20000) return;
  lastWifiAttempt = millis();
  Serial.printf("WiFi: connecting to %s...\n", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  uint32_t t0 = millis();
  while (!wifiReady() && millis() - t0 < 12000) {
    delay(200);
    Serial.print('.');
  }
  Serial.println();
  if (wifiReady()) Serial.printf("WiFi OK %s\n", WiFi.localIP().toString().c_str());
  else Serial.println("WiFi FAIL");
}

static void ensureMqtt() {
  if (!wifiReady()) return;
  if (mqtt.connected()) return;
  if (lastMqttAttempt && millis() - lastMqttAttempt < 5000) return;
  lastMqttAttempt = millis();
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setBufferSize(3072);
#if ENABLE_MCP_CHG
  mqtt.setCallback(mqttCallback);
#endif
  Serial.printf("MQTT: connect %s:%d...\n", MQTT_HOST, MQTT_PORT);
  bool ok = MQTT_USER[0]
                ? mqtt.connect("deye-reader", MQTT_USER, MQTT_PASS)
                : mqtt.connect("deye-reader");
  if (ok) {
    Serial.println("MQTT OK");
#if ENABLE_MCP_CHG
    mqtt.subscribe(MQTT_CMD_TOPIC);
    mqtt.subscribe(MQTT_SETTINGS_TOPIC);
    Serial.printf("MQTT sub %s + %s\n", MQTT_CMD_TOPIC, MQTT_SETTINGS_TOPIC);
#endif
  } else {
    Serial.printf("MQTT FAIL state=%d\n", mqtt.state());
  }
}

static bool packHasOwnStd(const Pack &p) {
  return !isnan(p.soc) || !isnan(p.voltage) || p.sn[0] || p.mode != 0xFF;
}

// Лише master шле std (0x151…); slave — cells (ext …02).
// Вирівнюємо вигляд: свої cells/U з комірок; спільні поля з master.
static bool packNeedsMirror(int idx) {
  return packs[idx].present && !packHasOwnStd(packs[idx]) && packs[idx].cellMask != 0;
}

static Pack packViewForJson(int idx) {
  Pack p = packs[idx];
  if (!p.present) return p;

  float cellSum = 0, cellMn = NAN, cellMx = NAN;
  int cellN = 0;
  cellStats(p, cellSum, cellMn, cellMx, cellN);
  // Якщо BMS віддав лише частину комірок (часто 8/16) — оцінка U∝16/n
  if (isnan(p.voltage) && cellN > 0)
    p.voltage = (cellN < 16) ? (cellSum * (16.0f / (float)cellN)) : cellSum;
  if (isnan(p.cellMax) && !isnan(cellMx)) p.cellMax = cellMx;
  if (isnan(p.cellMin) && !isnan(cellMn)) p.cellMin = cellMn;
  if (isnan(p.cellHigh) && !isnan(cellMx)) {
    p.cellHigh = cellMx;
    p.cellLow = cellMn;
    p.cellHighIdx = -1;
    p.cellLowIdx = -1;
    for (int i = 0; i < 16; i++) {
      if (!(p.cellMask & (1u << i))) continue;
      if (!isnan(cellMx) && p.cells[i] == cellMx && p.cellHighIdx < 0) p.cellHighIdx = i + 1;
      if (!isnan(cellMn) && p.cells[i] == cellMn && p.cellLowIdx < 0) p.cellLowIdx = i + 1;
    }
  }

  if (!packNeedsMirror(idx)) return p;
  int master = -1;
  for (int i = 0; i < 2; i++) {
    if (i != idx && packs[i].present && packHasOwnStd(packs[i])) {
      master = i;
      break;
    }
  }
  if (master < 0) return p;
  const Pack &m = packs[master];
  if (isnan(p.soc)) p.soc = m.soc;
  if (isnan(p.soh)) p.soh = m.soh;
  if (p.mode == 0xFF) p.mode = m.mode;
  if (p.fault == 0xFF) p.fault = m.fault;
  if (p.cycles == 0 && m.cycles) p.cycles = m.cycles;
  if (p.maxChargeA == 0) p.maxChargeA = m.maxChargeA;
  if (p.maxDischargeA == 0) p.maxDischargeA = m.maxDischargeA;
  // Струм НЕ дзеркалимо: у паралелі кожен pack має свій шунт;
  // slave без 0x150 не знає свій I — краще null, ніж чужий 13 А при NPB 18 А.

  if (isnan(p.tempMax)) p.tempMax = m.tempMax;
  if (isnan(p.tempMin)) p.tempMin = m.tempMin;
  if (isnan(p.mosTemp)) p.mosTemp = m.mosTemp;
  if (!tempValid(p.heatTemp) && tempValid(m.heatTemp)) p.heatTemp = m.heatTemp;
  if (p.mosFlags == 0) p.mosFlags = m.mosFlags;
  if (!p.hasEnergy && m.hasEnergy) {
    p.chargedKwh = m.chargedKwh;
    p.dischargedKwh = m.dischargedKwh;
    p.hasEnergy = true;
  }
  // Ідентифікатори master не копіюємо — у slave свої, якщо з’являться
  return p;
}

static void publishStatus() {
  if (!mqtt.connected()) return;
  JsonDocument doc;
  doc["ts"] = (uint32_t)(millis() / 1000);
  doc["rx_inter"] = rxInter;
#if ENABLE_MCP_CHG
  doc["rx_chg"] = rxChg;
  if (chg.present) {
    JsonObject c = doc["charger"].to<JsonObject>();
    c["addr"] = chg.addr;
    if (chg.model[0]) c["model"] = chg.model;
    if (!isnan(chg.vout)) c["vout"] = chg.vout;
    if (!isnan(chg.iout)) c["iout"] = chg.iout;
    if (!isnan(chg.vin)) c["vin"] = chg.vin;
    if (!isnan(chg.temp)) c["temp"] = chg.temp;
    c["fault"] = chg.fault;
    c["status"] = chg.chgStatus;
    c["operation"] = chg.operation;
    c["on"] = (chg.operation == 0x01) && !(chg.fault & 0x0040);
    c["output_off"] = !!(chg.fault & 0x0040);
    c["no_battery"] = !!(chg.chgStatus & 0x0800);
    c["full"] = !!(chg.chgStatus & 0x0001);
    c["cc"] = !!(chg.chgStatus & 0x0002);
    c["cv"] = !!(chg.chgStatus & 0x0004);
    c["fv"] = !!(chg.chgStatus & 0x0008);
    c["mode"] = chgModeStr();
    if (!isnan(chg.cc)) c["curve_cc"] = roundf(chg.cc * 100.0f) / 100.0f;
    if (!isnan(chg.cv)) c["curve_cv"] = roundf(chg.cv * 100.0f) / 100.0f;
    if (!isnan(chg.fv)) c["curve_fv"] = roundf(chg.fv * 100.0f) / 100.0f;
    if (!isnan(chg.tc)) c["curve_tc"] = roundf(chg.tc * 100.0f) / 100.0f;
    c["curve_cfg"] = chg.curveCfg;
    c["session_kwh"] = roundf(chgSessionKwh * 1000.0f) / 1000.0f;
    c["day_kwh"] = roundf(chgDayKwh * 1000.0f) / 1000.0f;
    {
      JsonObject g = c["guards"].to<JsonObject>();
      g["soc_stop"] = chgGuard.socStop;
      g["soc_limit"] = chgGuard.socLimit;
      g["bms_guard"] = chgGuard.bmsGuard;
      g["cell_max"] = chgGuard.cellMaxV;
    }
  } else {
    doc["charger"] = nullptr;
  }
#endif
  JsonArray arr = doc["packs"].to<JsonArray>();
  for (int i = 0; i < 2; i++) {
    bool mirrored = packNeedsMirror(i);
    Pack view = packViewForJson(i);
    JsonObject o = arr.add<JsonObject>();
    fillPackJson(o, view);
    if (mirrored) o["fields_mirrored"] = true;
  }
  static char buf[2800];
  size_t n = serializeJson(doc, buf, sizeof(buf));
  if (n == 0 || n >= sizeof(buf)) {
    Serial.println("MQTT: JSON too large");
    return;
  }
  if (mqtt.publish(MQTT_TOPIC, buf, true))
    Serial.printf("MQTT pub %u B → %s\n", (unsigned)n, MQTT_TOPIC);
  else
    Serial.println("MQTT pub FAIL");
}
#endif

static bool cellVoltOk(float v) { return v >= 2.0f && v <= 4.5f; }

static bool decodeCellGroup(const uint8_t *data, float out[4]) {
  const float divs[] = {1000.0f, 10000.0f, 100.0f, 1.0f};
  for (unsigned d = 0; d < sizeof(divs) / sizeof(divs[0]); d++) {
    bool beOk = true, leOk = true;
    float beV[4], leV[4];
    for (int i = 0; i < 4; i++) {
      beV[i] = be_u16(&data[i * 2]) / divs[d];
      leV[i] = le_u16(&data[i * 2]) / divs[d];
      if (!cellVoltOk(beV[i])) beOk = false;
      if (!cellVoltOk(leV[i])) leOk = false;
    }
    if (beOk) { memcpy(out, beV, sizeof(beV)); return true; }
    if (leOk) { memcpy(out, leV, sizeof(leV)); return true; }
  }
  return false;
}

void setCellsBe(Pack &p, int start, const uint8_t *data) {
  float vals[4];
  if (!decodeCellGroup(data, vals)) return;  // сміття / не cells
  for (int i = 0; i < 4; i++) {
    int idx = start + i;
    if (idx < 0 || idx >= 16) continue;
    p.cells[idx] = vals[i];
    p.cellMask |= (1u << idx);
  }
}

static void touchPack(int pi) {
  if (pi < 0 || pi > 1) return;
  packs[pi].present = true;
  packs[pi].lastRxMs = millis();
}

void parseInterStd(uint32_t id, const uint8_t *x, uint8_t dlc) {
  if (dlc < 8) return;
  int pi = packIndexFromStdId(id);
  if (pi < 0 || pi > 1) return;
  Pack &p = packs[pi];
  touchPack(pi);
  uint32_t base = stdBaseId(id);
  switch (base) {
    case 0x110: p.mosFlags = x[7]; break;
    case 0x150:
      p.voltage = le_u16(&x[0]) / 10.0f;
      // Deye InterCAN raw: «−» = заряд у банку, «+» = розряд.
      // Для UI/MQTT інвертуємо: «+» = заряд, «−» = розряд.
      p.current = -le_signed_div10(&x[2]);
      p.soc = le_u16(&x[4]) / 10.0f;
      p.soh = le_u16(&x[6]) / 10.0f;
      break;
    case 0x200:
      p.cellMax = le_u16(&x[0]) / 1000.0f;
      p.cellMin = le_u16(&x[2]) / 1000.0f;
      p.tempMax = le_i16(&x[4]) / 10.0f;
      p.tempMin = le_i16(&x[6]) / 10.0f;
      break;
    case 0x250:
      p.mosTemp = le_signed_div10(&x[0]);
      p.heatTemp = le_signed_div10(&x[2]);
      p.maxChargeA = (int)le_u16(&x[4]);
      p.maxDischargeA = (int)le_u16(&x[6]);
      break;
    case 0x400:
      p.mode = x[0];
      p.fault = x[1];
      p.cycles = le_u16(&x[2]);
      p.balBits = (uint16_t)(x[4] | (x[5] << 8));
      break;
    case 0x500:
      for (int i = 0; i < dlc; i++) {
        if (x[i] == 'V' || x[i] == 'v') {
          asciiField(p.fw, sizeof(p.fw), &x[i], dlc - i);
          break;
        }
      }
      break;
    case 0x550:
      p.chargedKwh = le_u32(&x[0]) / 1000.0f;
      p.dischargedKwh = le_u32(&x[4]) / 1000.0f;
      p.hasEnergy = true;
      break;
    case 0x600: asciiField(p.hw, sizeof(p.hw), x, dlc); break;
    case 0x650: asciiField(p.sn, sizeof(p.sn), x, dlc); break;
    case 0x700:
      p.cntChgOvp = le_u16(&x[0]);
      p.cntDsgUvp = le_u16(&x[2]);
      p.cntShort = le_u16(&x[4]);
      p.cntMosOt = le_u16(&x[6]);
      p.hasCntA = true;
      break;
    case 0x750:
      p.cntChgOc = le_u16(&x[0]);
      p.cntDsgOc = le_u16(&x[2]);
      p.cntChgOt = le_u16(&x[4]);
      p.cntDsgOt = le_u16(&x[6]);
      p.hasCntB = true;
      break;
    default: break;
  }
}

static int cellGroupFromExtBase(uint32_t base) {
  // 0x040X800n / 0x080X800n — основні 4×V.
  // V1.10: bare 04010002/04030002 (low=0) і 0803FE02/0800FF01 (low=FE/FF).
  // НЕ беремо mid=01xx (08010102) — службовий кадр, не вольти.
  uint32_t low = base & 0xFFFFu;
  uint32_t x = (base >> 16) & 0xFFFFu;
  int grp = -1;
  if (x == 0x0400u || x == 0x0800u) grp = 0;
  else if (x == 0x0401u || x == 0x0801u) grp = 1;
  else if (x == 0x0402u || x == 0x0802u) grp = 2;
  else if (x == 0x0403u || x == 0x0803u) grp = 3;
  else return -1;
  if (low == 0x8000u) return grp;
  if (low == 0x0000u && (grp == 1 || grp == 3)) return grp;
  if (low == 0xFE00u || low == 0xFF00u) return grp;
  return -1;
}

void parseInterExt(uint32_t id, const uint8_t *x, uint8_t dlc) {
  noteExtId(id);

  // Hi/Lo: 0x0209800n
  if (dlc >= 8) {
    for (int pi = 0; pi < 2; pi++) {
      uint32_t suffix = (uint32_t)(pi + 1);
      if (id == (0x02098000u | suffix) || id == (0x06098000u | suffix)) {
        Pack &p = packs[pi];
        touchPack(pi);
        p.cellHigh = be_u16(&x[0]) / 1000.0f;
        p.cellHighIdx = x[2];
        p.cellLow = be_u16(&x[3]) / 1000.0f;
        p.cellLowIdx = x[5];
        seenExtSuffixMask |= (uint8_t)(1u << suffix);
        return;
      }
    }
  }

  // Cells: 0x040X800n / 0x080X800n; V1.10 також 0x04010002 / 0x04030002
  uint32_t suf = id & 0xFFu;
  uint32_t base = id & ~0xFFu;
  int group = cellGroupFromExtBase(base);
  if (group < 0) return;
  if (dlc < 8) return;

  uint32_t low = base & 0xFFFFu;
  bool looseMid = (low != 0x8000u);  // bare 04010002 або 08010102 / 0803FE02

  float vals[4];
  bool ok = decodeCellGroup(x, vals);
  if (!ok && looseMid && (group == 1 || group == 3)) {
    int good = 0;
    for (int i = 0; i < 4; i++) {
      vals[i] = be_u16(&x[i * 2]) / 1000.0f;
      if (cellVoltOk(vals[i])) good++;
    }
    ok = (good >= 2);
  }
  if (!ok) return;

  seenCellGroupMask |= (uint8_t)(1u << group);
  if (suf >= 1 && suf <= 2) seenExtSuffixMask |= (uint8_t)(1u << suf);

  auto paint = [&](int pi) {
    if (pi < 0 || pi > 1) return;
    touchPack(pi);
    packs[pi].cellGroupMs[group] = millis();
    for (int c = 0; c < 4; c++) {
      if (!cellVoltOk(vals[c])) continue;
      packs[pi].cells[group * 4 + c] = vals[c];
      packs[pi].cellMask |= (1u << (group * 4 + c));
    }
  };

  // FE/FF або bare G1/G3: у pack за suf + у вже живий інший (не створюємо фантомний pack)
  if (looseMid && (group == 1 || group == 3)) {
    int primary = (suf == 1 || suf == 2) ? (int)suf - 1 : 0;
    paint(primary);
    int other = primary ^ 1;
    if (packs[other].present) paint(other);
    return;
  }

  int pi = (suf == 1 || suf == 2) ? (int)suf - 1 : 0;
  paint(pi);
}

static void clearPack(int pi) {
  Pack &p = packs[pi];
  p = Pack();
  for (int i = 0; i < 16; i++) p.cells[i] = NAN;
}

static void expireStaleCellGroups() {
  const uint32_t now = millis();
  for (int i = 0; i < 2; i++) {
    Pack &p = packs[i];
    if (!p.present) continue;
    for (int g = 0; g < 4; g++) {
      if (!p.cellGroupMs[g]) continue;
      // групи 1/3 (C05-08 / C13-16) на V1.10 рідкі — тримаємо довше
      uint32_t lim = (g == 1 || g == 3) ? 30000u : 10000u;
      if (now - p.cellGroupMs[g] < lim) continue;
      p.cellGroupMs[g] = 0;
      for (int c = 0; c < 4; c++) {
        int idx = g * 4 + c;
        p.cells[idx] = NAN;
        p.cellMask &= (uint16_t)~(1u << idx);
      }
    }
  }
}

static void expireStalePacks() {
  uint32_t now = millis();
  for (int i = 0; i < 2; i++) {
    if (!packs[i].present) continue;
    // Pack2 (slave) шле лише cells після wake (~5с). Таймаут > wake,
    // інакше pack зникає рівно на інтервалі wake.
    uint32_t lim = packNeedsMirror(i) ? 15000u : 8000u;
    if (packs[i].lastRxMs && now - packs[i].lastRxMs > lim) clearPack(i);
  }
  expireStaleCellGroups();
  // перерахунок extSuf з живих pack
  seenExtSuffixMask = 0;
  if (packs[0].present) seenExtSuffixMask |= 0x2;
  if (packs[1].present) seenExtSuffixMask |= 0x4;
}

static void processInterCanRx() {
  digitalWrite(PIN_CS_CHG, HIGH);
  digitalWrite(PIN_CS_UNUSED8, HIGH);
  while (mcp2515.readMessage(&canMsg) == MCP2515::ERROR_OK) {
    rxInter++;
    bool ext = (canMsg.can_id & CAN_EFF_FLAG) != 0;
    uint32_t id = canMsg.can_id & CAN_EFF_MASK;
    if (ext) {
      uint32_t top = (id >> 16) & 0xFFFFu;
      bool bare = ((id & 0xFFFFu) < 0x8000u);
      if (bare && (top == 0x0401u || top == 0x0403u)) {
        uint8_t *dst = (top == 0x0401u) ? lastBareG1 : lastBareG3;
        uint8_t n = canMsg.can_dlc <= 8 ? canMsg.can_dlc : 8;
        memset(dst, 0, 8);
        if (n) memcpy(dst, canMsg.data, n);
        if (top == 0x0401u) {
          lastBareG1Id = id;
          lastBareG1Dlc = canMsg.can_dlc;
          haveBareG1 = true;
        } else {
          lastBareG3Id = id;
          lastBareG3Dlc = canMsg.can_dlc;
          haveBareG3 = true;
        }
      }
      parseInterExt(id, canMsg.data, canMsg.can_dlc);
    } else {
      parseInterStd(id, canMsg.data, canMsg.can_dlc);
    }
  }
  if (mcp2515.getErrorFlags() & (MCP2515::EFLG_RX0OVR | MCP2515::EFLG_RX1OVR))
    mcp2515.clearRXnOVR();
}

static void waitDrainInterCan(uint32_t ms) {
  const uint32_t t0 = millis();
  while (millis() - t0 < ms) {
    processInterCanRx();
    delay(1);
  }
}

#if ENABLE_CELL_WAKE
// V1.10 master тримає сітку комірок, доки не прийде 0x18A2FF80.
// Повний mask ще не означає свіжі вольти: знімок лишається з моменту останнього wake.
static bool cellsDetailStale() {
  for (int i = 0; i < 2; i++) {
    const Pack &p = packs[i];
    if (!p.present) continue;
    if (p.cellMask != 0xFFFFu) return true;
    float mn = NAN, mx = NAN, sum = 0;
    int n = 0;
    for (int c = 0; c < 16; c++) {
      if (!(p.cellMask & (1u << c)) || isnan(p.cells[c])) continue;
      float v = p.cells[c];
      sum += v;
      n++;
      if (isnan(mn) || v < mn) mn = v;
      if (isnan(mx) || v > mx) mx = v;
    }
    if (n < 16) return true;
    if (!isnan(p.cellMax) && fabsf(mx - p.cellMax) > 0.015f) return true;
    if (!isnan(p.cellMin) && fabsf(mn - p.cellMin) > 0.015f) return true;
    if (!isnan(p.voltage) && fabsf(sum - p.voltage) > 0.4f) return true;
  }
  return false;
}

void sendCellWake() {
  // Як учора: короткий wake. FE/FF ламали broadcast комірок / Pack2.
  const uint8_t payloads[] = {0x00, 0x01, 0x02, 0x03};
  for (uint8_t i = 0; i < 4; i++) {
    struct can_frame w = {};
    w.can_id = 0x18A2FF80 | CAN_EFF_FLAG;
    w.can_dlc = 1;
    w.data[0] = payloads[i];
    digitalWrite(PIN_CS_CHG, HIGH);
    digitalWrite(PIN_CS_UNUSED8, HIGH);
    mcp2515.sendMessage(&w);
    waitDrainInterCan(8);
  }
}
#endif

static bool mcpNormal = false;
static uint32_t lastRxSnap = 0;
static uint32_t lastProbe = 0;

#if ENABLE_MCP_CHG
static void chgHoldOtherCs() {
  digitalWrite(PIN_CS_INTER, HIGH);
  digitalWrite(PIN_CS_UNUSED8, HIGH);
}

static void chgApplyBus() {
  chgHoldOtherCs();
  mcpChg.reset();
  MCP2515::ERROR br = mcpChg.setBitrate(CAN_250KBPS, MCP_8MHZ);
  MCP2515::ERROR md = mcpChg.setNormalMode();
  mcpChg.clearMERR();
  mcpChg.clearERRIF();
  mcpChg.clearRXnOVR();
  uint8_t st = mcpChg.getStatus();
  uint8_t ef = mcpChg.getErrorFlags();
  Serial.printf("MCP2 init br=%d md=%d st=0x%02X eflg=0x%02X TEC=%u REC=%u\n",
                (int)br, (int)md, (unsigned)st, (unsigned)ef,
                (unsigned)mcpChg.errorCountTX(), (unsigned)mcpChg.errorCountRX());
  if (st == 0xFF || br != MCP2515::ERROR_OK)
    Serial.println("MCP2 SPI мертвий — CS не GPIO9 або плата не та");
}

static void chgDrainRx() {
  chgHoldOtherCs();
  struct can_frame f;
  while (mcpChg.readMessage(&f) == MCP2515::ERROR_OK) {
  }
}

static bool chgTransmit(const struct can_frame &frame) {
  chgHoldOtherCs();
  MCP2515::ERROR err = mcpChg.sendMessage(&frame);
  if (err != MCP2515::ERROR_OK) {
    if (millis() - lastChgTxLog > 3000) {
      lastChgTxLog = millis();
      Serial.printf("NPB TX немає ACK err=%d eflg=0x%02X st=0x%02X TEC=%u addr=%u\n",
                    (int)err, (unsigned)mcpChg.getErrorFlags(),
                    (unsigned)mcpChg.getStatus(), (unsigned)mcpChg.errorCountTX(),
                    (unsigned)chg.addr);
    }
    return false;
  }
  waitDrainInterCan(20);
  return true;
}

static bool chgWriteBytes(uint16_t cmd, const uint8_t *data, uint8_t len) {
  if (len > 6) return false;
  struct can_frame f = {};
  f.can_id = (0x000C0100u | chg.addr) | CAN_EFF_FLAG;
  f.can_dlc = (uint8_t)(2 + len);
  f.data[0] = (uint8_t)(cmd & 0xFFu);
  f.data[1] = (uint8_t)((cmd >> 8) & 0xFFu);
  for (uint8_t i = 0; i < len; i++) f.data[2 + i] = data[i];
  return chgTransmit(f);
}

static bool chgSetOperation(bool on) {
  if (!chg.present) {
    Serial.println("NPB OPERATION: offline");
    return false;
  }
  uint8_t v = on ? 0x01 : 0x00;
  if (!chgWriteBytes(NPB_CMD_OP, &v, 1)) {
    Serial.println("NPB OPERATION: TX fail");
    return false;
  }
  chg.operation = v;
  Serial.printf("NPB OPERATION %s\n", on ? "ON" : "OFF");
  return true;
}

static bool chgWriteU16(uint16_t cmd, uint16_t value) {
  uint8_t d[2] = {(uint8_t)(value & 0xFFu), (uint8_t)((value >> 8) & 0xFFu)};
  return chgWriteBytes(cmd, d, 2);
}

static bool chgWriteScaled(uint16_t cmd, float value, float scale) {
  return chgWriteU16(cmd, (uint16_t)lroundf(value / scale));
}

static bool chgApplyCurve(float cc, float cv, float fv, float tc) {
  if (!chg.present) {
    Serial.println("NPB curve: offline");
    return false;
  }
  bool wasOn = (chg.operation == 0x01);
  Serial.printf("NPB curve  CC=%.2f A  CV=%.2f V  FV=%.2f V  TC=%.2f A  cfg=0x%04X\n",
                cc, cv, fv, tc, (unsigned)NPB_CURVE_CFG);
  if (wasOn) {
    if (!chgSetOperation(false)) return false;
    waitDrainInterCan(120);
  }
  bool ok = chgWriteU16(NPB_CMD_CFG, NPB_CURVE_CFG);
  ok = chgWriteScaled(NPB_CMD_CC, cc, 0.01f) && ok;
  ok = chgWriteScaled(NPB_CMD_CV, cv, 0.01f) && ok;
  ok = chgWriteScaled(NPB_CMD_FV, fv, 0.01f) && ok;
  ok = chgWriteScaled(NPB_CMD_TC, tc, 0.01f) && ok;
  if (!ok) Serial.println("NPB curve: TX fail");
  chg.cc = cc;
  chg.cv = cv;
  chg.fv = fv;
  chg.tc = tc;
  chg.curveCfg = NPB_CURVE_CFG;
  if (wasOn) {
    waitDrainInterCan(80);
    if (!chgSetOperation(true)) return false;
  }
  Serial.printf("NPB curve %s\n", ok ? "OK" : "FAIL");
  return ok;
}

static void applyChgCmd() {
  if (!chgCmd) return;
  int8_t cmd = chgCmd;
  chgCmd = 0;
  if (cmd == 2) chgApplyCurve(chgPendCc, chgPendCv, chgPendFv, chgPendTc);
  else chgSetOperation(cmd > 0);
}

static void pollSerialChgCmd() {
  static char line[96];
  static uint8_t n = 0;
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      line[n] = 0;
      n = 0;
      if (!line[0]) continue;
      for (char *p = line; *p; p++) *p = (char)tolower((unsigned char)*p);
      bool on = false;
      float cc, cv, fv, tc;
      if (!strcmp(line, "curve") || !strcmp(line, "curve lfp")) {
        queueChgCurveLfp();
        Serial.println("Serial → NPB curve LFP");
      } else if (parseCurveArgs(line, &cc, &cv, &fv, &tc)) {
        queueChgCurve(cc, cv, fv, tc);
        Serial.printf("Serial → NPB curve %.2f/%.2f/%.2f/%.2f\n", cc, cv, fv, tc);
      } else if (parseOnOff(line, &on)) {
        queueChgOp(on);
        Serial.printf("Serial → NPB %s\n", on ? "ON" : "OFF");
      } else {
        Serial.printf("cmd '%s' — on|off|curve|curve CC CV FV TC\n", line);
      }
    } else if (n < sizeof(line) - 1) {
      line[n++] = c;
    } else {
      n = 0;
    }
  }
}

static bool chgReadBytes(uint16_t cmd, uint8_t *out, uint8_t expect_len, uint32_t timeout_ms = 150) {
  chgDrainRx();
  struct can_frame req = {};
  req.can_id = (0x000C0100u | chg.addr) | CAN_EFF_FLAG;
  req.can_dlc = 2;
  req.data[0] = (uint8_t)(cmd & 0xFFu);
  req.data[1] = (uint8_t)((cmd >> 8) & 0xFFu);
  if (!chgTransmit(req)) return false;

  const uint32_t start = millis();
  while (millis() - start < timeout_ms) {
    struct can_frame rsp = {};
    chgHoldOtherCs();
    if (mcpChg.readMessage(&rsp) != MCP2515::ERROR_OK) {
      processInterCanRx();
      delay(1);
      continue;
    }
    rxChg++;
    bool ext = (rsp.can_id & CAN_EFF_FLAG) != 0;
    uint32_t id = rsp.can_id & CAN_EFF_MASK;
    if (!ext || (id & 0xFFFFFF00u) != 0x000C0000u || rsp.can_dlc < 2) continue;
    chg.addr = (uint8_t)(id & 0xFFu);
    uint16_t rsp_cmd = (uint16_t)(rsp.data[0] | (rsp.data[1] << 8));
    if (rsp_cmd != cmd) continue;
    uint8_t n = (uint8_t)(rsp.can_dlc - 2);
    if (n > expect_len) n = expect_len;
    for (uint8_t i = 0; i < n; i++) out[i] = rsp.data[2 + i];
    for (uint8_t i = n; i < expect_len; i++) out[i] = 0;
    chg.lastRxMs = millis();
    return true;
  }
  return false;
}

static bool chgReadU16(uint16_t cmd, uint16_t *out) {
  uint8_t d[2] = {};
  if (!chgReadBytes(cmd, d, 2)) return false;
  *out = (uint16_t)(d[0] | (d[1] << 8));
  return true;
}

static bool chgReadScaled(uint16_t cmd, float *out, float scale) {
  uint16_t raw = 0;
  if (!chgReadU16(cmd, &raw)) return false;
  *out = (float)raw * scale;
  return true;
}

static bool chgPing(uint8_t addr) {
  chg.addr = addr;
  uint8_t model[6] = {};
  bool ok = chgReadBytes(NPB_CMD_MODEL, model, 6, 250);
  if (ok) {
    memcpy(chg.model, model, 6);
    uint8_t model2[6] = {};
    if (chgReadBytes(NPB_CMD_MODEL_B6, model2, 6, 250))
      memcpy(chg.model + 6, model2, 6);
    chg.model[12] = '\0';
    chg.present = true;
    chg.lastRxMs = millis();
  }
  return ok;
}

static void pollChg() {
  if (millis() - lastChgPoll < NPB_POLL_MS) return;
  lastChgPoll = millis();

  if (!chg.present) {
    static const uint8_t order[] = {3, 0, 1, 2};
    static uint8_t si = 0;
    uint8_t a = order[si & 3];
    si++;
    if (chgPing(a))
      Serial.printf("NPB online addr=%u model='%s'\n", (unsigned)chg.addr, chg.model);
    return;
  }

  uint8_t op = 0;
  if (chgReadBytes(NPB_CMD_OP, &op, 1)) chg.operation = op;
  chgReadScaled(NPB_CMD_VOUT, &chg.vout, 0.01f);
  chgReadScaled(NPB_CMD_IOUT, &chg.iout, 0.01f);
  static uint8_t chgPhase = 0;
  uint8_t ph = chgPhase++;
  if ((ph % 8) == 7) {
    chgReadScaled(NPB_CMD_CC, &chg.cc, 0.01f);
    chgReadScaled(NPB_CMD_CV, &chg.cv, 0.01f);
    chgReadScaled(NPB_CMD_FV, &chg.fv, 0.01f);
    chgReadScaled(NPB_CMD_TC, &chg.tc, 0.01f);
    chgReadU16(NPB_CMD_CFG, &chg.curveCfg);
  } else if (ph & 1) {
    chgReadU16(NPB_CMD_FAULT, &chg.fault);
    chgReadU16(NPB_CMD_CHGSTAT, &chg.chgStatus);
    chgReadU16(NPB_CMD_SYSSTAT, &chg.sysStatus);
  } else {
    chgReadScaled(NPB_CMD_VIN, &chg.vin, 0.1f);
    chgReadScaled(NPB_CMD_TEMP, &chg.temp, 0.1f);
  }
  if (chg.lastRxMs && millis() - chg.lastRxMs > 5000) {
    chg.present = false;
    Serial.println("NPB offline");
  }
}

static const char *chgModeStr() {
  if (!chg.present) return "offline";
  if (chg.chgStatus & 0x0800) return "no battery";
  if (chg.fault & 0x0040) return "output off";
  if (chg.chgStatus & 0x0001) return "full";
  if (chg.chgStatus & 0x0002) return "CC";
  if (chg.chgStatus & 0x0004) return "CV";
  if (chg.chgStatus & 0x0008) return "FV";
  if (chg.operation == 0) return "off";
  return "idle";
}

static void printChg() {
  Serial.println("======== NPB (MCP2 CS9, як NpbCharger) ========");
  if (!chg.present) {
    Serial.printf("(offline ping addr=%u) MCP2 st=0x%02X eflg=0x%02X TEC=%u REC=%u\n",
                  (unsigned)chg.addr, (unsigned)mcpChg.getStatus(),
                  (unsigned)mcpChg.getErrorFlags(),
                  (unsigned)mcpChg.errorCountTX(), (unsigned)mcpChg.errorCountRX());
    return;
  }
  if (chg.model[0]) Serial.printf("Model:   %s\n", chg.model);
  Serial.printf("Addr:    %u  op=%u  mode=%s\n", (unsigned)chg.addr,
                (unsigned)chg.operation, chgModeStr());
  if (!isnan(chg.vout) || !isnan(chg.iout))
    Serial.printf("Out:     %.2f V / %.2f A\n",
                  isnan(chg.vout) ? 0.0f : chg.vout,
                  isnan(chg.iout) ? 0.0f : chg.iout);
  if (!isnan(chg.vin) || !isnan(chg.temp))
    Serial.printf("AC/T:    %.1f V / %.1f C\n",
                  isnan(chg.vin) ? 0.0f : chg.vin,
                  isnan(chg.temp) ? 0.0f : chg.temp);
  if (!isnan(chg.cc) || !isnan(chg.cv))
    Serial.printf("Curve:   CC=%.2f A  CV=%.2f V  FV=%.2f V  TC=%.2f A\n",
                  isnan(chg.cc) ? 0.0f : chg.cc, isnan(chg.cv) ? 0.0f : chg.cv,
                  isnan(chg.fv) ? 0.0f : chg.fv, isnan(chg.tc) ? 0.0f : chg.tc);
  Serial.printf("Fault:   0x%04X  chg=0x%04X sys=0x%04X\n",
                (unsigned)chg.fault, (unsigned)chg.chgStatus, (unsigned)chg.sysStatus);
  if (chg.fault) {
    if (chg.fault & 0x0002) Serial.println("  OTP");
    if (chg.fault & 0x0004) Serial.println("  OVP");
    if (chg.fault & 0x0008) Serial.println("  OLP");
    if (chg.fault & 0x0010) Serial.println("  SHORT");
    if (chg.fault & 0x0020) Serial.println("  AC_FAIL");
    if (chg.fault & 0x0040) Serial.println("  OP_OFF");
    if (chg.fault & 0x0080) Serial.println("  HI_TEMP");
  }
  if (chg.chgStatus & 0x0800)
    Serial.println("  BTNC: немає батареї на DC +/-");
}
#endif

static void mcpRecoverListenOnly(const char *why) {
  Serial.printf("MCP recover→listen (%s)\n", why);
  digitalWrite(PIN_CS_CHG, HIGH);
  digitalWrite(PIN_CS_UNUSED8, HIGH);
  mcp2515.reset();
  mcp2515.setBitrate(CAN_250KBPS, MCP_8MHZ);
  mcp2515.setListenOnlyMode();
  mcpNormal = false;
  mcp2515.clearMERR();
  mcp2515.clearERRIF();
  mcp2515.clearRXnOVR();
}

static void mcpEnsureNormalForWake() {
  if (mcpNormal) return;
  digitalWrite(PIN_CS_CHG, HIGH);
  digitalWrite(PIN_CS_UNUSED8, HIGH);
  mcp2515.setNormalMode();
  mcpNormal = true;
  delay(20);
}

// Один TX: є інший вузол на шині → ACK; немає → помилка/TXBO (поганий RJ45/H-L)
static void mcpAckProbe() {
  mcpEnsureNormalForWake();
  struct can_frame w = {};
  w.can_id = 0x18A2FF80 | CAN_EFF_FLAG;
  w.can_dlc = 1;
  w.data[0] = 0x01;
  MCP2515::ERROR e = mcp2515.sendMessage(&w);
  uint8_t ef = mcp2515.getErrorFlags();
  Serial.printf("ACK probe: send=%d flags=0x%02X %s\n", (int)e, (unsigned)ef,
                (e == MCP2515::ERROR_OK && !(ef & MCP2515::EFLG_TXBO))
                    ? "→ вузол на шині є"
                    : "→ немає ACK (кабель/OUT/IN/H-L/BMS)");
  if (ef & (MCP2515::EFLG_TXBO | MCP2515::EFLG_TXEP))
    mcpRecoverListenOnly("probe");
  else {
    mcp2515.setListenOnlyMode();
    mcpNormal = false;
  }
}

void printPack(int idx) {
  if (!packs[idx].present) return;
  Pack p = packViewForJson(idx);
  bool mirrored = packNeedsMirror(idx);
  bool otherIsMaster = false;
  for (int i = 0; i < 2; i++)
    if (i != idx && packs[i].present && packHasOwnStd(packs[i])) otherIsMaster = true;
  Serial.printf("======== PACK %d (InterCAN)%s ========\n",
                idx + 1, (mirrored && otherIsMaster) ? " [mirror+cells]" : "");
  if (p.fw[0]) Serial.printf("FW:      %s\n", p.fw);
  if (p.hw[0]) Serial.printf("HW/code: %s\n", p.hw);
  if (p.sn[0]) Serial.printf("SN:      %s\n", p.sn);
  else if (mirrored && otherIsMaster)
    Serial.println("SN:      (slave, лише cells на InterCAN)");
  if (!isnan(p.voltage)) {
    const char *idir = "";
    if (!isnan(p.current)) {
      if (p.current > 0.05f) idir = " (+заряд)";
      else if (p.current < -0.05f) idir = " (−розряд)";
    }
    Serial.printf("U/I:     %.1f V / %.1f A%s%s\n", p.voltage,
                  isnan(p.current) ? 0.0f : p.current, idir,
                  (mirrored && isnan(packs[idx].voltage)) ? " (U з cells)" : "");
    if (!isnan(p.soc))
      Serial.printf("SOC/SOH: %.1f %% / %.1f %%%s\n", p.soc, p.soh,
                    mirrored ? " (з master)" : "");
  }
  if (!isnan(p.cellMax) && !isnan(p.cellMin)) {
    Serial.printf("Cell:    max %.3f / min %.3f | imb %.0f mV\n",
                  p.cellMax, p.cellMin, (p.cellMax - p.cellMin) * 1000.0f);
    if (!isnan(p.tempMax))
      Serial.printf("Temp:    max %.1f / min %.1f C%s\n", p.tempMax, p.tempMin,
                    mirrored ? " (з master)" : "");
  }
  if (!isnan(p.mosTemp)) {
    Serial.printf("MOS:     %.1f C%s\n", p.mosTemp, mirrored ? " (з master)" : "");
    if (tempValid(p.heatTemp)) Serial.printf("Heat:    %.1f C\n", p.heatTemp);
    else Serial.println("Heat:    n/a");
    Serial.printf("I lim:   %d A / %d A\n", p.maxChargeA, p.maxDischargeA);
  }
  if (p.mode != 0xFF) {
    Serial.printf("Mode:    %s | Fault: %s | Cycles: %u\n",
                  modeStr(p.mode), faultStr(p.fault), p.cycles);
    Serial.printf("MOS:     chg=%d dis=%d pre=%d heat=%d par=%d\n",
                  !!(p.mosFlags & 0x10), !!(p.mosFlags & 0x20),
                  !!(p.mosFlags & 0x40), !!(p.mosFlags & 0x80),
                  !!(p.mosFlags & 0x01));
  }
  if (p.hasEnergy)
    Serial.printf("Energy:  +%.3f / -%.3f kWh%s\n", p.chargedKwh, p.dischargedKwh,
                  mirrored ? " (з master)" : "");
  if (!isnan(p.cellHigh))
    Serial.printf("Hi/Lo:   #%d %.3f / #%d %.3f\n",
                  p.cellHighIdx, p.cellHigh, p.cellLowIdx, p.cellLow);
  if (p.cellMask) {
    int nCell = 0;
    for (int i = 0; i < 16; i++) if (p.cellMask & (1u << i)) nCell++;
    Serial.printf("Cells:   %d/16 (mask=0x%04X)%s\n", nCell, p.cellMask,
                  nCell < 16 ? " — неповні групи (див. EXT sample / wake)" : "");
    Serial.print("Cells V:");
    for (int i = 0; i < 16; i++) {
      if (!(p.cellMask & (1u << i))) continue;
      Serial.printf(" C%02d:%.3f", i + 1, p.cells[i]);
      if (p.balBits & (1u << i)) Serial.print("*");
    }
    Serial.println();
  }
}

void setup() {
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial.setTxTimeoutMs(0);
#endif
  delay(1500);
  for (int p = 0; p < 2; p++)
    for (int i = 0; i < 16; i++) packs[p].cells[i] = NAN;

  Serial.println();
  Serial.println("=== DeyeReader InterCAN + NPB + MQTT ===");
  Serial.println("MCP1 CS10 InterCAN 250k | MCP2 CS9 NPB 250k CN71 11/12");

#if ENABLE_MQTT
  ensureWifi();
  if (wifiReady()) {
    setenv("TZ", "EET-2EEST,M3.5.0/3,M10.5.0/4", 1);
    tzset();
    configTime(0, 0, "pool.ntp.org", "time.nist.gov");
  }
  ensureMqtt();
#endif

#if ENABLE_MCP_CHG
  chgGuardLoad();
#endif

  pinMode(PIN_CS_INTER, OUTPUT);
  pinMode(PIN_CS_CHG, OUTPUT);
  pinMode(PIN_CS_UNUSED8, OUTPUT);
  digitalWrite(PIN_CS_INTER, HIGH);
  digitalWrite(PIN_CS_CHG, HIGH);
  digitalWrite(PIN_CS_UNUSED8, HIGH);

  SPI.begin(PIN_SCK, PIN_MISO, PIN_MOSI, PIN_CS_INTER);
  mcp2515.reset();
  if (mcp2515.setBitrate(CAN_250KBPS, MCP_8MHZ) != MCP2515::ERROR_OK) {
    Serial.println("MCP1 InterCAN FAIL");
  } else {
    mcp2515.setListenOnlyMode();
    mcpNormal = false;
    Serial.println("MCP1 InterCAN OK listen-only (8MHz), wake після RX");
  }
#if ENABLE_MCP_CHG
  digitalWrite(PIN_CS_INTER, HIGH);
  digitalWrite(PIN_CS_UNUSED8, HIGH);
  chgApplyBus();
  Serial.println("MCP2 NPB normal 250k 8MHz addr=3 (протокол NpbCharger) CN71 11/12");
  Serial.println("NPB: Serial on|off|curve  |  MQTT deye/charger/cmd");
#endif
}

void loop() {
  processInterCanRx();

#if ENABLE_MCP_CHG
  pollSerialChgCmd();
  applyChgCmd();
  pollChg();
  updateChgEnergy();
  runChgGuards();
  applyChgCmd();
#endif

#if ENABLE_CELL_WAKE
  bool stale = cellsDetailStale();
  bool needSlaveCells = false;
  for (int i = 0; i < 2; i++) {
    if (packNeedsMirror(i) || (packs[i].present && !packHasOwnStd(packs[i]))) {
      needSlaveCells = true;
      break;
    }
  }
  // Не частіше ~2с при stale — інакше шина забивається і зникають cells/Pack2.
  uint32_t wakeEvery = stale ? 2000u : (needSlaveCells ? 4000u : 5000u);
  if (rxInter > 0 && millis() - lastWake > wakeEvery) {
    lastWake = millis();
    lastRxSnap = rxInter;
    mcpEnsureNormalForWake();
    sendCellWake();
  }
#endif

  if (millis() - lastPrint >= 2500) {
    lastPrint = millis();
    expireStalePacks();
    uint8_t ef = mcp2515.getErrorFlags();
    if (ef & MCP2515::EFLG_TXBO) {
      mcpRecoverListenOnly("TXBO");
    } else if (ef & (MCP2515::EFLG_TXEP | MCP2515::EFLG_RXEP)) {
      mcp2515.clearMERR();
      mcp2515.clearERRIF();
    }
    Serial.printf("\n---- rx InterCAN=%lu NPB=%lu stdAddr=0x%X extSuf=0x%X mode=%s ----\n",
                  (unsigned long)rxInter, (unsigned long)rxChg,
                  (unsigned)seenStdAddrMask, (unsigned)seenExtSuffixMask,
                  mcpNormal ? "normal" : "listen");
    printPack(0);
    printPack(1);
#if ENABLE_MCP_CHG
    printChg();
#endif
    // Паралель: кожен BMS бачить лише свій шунт; NPB — суму на шині DC.
    {
      float sum = 0;
      int nOwn = 0;
      for (int i = 0; i < 2; i++) {
        if (!packs[i].present || isnan(packs[i].current)) continue;
        if (!packHasOwnStd(packs[i])) continue;  // не двічі mirrored
        sum += packs[i].current;
        nOwn++;
        Serial.printf("I pack%d: %+.1f A (власний шунт)\n", i + 1, packs[i].current);
      }
      if (nOwn > 1)
        Serial.printf("I Σ packs: %+.1f A\n", sum);
      else if (nOwn == 1 && packs[0].present && packs[1].present)
        Serial.println("I: Pack2 без власного 0x150 — струм на slave не в CAN; "
                       "NPB≈сума, Pack1≈лише своя частка");
#if ENABLE_MCP_CHG
      if (chg.present && !isnan(chg.iout) && chg.iout > 0.05f)
        Serial.printf("I NPB:   %+.2f A (вихід зарядника)\n", chg.iout);
#endif
    }
    processInterCanRx();
    if (rxInter == 0) {
      Serial.printf("InterCAN SILENT flags=0x%02X st=0x%02X — MCP→Bat1 OUT або IN, BMS ON (зелений RUN)\n",
                    (unsigned)ef, (unsigned)mcp2515.getStatus());
      if (millis() - lastProbe > 8000) {
        lastProbe = millis();
        mcpAckProbe();
      }
    } else if (!packs[1].present) {
      Serial.println("Pack2: offline (немає cell-кадрів >15с)");
    }
    bool wantDump = (packs[0].cellMask != 0xFFFFu && packs[0].cellMask != 0) ||
                    (packs[1].present && packs[1].cellMask != 0xFFFFu);
    if (wantDump && extIdUsed) {
      Serial.printf("CellGroups: 0x%X | EXT unique=%u\n",
                    (unsigned)seenCellGroupMask, (unsigned)extIdUsed);
      static uint32_t lastExtDump;
      if (millis() - lastExtDump > 15000) {
        lastExtDump = millis();
        Serial.printf("EXT sample:");
        for (uint8_t i = 0; i < extIdUsed; i++)
          Serial.printf(" %08lX×%u", (unsigned long)extIdList[i], (unsigned)extIdCnt[i]);
        Serial.println();
        if (haveBareG1)
          Serial.printf("0401 marker dlc=%u (порожній — не cells)\n", (unsigned)lastBareG1Dlc);
      }
    }
    extIdUsed = 0;
    seenCellGroupMask = 0;
  }

#if ENABLE_MQTT
  ensureWifi();
  if (wifiReady()) {
    if (!mqtt.connected()) ensureMqtt();
    mqtt.loop();
  }
  if (millis() - lastMqtt >= MQTT_PUBLISH_MS) {
    lastMqtt = millis();
    publishStatus();
  }
#endif
}
