/*********************************************************************
 *  Trọng Phúc Smart – Công tắc thông minh + máy lạnh hồng ngoại
 *  Bản cho ARDUINO UNO R4 WiFi
 *  Ý tưởng & phát triển: Trọng Phúc (htp.phuc)
 *
 *  Cài trong Arduino IDE:
 *   1. Boards Manager  → "Arduino UNO R4 Boards"
 *   2. Library Manager → "PubSubClient" (Nick O'Leary)
 *   3. Sửa WiFi và mật khẩu trong config.h → Upload
 *   4. Mở Serial Monitor 115200, xem MÃ THIẾT BỊ rồi thêm vào app
 *
 *  Nối dây:
 *   Relay / đèn : D4…D12, A0…A3 (chân ra 5V, dùng thẳng với module relay 5V)
 *   Mắt thu IR  : D2 (VS1838B nhìn từ mặt lồi: trái = OUT ra D2, giữa = GND, phải = 5V)
 *   LED phát IR : D3 → trở 1 kΩ → chân B của transistor (chân UNO ra 5V: đừng dùng 470 Ω, quá dòng 8 mA)
 *   Không gắn máy lạnh thì D2, D3 dùng làm chân relay như bình thường.
 *
 *  Khác bản ESP32/ESP8266: WiFi ghi trong config.h, không có trang web trên mạch
 *  (dùng app), máy lạnh chỉ hỗ trợ mã Whirlpool (Nagakawa, Whirlpool…).
 *********************************************************************/
#if !defined(ARDUINO_UNOR4_WIFI) && !defined(ARDUINO_UNOWIFIR4)
  #error "File này chỉ dùng cho Arduino UNO R4 WiFi: vào Tools > Board chọn Arduino UNO R4 WiFi. ESP32/ESP8266 dùng thư mục htp_phuc."
#endif
#include <WiFiS3.h>
#include <WiFiUdp.h>
#include <PubSubClient.h>
#include <EEPROM.h>
#include <FspTimer.h>
#include <time.h>
#include "config.h"
#include "htp_crypto.h"
#include "ac_nagakawa.h"

// Chân hồng ngoại và tự thêm máy lạnh: ghi trong config.h, không ghi thì dùng mặc định
#ifndef AC_TX_PIN
  #define AC_TX_PIN 3
#endif
#ifndef AC_RX_PIN
  #define AC_RX_PIN 2
#endif
#ifndef AC_AUTO
  #define AC_AUTO false
#endif
#define FW_VERSION   "2.8.1"
#define NET_CHUNK    256         // mỗi lần đưa cho chip WiFi tối đa bấy nhiêu byte: gửi khúc lớn (1000) chip đời cũ có thể kẹt
#define BOARD_ID     "uno-r4-wifi"
#define BOARD_NAME   "Arduino UNO R4 WiFi"
#define CHIP_NAME    "UNO R4"
#define AUTH_SALT    "htp.phuc-v1"
#define AUTH_ITER    2048
#define AC_GPIO      60          // "chân ảo" của máy lạnh trong danh sách thiết bị
#define MAX_SCHED    16
#define NONCE_RING   16
#define CMD_MAX      1200        // độ dài lệnh tối đa nhận được
#define TZ_SEC       25200L      // giờ Việt Nam (UTC+7)
static_assert(sizeof(DEVICE_PASSWORD) - 1 >= 8 && sizeof(DEVICE_PASSWORD) - 1 <= 64, "DEVICE_PASSWORD trong config.h phai tu 8 den 64 ky tu");

// Chân dùng được. D0, D1 dành cho Serial; D13 là đèn báo trên mạch; A4, A5 để dành cho I2C
static const uint8_t PIN_LIST[] = {4, 5, 6, 7, 8, 9, 10, 11, 12, 14, 15, 16, 17, 2, 3};
#define N_REAL (sizeof(PIN_LIST))
#define N_PIN  (N_REAL + 1)      // thêm máy lạnh
#define AC_IDX N_REAL

// ======================= DỮ LIỆU LƯU TRONG MẠCH =======================
struct PinCfg { uint8_t used, lv; uint16_t volt; uint32_t dw; char name[50]; char voice[98]; };
struct Sched { uint8_t en, gpio, act, hh, mm, days; };          // days: bit0 = CN … bit6 = T7
struct Cfg {                                                     // cài đặt: chỉ ghi khi bạn đổi trong app
  uint32_t magic;
  char key[12], name[42], wake[82], pw[66], pwbase[18], kwh[14];
  uint8_t restore, nSch;
  Sched sch[MAX_SCHED];
  PinCfg p[N_PIN];
  int8_t tx, rx;
  uint8_t acKnown, model, gap, swHas[2], swCode[2][nk::LEN];
  int8_t defTx, defRx;                                           // chân ghi trong config.h lần nạp trước
} cfg;
struct Run {                                                     // đang bật/tắt, giờ đã dùng: ghi xoay vòng nhiều ô để bộ nhớ bền lâu
  uint32_t seq, day, on;
  uint8_t ac[4];
  uint32_t use[N_PIN][4];                                        // giây đã bật: hôm nay, tháng này, tháng trước, tổng
  uint32_t crc;
} run;
#define CFG_MAGIC 0x54503432UL
// Bộ nhớ lưu 8 KB, mỗi lần ghi phải xoá cả khối 1 KB (bền khoảng 100.000 lần):
// khối 0-2 giữ cài đặt, khối 3-7 giữ Run xoay vòng (mỗi khối 3 ô) → mất điện giữa chừng chỉ hỏng 1 khối cũ
#define BLOCK     1024
#define RUN_SIZE  340
#define RUN_SLOTS 15
#define RUN_AT(k) (3 * BLOCK + ((k) % 5) * BLOCK + ((k) / 5) * RUN_SIZE)
static_assert(sizeof(Cfg) <= 3 * BLOCK, "Cfg qua lon");
static_assert(sizeof(Run) <= RUN_SIZE, "Run qua lon");

bool on_[N_PIN];
uint32_t tmrStart[N_PIN], tmrDur[N_PIN];
bool tmrAct[N_PIN];
uint16_t useMs[N_PIN];

WiFiServer server(80);
#if MQTT_TLS
WiFiSSLClient net;
#else
WiFiClient net;
#endif
PubSubClient mqtt(net);
hc::Hmac authH;
String nonces[NONCE_RING];
uint8_t nonceIdx = 0, fails = 0;
uint32_t failAt = 0, lockAt = 0;
bool wifiUp = false, serverOn = false, statePending = true, useDirty = false, runDirty = false;
uint32_t lastPub = 0, lastTry = 0, tryBack = 5000, wifiTry = 0, useLast = 0, useSaved = 0, saveAt = 0, pwAt = 0;
uint32_t epBase = 0, epAt = 0, ntpTry = 0;
int32_t schedKey = -1;
char newPw[66];
nk::Engine ac;
const char* acSrc = "";
uint32_t acHeard = 0, acSent = 0, acSaveAt = 0, acQuiet = 0, learnAt = 0;
int8_t acEcho = -1, acLearn = -1;
bool acEchoEver = false, acEchoWait = false, irOn = false;
char acRaw[2 * nk::LEN + 1] = "";

// ======================= TIỆN ÍCH =======================
struct Args {
  static const int MAXA = 16;
  String k[MAXA], v[MAXA];
  int n = 0;
  void add(const String& a, const String& b) { if (n < MAXA) { k[n] = a; v[n++] = b; } }
  int at(const char* key) const { for (int i = 0; i < n; i++) if (k[i] == key) return i; return -1; }
  bool has(const char* key) const { return at(key) >= 0; }
  String get(const char* key, const char* def = "") const { int i = at(key); return i < 0 ? String(def) : v[i]; }
  long num(const char* key, long def = 0) const { int i = at(key); return i < 0 ? def : v[i].toInt(); }
};
int hexVal(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
String urlDecode(const String& s) {
  String o;
  o.reserve(s.length());
  for (unsigned i = 0; i < s.length(); i++) {
    if (s[i] == '+') o += ' ';
    else if (s[i] == '%' && i + 2 < s.length() && hexVal(s[i + 1]) >= 0 && hexVal(s[i + 2]) >= 0) { o += (char)(hexVal(s[i + 1]) * 16 + hexVal(s[i + 2])); i += 2; }
    else o += s[i];
  }
  return o;
}
void parseQuery(const String& q, Args& a) {
  int from = 0, len = q.length();
  while (from < len) {
    int e = q.indexOf('&', from);
    if (e < 0) e = len;
    int c = q.indexOf('=', from);
    if (c > from && c < e) a.add(urlDecode(q.substring(from, c)), urlDecode(q.substring(c + 1, e)));
    from = e + 1;
  }
}
void esc(String& o, const char* s) {
  for (; *s; s++) {
    if (*s == '"' || *s == '\\') { o += '\\'; o += *s; }
    else if ((uint8_t)*s < 0x20) o += ' ';
    else o += *s;
  }
}
// Chép chuỗi vào ô cố định, không cắt đôi chữ có dấu
void put(char* dst, size_t cap, String s) {
  s.trim();
  size_t n = s.length();
  if (n >= cap) { n = cap - 1; while (n && ((uint8_t)s[n] & 0xC0) == 0x80) n--; }
  memcpy(dst, s.c_str(), n);
  dst[n] = 0;
}
void randKey(char* o, uint8_t n) { static const char* cs = "abcdefghijkmnpqrstuvwxyz23456789"; for (uint8_t i = 0; i < n; i++) o[i] = cs[random(32)]; o[n] = 0; }
String errJson(const char* e, const char* m) { String s = "{\"ok\":false,\"err\":\""; s += e; s += "\",\"msg\":\""; s += m; s += "\"}"; return s; }
void markState() { statePending = true; }
// Địa chỉ, sóng, MAC đọc sẵn từ trước: lúc đang trả lời app thì không hỏi chip WiFi nữa
char ipTxt[16] = "", macTxt[18] = "";
int rssiNow = 0;
uint8_t gpioOf(uint8_t i) { return i == AC_IDX ? AC_GPIO : PIN_LIST[i]; }
int idxOf(long g) { for (uint8_t i = 0; i < N_PIN; i++) if (gpioOf(i) == g) return i; return -1; }
bool acOn() { return cfg.p[AC_IDX].used; }
bool acReserved(uint8_t i) { return i != AC_IDX && acOn() && ((int)PIN_LIST[i] == cfg.tx || (int)PIN_LIST[i] == cfg.rx); }

// Giờ Internet: hỏi mạch WiFi rồi tự đếm tiếp bằng millis
uint32_t epochNow() {
  if (!epBase) return 0;
  uint32_t d = millis() - epAt;
  if (d > 3600000UL) { epBase += d / 1000; epAt += d / 1000 * 1000; d = millis() - epAt; }
  return epBase + d / 1000;
}
bool localTime(struct tm& t) { time_t e = epochNow(); if (!e) return false; e += TZ_SEC; gmtime_r(&e, &t); return true; }
int minuteNow() { struct tm t; return localTime(t) ? t.tm_hour * 60 + t.tm_min : -1; }

// ======================= LƯU / ĐỌC =======================
void saveCfg() { EEPROM.put(0, cfg); }
uint32_t crcOf(const Run& r) { uint32_t c = 0xFFFFFFFFUL; const uint8_t* p = (const uint8_t*)&r; for (size_t i = 0; i < offsetof(Run, crc); i++) { c ^= p[i]; for (int k = 0; k < 8; k++) c = c & 1 ? (c >> 1) ^ 0xEDB88320UL : c >> 1; } return ~c; }
void saveRun() {
  run.seq++;
  run.on = 0;
  for (uint8_t i = 0; i < N_PIN; i++) if (on_[i]) run.on |= 1UL << i;
  run.ac[0] = ac.want.mode; run.ac[1] = ac.want.temp; run.ac[2] = ac.want.fan; run.ac[3] = ac.want.sw;
  run.crc = crcOf(run);
  EEPROM.put(RUN_AT(run.seq % RUN_SLOTS), run);
  useDirty = runDirty = false;
  useSaved = millis();
}
void loadRun() {
  Run r;
  memset(&run, 0, sizeof(run));
  for (uint8_t k = 0; k < RUN_SLOTS; k++) { EEPROM.get(RUN_AT(k), r); if (r.crc == crcOf(r) && r.seq > run.seq && r.seq != 0xFFFFFFFFUL) run = r; }
}
void applyPassword(const char* pw) {
  uint8_t k[32];
  hc::pbkdf2((const uint8_t*)pw, strlen(pw), (const uint8_t*)AUTH_SALT, strlen(AUTH_SALT), AUTH_ITER, k);
  authH.init(k, 32);
}
void loadCfg() {
  EEPROM.get(0, cfg);
  if (cfg.magic != CFG_MAGIC) {
    memset(&cfg, 0, sizeof(cfg));
    cfg.magic = CFG_MAGIC;
    randKey(cfg.key, 10);
    strcpy(cfg.name, "UNO R4");
    strcpy(cfg.wake, "hey, hây, hê");
    cfg.restore = 1;
    for (uint8_t i = 0; i < N_REAL; i++) resetPin(i);
    resetPin(AC_IDX);
    cfg.defTx = -1; cfg.model = 2; cfg.gap = 8;
    if (AC_AUTO) cfg.p[AC_IDX].used = cfg.acKnown = 1;
    saveCfg();
  }
  cfg.key[11] = cfg.name[41] = cfg.wake[81] = cfg.pw[65] = cfg.pwbase[17] = cfg.kwh[13] = 0;
  if (cfg.nSch > MAX_SCHED) cfg.nSch = 0;
  for (uint8_t i = 0; i < N_PIN; i++) cfg.p[i].name[49] = cfg.p[i].voice[97] = 0;
  if (cfg.defTx != AC_TX_PIN || cfg.defRx != AC_RX_PIN) {        // config.h đổi chân hồng ngoại → theo config.h
    cfg.tx = cfg.defTx = AC_TX_PIN; cfg.rx = cfg.defRx = AC_RX_PIN;
    for (uint8_t i = 0; i < N_REAL; i++) if (PIN_LIST[i] == cfg.tx || PIN_LIST[i] == cfg.rx) cfg.p[i].used = 0;
    if (AC_AUTO) cfg.p[AC_IDX].used = cfg.acKnown = 1;
    saveCfg();
  }
  uint8_t m[32]; char hx[65];                       // nạp code với mật khẩu khác → dùng mật khẩu mới trong code
  hc::sha256((const uint8_t*)DEVICE_PASSWORD, strlen(DEVICE_PASSWORD), m);
  hc::toHex(m, 32, hx); hx[16] = 0;
  if (strcmp(hx, cfg.pwbase)) { strcpy(cfg.pwbase, hx); strcpy(cfg.pw, DEVICE_PASSWORD); saveCfg(); }
}
void resetPin(uint8_t i) {
  PinCfg& p = cfg.p[i];
  memset(&p, 0, sizeof(p));
  if (i == AC_IDX) { strcpy(p.name, "Máy lạnh"); strcpy(p.voice, "máy lạnh, điều hòa, điều hoà"); return; }
  String s = pinLabel(i);
  put(p.name, sizeof(p.name), s);
}
String pinLabel(uint8_t i) {
  if (i == AC_IDX) return "Máy lạnh · hồng ngoại";
  uint8_t g = PIN_LIST[i];
  return g >= 14 ? String("A") + (g - 14) : String("D") + g;
}

// ======================= BẬT / TẮT =======================
// Đặt mức trước rồi mới đổi chế độ chân → relay không nháy. Chân UNO ra 5V nên tắt hẳn được relay 5V.
void applyPin(uint8_t i) {
  if (i == AC_IDX || acReserved(i)) return;
  const uint8_t g = PIN_LIST[i];
  if (!cfg.p[i].used) { pinMode(g, INPUT); return; }
  const bool lvl = cfg.p[i].lv == 1 ? on_[i] : !on_[i];
  digitalWrite(g, lvl);
  pinMode(g, OUTPUT);
  digitalWrite(g, lvl);
}
void usageTick() {
  uint32_t now = millis(), dt = now - useLast;
  useLast = now;
  for (uint8_t i = 0; i < N_PIN; i++) {
    if (!on_[i] || !cfg.p[i].used) continue;
    uint32_t ms = useMs[i] + dt, s = ms / 1000;
    useMs[i] = ms % 1000;
    if (s) { run.use[i][0] += s; run.use[i][1] += s; run.use[i][3] += s; useDirty = true; }
  }
  struct tm t;
  if (!localTime(t)) return;
  uint32_t ym = (t.tm_year + 1900) * 100UL + t.tm_mon + 1, key = ym * 100 + t.tm_mday;
  if (key == run.day) return;
  if (run.day) {
    uint32_t o = run.day / 100;
    long gap = (long)(ym / 100 * 12 + ym % 100) - (long)(o / 100 * 12 + o % 100);
    for (uint8_t i = 0; i < N_PIN; i++) { run.use[i][0] = 0; if (gap) { run.use[i][2] = gap == 1 ? run.use[i][1] : 0; run.use[i][1] = 0; } }
  }
  run.day = key;
  useDirty = true;
}
void setPin(uint8_t i, bool on, bool byTimer = false) {
  if (i == AC_IDX && !cfg.acKnown) return;          // chưa biết loại máy lạnh: không đổi trạng thái giả
  usageTick();
  on_[i] = on;
  if (i == AC_IDX) { ac.want.power = on; acSend(); } else applyPin(i);
  if (!byTimer && tmrDur[i] && tmrAct[i] == on) tmrDur[i] = 0;
  saveAt = millis() + 3000; runDirty = true;
  markState();
}

// ======================= HỒNG NGOẠI =======================
// Phát sóng mang 38 kHz bằng bộ đếm xung nhịp của chip (48 MHz), không cần thư viện
#define CYC (DWT->CYCCNT)
static uint32_t irT;
void irSpace(uint32_t us) { irT += us * 48; while ((int32_t)(CYC - irT) < 0) { } }
void irMark(uint32_t us) {
  const uint32_t from = irT, end = irT + us * 48;
  for (uint32_t t = from; (int32_t)(t - end) < 0; t += 1263) {
    digitalWrite(cfg.tx, HIGH);
    while ((int32_t)(CYC - t) < 420) { }
    digitalWrite(cfg.tx, LOW);
    while ((int32_t)(CYC - (t + 1263)) < 0) { }
  }
  irT = end;
  while ((int32_t)(CYC - irT) < 0) { }
}
void irEcho();
void irFire(const uint8_t* r) {
  static const uint8_t part[3] = {6, 8, 7};
  irT = CYC + 480;
  irMark(8950); irSpace(4484);
  uint8_t b = 0;
  for (uint8_t p = 0; p < 3; p++) {
    for (uint8_t k = 0; k < part[p]; k++, b++)
      for (uint8_t bit = 0; bit < 8; bit++) { irMark(597); irSpace(r[b] >> bit & 1 ? 1649 : 533); }
    irMark(597); irSpace(7920);
  }
  acSent++;
  irEcho();
}
// Mắt thu: ghi lại độ dài từng xung
#define IR_MAX 360
volatile uint16_t irBuf[IR_MAX], irN = 0;
volatile uint32_t irLast = 0;
volatile bool irHold = false;
void irIsr() {
  uint32_t t = CYC, d = (t - irLast) / 48;
  irLast = t;
  if (irHold) return;
  if (d > 20000UL) irN = 0;                         // im lặng lâu: bắt đầu một khung mới
  else if (irN < IR_MAX) irBuf[irN++] = d;
}
// Mắt thu nghe lại chính mã vừa phát (tiếng dội). Lấy ra bỏ NGAY sau khi phát: để lại thì khi mạch bận Internet lâu,
// tiếng dội bị tưởng là remote gốc và trạng thái bật/tắt bị đảo ngược.
void irEcho() {
  acEchoWait = false;
  acQuiet = millis() + 100;
  if (!irOn) return;
  irHold = true;
  uint8_t r[nk::LEN];
  const bool any = irN > 60, good = any && nk::decode((const uint16_t*)irBuf, irN, r);
  irN = 0;
  irHold = false;
  acEcho = any ? 1 : 0;                             // còn dùng để biết LED có phát thật không
  if (any) acEchoEver = true;
  Serial.print("[MAY LANH] Da phat lenh, mat thu "); Serial.println(good ? "nghe lai ro" : any ? "nghe lai bi meo" : "KHONG nghe lai");
}
bool irqPin(int g) { return g == 2 || g == 3 || g == 8 || g == 12; }    // chân có ngắt phần cứng
bool rxPinOk(int g) { return idxOf(g) >= 0 && g != AC_GPIO; }
// Chân không có ngắt (A0…): bộ định thời đọc chân mỗi 50 micro giây
FspTimer irTimer;
volatile bool irLvl = true;
bool irTimerOn = false;
void irPoll(timer_callback_args_t*) { const bool v = digitalRead(cfg.rx); if (v != irLvl) { irLvl = v; irIsr(); } }
bool irTimerBegin() {
  uint8_t type;
  int8_t ch = FspTimer::get_available_timer(type);
  if (ch < 0) { FspTimer::force_use_of_pwm_reserved_timer(); ch = FspTimer::get_available_timer(type, true); }
  if (ch < 0) return false;
  irLvl = true;
  return irTimer.begin(TIMER_MODE_PERIODIC, type, ch, 20000.0f, 0.0f, irPoll) && irTimer.setup_overflow_irq() && irTimer.open() && irTimer.start();
}
void irBegin() {
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk; DWT->CYCCNT = 0; DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
  if (!acOn()) return;
  digitalWrite(cfg.tx, LOW); pinMode(cfg.tx, OUTPUT); digitalWrite(cfg.tx, LOW);
  if (!rxPinOk(cfg.rx)) return;
  pinMode(cfg.rx, INPUT_PULLUP); irN = 0;
  if (irqPin(cfg.rx)) { attachInterrupt(digitalPinToInterrupt(cfg.rx), irIsr, CHANGE); irOn = true; }
  else { irTimerOn = irOn = irTimerBegin(); if (!irOn) Serial.println("[LOI] Khong con bo dinh thoi cho mat thu"); }
}
void irEnd() { if (irTimerOn) { irTimer.stop(); irTimer.end(); } else if (irOn) detachInterrupt(digitalPinToInterrupt(cfg.rx)); irOn = irTimerOn = false; pinMode(cfg.tx, INPUT); }
uint32_t msNow() { return millis(); }
void msRest(uint32_t ms) { delay(ms); }

void acSend() {
  if (!cfg.acKnown) return;
  acSrc = "app";
  acSaveAt = millis() + 2000;
  ac.send();
  if (ac.pending()) { Serial.print("[MAY LANH] Cho "); Serial.print(ac.waitSec()); Serial.println(" giay roi moi gui lenh nguon"); }
  markState();
}
void acSetNoIr(bool on) {
  ac.sync(on);
  if (on_[AC_IDX] != on) { usageTick(); on_[AC_IDX] = on; if (tmrDur[AC_IDX] && tmrAct[AC_IDX] == on) tmrDur[AC_IDX] = 0; saveAt = millis() + 3000; runDirty = true; }
}
void acTask() {
  if (!acOn()) return;
  if (acLearn >= 0 && millis() - learnAt > 30000UL) { acLearn = -1; markState(); }
  if (acSaveAt && (int32_t)(millis() - acSaveAt) >= 0) { acSaveAt = 0; saveAt = millis(); runDirty = true; }
  if (ac.task()) markState();
  const bool quiet = (int32_t)(millis() - acQuiet) < 0;
  if (acEchoWait && !quiet) { acEchoWait = false; if (acEcho != 0) { acEcho = 0; markState(); } }
  if (!irOn || irN < 60 || CYC - irLast < 20000UL * 48) return;
  irHold = true;
  uint8_t r[nk::LEN];
  const uint16_t n = irN;
  const bool good = nk::decode((const uint16_t*)irBuf, n, r);
  irN = 0;
  irHold = false;
  if (quiet) { if (good && acEchoWait) { acEchoWait = false; acEchoEver = true; if (acEcho != 1) { acEcho = 1; markState(); } } return; }
  if (!good) { if (n > 80) { Serial.print("[MAY LANH] Nghe thay remote nhung khong phai ma Whirlpool/Nagakawa, so xung: "); Serial.println(n); } return; }
  hc::toHex(r, nk::LEN, acRaw);
  if (acLearn >= 0) { memcpy(cfg.swCode[acLearn], r, nk::LEN); cfg.swHas[acLearn] = 1; acSwLoad(); acLearn = -1; saveCfg(); Serial.println("[MAY LANH] Da hoc nut dao gio"); }
  if (!cfg.acKnown) { cfg.acKnown = 1; cfg.model = r[18] & 0x08 ? 2 : 1; ac.model = cfg.model; saveCfg(); Serial.println("[MAY LANH] Da nhan loai may: WHIRLPOOL_AC"); }
  ac.heard(r);
  acSetNoIr(ac.has.power);
  acSrc = "remote";
  acHeard = millis() | 1;
  acSaveAt = millis() + 2000;
  markState();
  Serial.print("[MAY LANH] Remote: "); Serial.print(ac.has.power ? "BAT " : "TAT "); Serial.print(ac.has.temp); Serial.print("C  ma: "); Serial.println(acRaw);
}
void acSwLoad() { for (uint8_t k = 0; k < 2; k++) { ac.swHas[k] = cfg.swHas[k]; memcpy(ac.swCode[k], cfg.swCode[k], nk::LEN); } }
void acLoad() {
  ac.fire = irFire; ac.rest = msRest; ac.minute = minuteNow; ac.clock = msNow;
  ac.model = cfg.model; ac.gap = cfg.gap;
  ac.want = {(run.on >> AC_IDX & 1) != 0, 1, 25, 0, false};
  if (run.ac[1] >= 16 && run.ac[1] <= 30) { ac.want.mode = run.ac[0] < 5 ? run.ac[0] : 1; ac.want.temp = run.ac[1]; ac.want.fan = run.ac[2] < 6 ? run.ac[2] : 0; ac.want.sw = run.ac[3]; }
  ac.has = ac.want;
  acSwLoad();
}

// ======================= JSON =======================
static const char* const MODES[] = {"auto", "cool", "heat", "dry", "fan"};
static const char* const FANS[] = {"auto", "min", "low", "med", "high", "max"};
int findIn(const char* const* l, int n, const String& s) { for (int i = 0; i < n; i++) if (s == l[i]) return i; return -1; }
#define KV(k, v) { s += ",\"" k "\":"; s += (v); }

String helloJson() {
  String s = "{\"ok\":true,\"hello\":1,\"name\":\"";
  esc(s, cfg.name);
  s += "\",\"fw\":\"" FW_VERSION "\",\"chip\":\"" CHIP_NAME "\",\"board\":\"" BOARD_ID "\",\"boardName\":\"" BOARD_NAME "\"";
  KV("now", (unsigned long)epochNow());
  KV("sta", wifiUp ? 1 : 0);
  s += ",\"ap\":0";
  KV("defpw", strcmp(cfg.pw, "htp12345") ? 0 : 1);
  s += ",\"auth\":\"hmac-pbkdf2-" AUTH_SALT "\"}";
  return s;
}
String statusJson() {
  String s;
  s.reserve(1800);
  struct tm t;
  const bool tok = localTime(t);
  char b[12] = "";
  if (tok) snprintf(b, sizeof(b), "%02d:%02d:%02d", t.tm_hour, t.tm_min, t.tm_sec);
  s += "{\"ok\":true,\"t\":\""; s += b; s += "\"";
  KV("tok", tok ? 1 : 0);
  if (tok) KV("wday", t.tm_wday);
  KV("up", (unsigned long)(millis() / 1000));
  s += ",\"heap\":0,\"chip\":\"" CHIP_NAME "\",\"board\":\"" BOARD_ID "\",\"wifi\":{\"sta\":"; s += wifiUp ? 1 : 0;
  s += ",\"ssid\":\""; esc(s, WIFI_SSID);
  s += "\",\"ip\":\""; if (wifiUp) s += ipTxt;
  s += "\""; KV("rssi", wifiUp ? rssiNow : 0);
  s += ",\"saved\":1,\"ap\":0,\"apSsid\":\"\",\"apIp\":\"\",\"apClients\":0,\"apPw\":0,\"try\":\"idle\",\"trySsid\":\"\",\"tryMsg\":\"\",\"host\":\"\"}";
  s += ",\"mqtt\":{\"en\":1,\"conn\":"; s += mqtt.connected() ? 1 : 0;
  s += "},\"rgb\":{\"mode\":\"status\",\"st\":\"off\",\"pat\":\"on\",\"kind\":\"none\",\"pin\":-1,\"r\":0,\"g\":0,\"b\":0,\"tr\":0,\"tg\":0,\"tb\":0,\"tbr\":0,\"standby\":-1,\"testLeft\":-1,\"lv\":10}";
  if (acOn()) {
    s += ",\"ac\":{\"p\":"; s += on_[AC_IDX] ? 1 : 0;
    s += ",\"m\":\""; s += MODES[ac.want.mode]; s += "\"";
    KV("t", (int)ac.want.temp);
    s += ",\"f\":\""; s += FANS[ac.want.fan]; s += "\"";
    KV("sw", ac.want.sw ? 1 : 0);
    s += ",\"pr\":\""; if (cfg.acKnown) s += "WHIRLPOOL_AC"; s += "\"";
    KV("ok", cfg.acKnown ? 1 : 0); KV("rx", irOn ? 1 : 0);
    s += ",\"src\":\""; s += acSrc; s += "\"";
    KV("w", (int)ac.waitSec()); KV("n", (unsigned long)acSent); KV("e", acEcho == 0 && !acEchoEver ? -1 : (int)acEcho); KV("gap", (int)ac.gap);
    KV("ago", acHeard ? (long)((millis() - acHeard) / 1000) : -1L); KV("lrn", (int)acLearn);
    KV("swl", (cfg.swHas[0] ? 1 : 0) + (cfg.swHas[1] ? 2 : 0));
    s += ",\"raw\":\""; s += acRaw; s += "\"}";
  }
  s += ",\"pins\":[";
  for (uint8_t i = 0; i < N_PIN; i++) {
    if (i) s += ',';
    s += "{\"g\":"; s += gpioOf(i);
    KV("on", on_[i] ? 1 : 0); KV("tm", tmrDur[i] ? (long)((tmrDur[i] - (millis() - tmrStart[i])) / 1000) : 0L); KV("ta", tmrAct[i] ? 1 : 0);
    s += '}';
  }
  s += "]}";
  return s;
}
String configJson() {
  String s;
  { unsigned n = 1250; for (uint8_t i = 0; i < N_PIN; i++) n += 72 + strlen(cfg.p[i].name) + strlen(cfg.p[i].voice); s.reserve(n); }
  s += "{\"ok\":true,\"name\":\""; esc(s, cfg.name);
  s += "\",\"fw\":\"" FW_VERSION "\",\"key\":\""; s += cfg.key; s += "\"";
  KV("restore", (int)cfg.restore);
  s += ",\"wake\":\""; esc(s, cfg.wake);
  s += "\",\"ledlv\":10,\"rgbPin\":-1,\"appurl\":\"" APP_URL "\",\"wsurl\":\"" MQTT_WSS "\"";
  KV("defpw", strcmp(cfg.pw, "htp12345") ? 0 : 1);
  s += ",\"lowtx\":0,\"odr\":0,\"kwh\":"; s += cfg.kwh[0] ? cfg.kwh : "0";
  s += ",\"apikey\":\"\",\"boardName\":\"" BOARD_NAME "\",\"host\":\"\",\"chip\":\"" CHIP_NAME "\",\"board\":\"" BOARD_ID "\"";
  s += ",\"chipInfo\":{\"chip\":\"" CHIP_NAME "\",\"model\":\"Renesas RA4M1\",\"rev\":0,\"flash\":262144,\"psram\":0,\"mhz\":48,\"mac\":\""; s += macTxt;
  s += "\"},\"boards\":[{\"id\":\"" BOARD_ID "\",\"name\":\"" BOARD_NAME "\",\"n\":"; s += (int)N_REAL;
  s += ",\"note\":\"Chân ra 5V. WiFi ghi trong config.h.\"}],\"mqtt\":{\"en\":1,\"host\":\"" MQTT_HOST "\",\"port\":"; s += (int)MQTT_PORT;
  s += ",\"user\":\"\",\"hasPass\":0,\"tls\":"; s += MQTT_TLS ? 1 : 0;
  s += "},\"pins\":[";
  for (uint8_t i = 0; i < N_PIN; i++) {
    const PinCfg& p = cfg.p[i];
    if (i) s += ',';
    s += "{\"g\":"; s += gpioOf(i);
    s += ",\"l\":\""; s += pinLabel(i);
    s += "\",\"n\":\""; esc(s, p.name);
    s += "\",\"v\":\""; esc(s, p.voice); s += "\"";
    KV("h", p.used ? 0 : 1); KV("lv", (int)p.lv);
    if (i == AC_IDX) s += ",\"ac\":1"; else if (acReserved(i)) s += ",\"r\":1";
    if (p.volt) KV("u", (int)p.volt);
    if (p.dw) { s += ",\"w\":"; s += (unsigned long)(p.dw / 10); if (p.dw % 10) { s += '.'; s += (unsigned long)(p.dw % 10); } }
    s += '}';
  }
  s += "],\"ac\":{\"tx\":"; s += (int)cfg.tx;
  KV("rx", (int)cfg.rx);
  KV("dtx", AC_TX_PIN); KV("drx", AC_RX_PIN);
  s += ",\"prs\":[\"WHIRLPOOL_AC\"],\"pr\":\""; if (cfg.acKnown) s += "WHIRLPOOL_AC"; s += "\"";
  KV("model", (int)cfg.model); KV("run", acOn() ? 1 : 0); KV("gap", (int)ac.gap);
  s += "}}";
  return s;
}
String schedJson() {
  String s = "{\"ok\":true,\"max\":";
  s += MAX_SCHED;
  s += ",\"list\":[";
  for (uint8_t i = 0; i < cfg.nSch; i++) {
    const Sched& x = cfg.sch[i];
    if (i) s += ',';
    s += "{\"id\":"; s += i;
    KV("en", (int)x.en); KV("g", (int)x.gpio); KV("v", (int)x.act); KV("hh", (int)x.hh); KV("mm", (int)x.mm); KV("d", (int)x.days);
    s += '}';
  }
  s += "]}";
  return s;
}
String usageJson() {
  usageTick();
  String s = "{\"ok\":true,\"day\":";
  s += (unsigned long)run.day;
  s += ",\"list\":[";
  bool first = true;
  for (uint8_t i = 0; i < N_PIN; i++) {
    if (!cfg.p[i].used) continue;
    if (!first) s += ',';
    first = false;
    s += "{\"g\":"; s += gpioOf(i);
    KV("d", (unsigned long)run.use[i][0]); KV("m", (unsigned long)run.use[i][1]); KV("p", (unsigned long)run.use[i][2]); KV("t", (unsigned long)run.use[i][3]);
    s += '}';
  }
  s += "]}";
  return s;
}
// "9.5", 1 → 95. Sai định dạng: -1
long fixed(const String& s, uint8_t dec) {
  long v = 0; int frac = -1;
  for (unsigned i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '.' && frac < 0) { frac = 0; continue; }
    if (c < '0' || c > '9' || v > 20000000L) return -1;
    if (frac >= 0 && frac++ >= dec) continue;
    v = v * 10 + (c - '0');
  }
  for (int k = frac < 0 ? 0 : min(frac, (int)dec); k < dec; k++) v *= 10;
  return v;
}

// ======================= BẢO MẬT =======================
String unseal(const String& hexs, const char* label, const String& nonce) {   // mật khẩu mới do app mã hoá
  size_t n = min((size_t)(hexs.length() / 2), (size_t)96);
  uint8_t buf[97];
  for (size_t i = 0; i < n; i++) { int a = hexVal(hexs[2 * i]), b = hexVal(hexs[2 * i + 1]); buf[i] = a < 0 || b < 0 ? 0 : a * 16 + b; }
  for (size_t k = 0; k * 32 < n; k++) {
    String l = String(label) + "|" + nonce + "|" + (unsigned)k;
    uint8_t ks[32];
    authH.mac((const uint8_t*)l.c_str(), l.length(), ks);
    for (size_t j = 0; j < 32 && k * 32 + j < n; j++) buf[k * 32 + j] ^= ks[j];
  }
  buf[n] = 0;
  return String((const char*)buf);
}
// Lệnh có chữ ký "...&ts=..&n=..&sig=<hmac>". Trả về "" nếu hợp lệ
String auth(const String& raw, Args& a) {
  int p = raw.lastIndexOf("&sig=");
  String msg = p >= 0 ? raw.substring(0, p) : raw;
  parseQuery(msg, a);
  if (p < 0) return a.get("a") == "hello" ? String("") : errJson("auth", "Cần đăng nhập");
  if (lockAt && millis() - lockAt < 60000UL) { String s = "{\"ok\":false,\"err\":\"locked\",\"wait\":"; s += 60 - (millis() - lockAt) / 1000; s += ",\"msg\":\"Nhập sai nhiều lần, chờ 1 phút rồi thử lại\"}"; return s; }
  lockAt = 0;
  uint8_t m[32]; char hx[65];
  authH.mac((const uint8_t*)msg.c_str(), msg.length(), m);
  hc::toHex(m, 32, hx);
  if (raw.length() - (p + 5) != 64 || !hc::eq(raw.c_str() + p + 5, hx, 64)) {
    if (millis() - failAt > 60000UL) { failAt = millis(); fails = 0; }
    if (++fails >= 8) { fails = 0; lockAt = millis() | 1; }
    return errJson("auth", "Sai mật khẩu");
  }
  const uint32_t now = epochNow();
  const long ts = a.num("ts");
  if (now && (ts > (long)now + 300 || ts < (long)now - 300)) { String s = "{\"ok\":false,\"err\":\"time\",\"now\":"; s += (unsigned long)now; s += ",\"msg\":\"Lệch giờ\"}"; return s; }
  String n = a.get("n");
  if (n.length() < 6) return errJson("auth", "Thiếu mã lệnh");
  for (uint8_t i = 0; i < NONCE_RING; i++) if (nonces[i] == n) return errJson("replay", "Lệnh này đã dùng rồi");
  nonces[nonceIdx] = n;
  nonceIdx = (nonceIdx + 1) % NONCE_RING;
  return "";
}

// ======================= XỬ LÝ LỆNH =======================
static const char NOIR[] = "Chưa biết loại máy lạnh: bấm remote gốc 1 lần gần mắt thu, hoặc chọn loại máy trong phần sửa thiết bị";
String acCmd(const Args& a) {
  if (!acOn()) return errJson("noac", "Mạch này chưa thêm máy lạnh");
  if (a.has("mode")) { int m = findIn(MODES, 5, a.get("mode")); if (m < 0) return errJson("bad", "Chế độ không hợp lệ"); ac.want.mode = m; }
  if (a.has("fan")) { int f = findIn(FANS, 6, a.get("fan")); if (f < 0) return errJson("bad", "Tốc độ quạt không hợp lệ"); ac.want.fan = f; }
  if (a.has("t")) ac.want.temp = constrain(a.num("t", 25), 16L, 30L);
  if (a.has("d")) ac.want.temp = constrain((long)ac.want.temp + a.num("d"), 16L, 30L);
  if (a.has("sw")) ac.want.sw = a.get("sw") == "1";
  String pv = a.get("p");
  int p = pv == "1" ? 1 : pv == "0" ? 0 : pv == "t" ? !on_[AC_IDX] : -1;
  if (a.get("sync") == "1") {                       // chỉ sửa trạng thái cho khớp máy thật, không phát hồng ngoại
    if (p >= 0) acSetNoIr(p);
    ac.has = ac.want; acSrc = "sync"; acSaveAt = millis() + 2000; markState();
    return statusJson();
  }
  if ((pv == "r" || p >= 0 || on_[AC_IDX]) && !cfg.acKnown) return errJson("noir", NOIR);
  if (pv == "r") { if (!ac.pending()) { ac.has = ac.want; ac.has.power = !ac.want.power; acSend(); } }   // máy lạnh lỡ lệnh: gửi lại lệnh nguồn
  else if (p >= 0 && p != on_[AC_IDX]) setPin(AC_IDX, p);
  else if (on_[AC_IDX]) { ac.want.power = true; acSend(); }
  else acSaveAt = millis() + 2000;
  markState();
  return statusJson();
}
String acSetup(const Args& a) {
  if (a.has("tx") || a.has("rx")) {
    int tx = a.num("tx", cfg.tx), rx = a.num("rx", cfg.rx);
    if (idxOf(tx) < 0 || tx == AC_GPIO) return errJson("bad", "Chân phát IR không hợp lệ");
    if (rx >= 0 && !rxPinOk(rx)) return errJson("bad", "Chân mắt thu không hợp lệ");
    if (tx == rx) return errJson("bad", "Chân phát và chân thu phải khác nhau");
    for (uint8_t i = 0; i < N_REAL; i++) if (cfg.p[i].used && (PIN_LIST[i] == tx || PIN_LIST[i] == rx)) return errJson("bad", "Chân này đang dùng cho thiết bị khác");
    irEnd(); cfg.tx = tx; cfg.rx = rx; irBegin();
  }
  if (a.has("pr")) {
    String pr = a.get("pr");
    if (pr == "auto" || !pr.length()) cfg.acKnown = 0;
    else if (pr == "WHIRLPOOL_AC") cfg.acKnown = 1;
    else return errJson("bad", "UNO R4 chỉ điều khiển được máy lạnh mã Whirlpool (Nagakawa, Whirlpool). Hãng khác dùng mạch ESP8266 hoặc ESP32");
  }
  if (a.has("model")) cfg.model = ac.model = a.num("model") == 1 ? 1 : 2;
  if (a.has("gap")) cfg.gap = ac.gap = constrain(a.num("gap", 8), 0L, 60L);
  saveCfg(); markState();
  return configJson();
}
String pinCfg(const Args& a) {
  int i = idxOf(a.num("gpio", -1));
  if (i < 0) return errJson("gpio", "Chân không hợp lệ");
  PinCfg& p = cfg.p[i];
  if (a.has("hidden")) {
    const bool h = a.get("hidden") == "1";
    if (!h && acReserved(i)) return errJson("bad", "Chân này đang dùng cho máy lạnh (hồng ngoại)");
    if (!h && i == AC_IDX && !p.used)
      for (uint8_t j = 0; j < N_REAL; j++) if (cfg.p[j].used && (PIN_LIST[j] == cfg.tx || PIN_LIST[j] == cfg.rx)) return errJson("bad", "Chân hồng ngoại đang dùng cho thiết bị khác, hãy chọn chân khác");
    if (h && p.used) {                              // xoá thiết bị: tắt chân, xoá tên, hẹn giờ, lịch
      if (i == AC_IDX) { acSetNoIr(false); irEnd(); } else setPin(i, false);
      tmrDur[i] = 0;
      resetPin(i);
      memset(run.use[i], 0, sizeof(run.use[i]));
      uint8_t k = 0;
      for (uint8_t x = 0; x < cfg.nSch; x++) if (cfg.sch[x].gpio != gpioOf(i)) cfg.sch[k++] = cfg.sch[x];
      cfg.nSch = k;
      saveRun();
    }
    const bool fresh = !h && !p.used;
    p.used = !h;
    if (i == AC_IDX) { if (fresh) irBegin(); } else applyPin(i);
  }
  if (a.has("name")) { put(p.name, sizeof(p.name), a.get("name")); if (!p.name[0]) put(p.name, sizeof(p.name), pinLabel(i)); }
  long nu = a.has("u") ? fixed(a.get("u"), 0) : 0, nw = a.has("w") ? fixed(a.get("w"), 1) : 0;
  if (nu < 0 || nu > 1000 || nw < 0 || nw > 500000) return errJson("bad", "Điện áp hoặc công suất không hợp lệ");
  if (a.has("u")) p.volt = nu;
  if (a.has("w")) p.dw = nw;
  if (a.has("from")) {                              // chuyển chân: mang theo số giờ đã dùng
    int j = idxOf(a.num("from", -1));
    if (j >= 0 && j != i) { usageTick(); memcpy(run.use[i], run.use[j], sizeof(run.use[i])); memset(run.use[j], 0, sizeof(run.use[j])); saveRun(); }
  }
  if (a.has("voice")) put(p.voice, sizeof(p.voice), a.get("voice"));
  if (a.has("lv") && p.used && i != AC_IDX) { p.lv = constrain(a.num("lv"), 0L, 2L); applyPin(i); }
  saveCfg(); markState();
  return configJson();
}
String handleCmd(const Args& a) {
  String act = a.get("a", "status");
  if (act == "hello") return helloJson();
  if (act == "status") return statusJson();
  if (act == "config") return configJson();
  if (act == "set") {
    int i = idxOf(a.num("gpio", -1));
    if (i < 0) return errJson("gpio", "Chân không hợp lệ");
    if (i == AC_IDX && !cfg.acKnown) return errJson("noir", NOIR);
    String v = a.get("v");
    setPin(i, v == "t" ? !on_[i] : v == "1" || v == "on");
    return statusJson();
  }
  if (act == "all") {
    const bool on = a.get("v") == "1" || a.get("v") == "on";
    for (uint8_t i = 0; i < N_PIN; i++) if (cfg.p[i].used && !(on && i == AC_IDX)) setPin(i, on);   // "Bật hết" không bật máy lạnh, "Tắt hết" có tắt
    return statusJson();
  }
  if (act == "timer") {
    int i = idxOf(a.num("gpio", -1));
    if (i < 0) return errJson("gpio", "Chân không hợp lệ");
    long sec = constrain(a.has("sec") ? a.num("sec") : a.num("min") * 60, 0L, 604800L);
    tmrStart[i] = millis(); tmrDur[i] = (uint32_t)sec * 1000UL; tmrAct[i] = a.get("v") == "1";
    markState();
    return statusJson();
  }
  if (act == "ac") return acCmd(a);
  if (act == "accfg") return acSetup(a);
  if (act == "aclearn") {
    if (!acOn()) return errJson("noac", "Mạch này chưa thêm máy lạnh");
    String v = a.get("sw");
    if (v == "del") { cfg.swHas[0] = cfg.swHas[1] = 0; acSwLoad(); saveCfg(); acLearn = -1; }
    else if (v == "1" || v == "0") { if (!irOn) return errJson("norx", "Mạch chưa có mắt thu nên không học được"); acLearn = v == "1"; learnAt = millis(); }
    else acLearn = -1;
    markState();
    return statusJson();
  }
  if (act == "pincfg") return pinCfg(a);
  if (act == "usage") return usageJson();
  if (act == "usage_reset") {
    int i = idxOf(a.num("gpio", -1));
    if (i < 0) return errJson("gpio", "Chân không hợp lệ");
    usageTick(); memset(run.use[i], 0, sizeof(run.use[i])); saveRun();
    return usageJson();
  }
  if (act == "sched_list") return schedJson();
  if (act == "sched_add") {
    long g = a.num("gpio", -1), hh = a.num("hh", -1), mm = a.num("mm", -1), d = a.num("d", 127), id = a.num("id", -1);
    if (idxOf(g) < 0 || hh < 0 || hh > 23 || mm < 0 || mm > 59 || d <= 0 || d > 127) return errJson("bad", "Dữ liệu lịch không hợp lệ");
    if (id < 0 || id >= cfg.nSch) { if (cfg.nSch >= MAX_SCHED) return errJson("full", "Đã đủ số lịch tối đa"); id = cfg.nSch++; }
    cfg.sch[id] = {1, (uint8_t)g, (uint8_t)(a.get("v") == "1"), (uint8_t)hh, (uint8_t)mm, (uint8_t)d};
    saveCfg(); schedKey = -1;
    return schedJson();
  }
  if (act == "sched_del" || act == "sched_en") {
    long id = a.num("id", -1);
    if (id < 0 || id >= cfg.nSch) return errJson("bad", "Không tìm thấy lịch");
    if (act == "sched_del") { for (long k = id; k < cfg.nSch - 1; k++) cfg.sch[k] = cfg.sch[k + 1]; cfg.nSch--; }
    else cfg.sch[id].en = a.get("en") == "1";
    saveCfg();
    return schedJson();
  }
  if (act == "settings") {
    if (a.has("kwh")) { long k = fixed(a.get("kwh"), 2); if (k < 0 || k > 10000000L) return errJson("bad", "Giá điện không hợp lệ"); char b[14]; snprintf(b, sizeof(b), k % 100 ? "%ld.%02ld" : "%ld", k / 100, k % 100); strcpy(cfg.kwh, b); }
    if (a.has("name")) { put(cfg.name, sizeof(cfg.name), a.get("name")); if (!cfg.name[0]) strcpy(cfg.name, "UNO R4"); }
    if (a.has("restore")) cfg.restore = a.get("restore") == "1";
    if (a.has("wake")) put(cfg.wake, sizeof(cfg.wake), a.get("wake"));
    saveCfg(); markState();
    return configJson();
  }
  if (act == "passwd") {
    String np = a.has("new_x") ? unseal(a.get("new_x"), "new", a.get("n")) : a.get("new");
    if (np.length() < 8 || np.length() > 64) return errJson("bad", "Mật khẩu mới phải từ 8 đến 64 ký tự");
    strcpy(newPw, np.c_str());
    pwAt = millis() | 1;                            // trả lời xong mới đổi khoá
    return "{\"ok\":true}";
  }
  if (act == "rgb") return "{\"ok\":true}";
  return errJson("unknown", "Arduino UNO R4 không có chức năng này");
}

// ======================= MQTT =======================
void sign(const String& pre, const String& body, char* hx) {
  hc::Sha256 h = authH.in;
  h.update((const uint8_t*)pre.c_str(), pre.length());
  h.update((const uint8_t*)body.c_str(), body.length());
  uint8_t m[32];
  h.final(m);
  hc::Sha256 o = authH.out;
  o.update(m, 32); o.final(m);
  hc::toHex(m, 32, hx);
}
// Gom dữ liệu thành từng khúc NET_CHUNK byte rồi gửi lần lượt, không cần bộ đệm lớn
struct Out {
  Client& c;
  bool ok = true;
  unsigned n = 0;
  static uint8_t b[NET_CHUNK];
  Out(Client& x) : c(x) {}
  void add(const void* d, unsigned len) {
    const uint8_t* p = (const uint8_t*)d;
    while (len && ok) {
      unsigned k = min(len, (unsigned)sizeof(b) - n);
      memcpy(b + n, p, k); n += k; p += k; len -= k;
      if (n == sizeof(b)) flush();
    }
  }
  void add(const String& s) { add(s.c_str(), s.length()); }
  void add(uint8_t x) { add(&x, 1); }
  void flush() { if (n && ok) ok = c.write(b, n) == n; n = 0; }
};
uint8_t Out::b[NET_CHUNK];
// Gửi tin MQTT "chữ ký|nội dung"
bool send(const char* leaf, const String& pre, const String& body, bool keep) {
  char hx[66];
  sign(pre, body, hx);
  hx[64] = '|'; hx[65] = 0;
  String t = String("htpphuc/") + cfg.key + leaf;
  if (!mqtt.connected()) return false;
  uint32_t len = 2 + t.length() + 65 + pre.length() + body.length();
  Out o(net);
  o.add((uint8_t)(keep ? 0x31 : 0x30));             // PUBLISH, QoS 0
  do { uint8_t x = len % 128; len /= 128; o.add((uint8_t)(len ? x | 0x80 : x)); } while (len);
  o.add((uint8_t)(t.length() >> 8)); o.add((uint8_t)t.length());
  o.add(t); o.add(hx, 65); o.add(pre); o.add(body);
  o.flush();
  const bool ok = o.ok;
  if (!ok) net.stop();                              // gói tin gửi dở: bỏ kết nối, nối lại cho sạch
  return ok;
}
void onMqtt(char*, byte* data, unsigned len) {
  String raw;
  raw.reserve(len + 1);
  for (unsigned i = 0; i < len; i++) raw += (char)data[i];
  const uint32_t t0 = millis();
  Args a;
  String r = auth(raw, a);
  raw = String();
  if (!r.length()) r = handleCmd(a);
  String id = a.get("id"), pre;
  if (id.length()) { pre = "{\"id\":\""; esc(pre, id.c_str()); pre += "\","; r.remove(0, 1); }
  const bool ok = send("/resp", pre, r, false);
  Serial.print("[APP] Lenh "); Serial.print(a.get("a", "?")); Serial.print(", tra loi "); Serial.print(r.length()); Serial.print(" byte, ");
  Serial.print(millis() - t0); Serial.println(ok ? " ms, da gui" : " ms, GUI LOI");
}
void mqttTask() {
  if (!wifiUp) return;
  const uint32_t now = millis();
  if (!mqtt.connected()) {
    if (lastTry && now - lastTry < tryBack) return;
    char id[32];
    snprintf(id, sizeof(id), "htpphuc-%s-%04lx", cfg.key, random(65536));
    String w = String("htpphuc/") + cfg.key + "/online";
    const bool ok = mqtt.connect(id, strlen(MQTT_USER) ? MQTT_USER : nullptr, strlen(MQTT_USER) ? MQTT_PASS : nullptr, w.c_str(), 0, true, "0");
    lastTry = millis() | 1;
    if (!ok) { tryBack = tryBack >= 40000 ? 60000 : tryBack * 2; Serial.print("[MQTT] Chua ket noi duoc, ma loi "); Serial.println(mqtt.state()); return; }
    tryBack = 5000;
    mqtt.subscribe((String("htpphuc/") + cfg.key + "/cmd").c_str());
    mqtt.publish(w.c_str(), "1", true);
    Serial.println("[MQTT] Da ket noi, dieu khien duoc tu xa");
    markState();
    return;
  }
  mqtt.loop();
  if (now - lastPub > 60000UL) statePending = true;
  if (statePending && now - lastPub > 250) { statePending = false; lastPub = now; send("/state", "", statusJson(), true); }
}

// ======================= WEB TRONG NHÀ (app Trọng Phúc Talk gọi thẳng) =======================
void webTask() {
  static uint32_t ask = 0;
  if (!serverOn || millis() - ask < 40) return;
  ask = millis();
  WiFiClient c = server.available();
  if (!c) return;
  String req;
  req.reserve(700);
  int head = -1, want = 0;
  const uint32_t t0 = millis();
  while (millis() - t0 < 2000) {
    int n = c.available();
    if (n <= 0) { if (!c.connected() || (!req.length() && millis() - t0 > 400)) break; delay(2); continue; }
    uint8_t b[128];
    n = c.read(b, min(n, (int)sizeof(b)));
    for (int i = 0; i < n && req.length() < CMD_MAX + 600; i++) req += (char)b[i];
    if (head < 0) {
      head = req.indexOf("\r\n\r\n");
      if (head >= 0) { String h = req.substring(0, head); h.toLowerCase(); int p = h.indexOf("content-length:"); want = p < 0 ? 0 : h.substring(p + 15).toInt(); if (want > CMD_MAX) break; }
    }
    if (head >= 0 && (int)req.length() >= head + 4 + want) break;
  }
  String r, type = "application/json; charset=utf-8";
  if (head >= 0 && req.startsWith("POST /api")) {
    String body = req.substring(head + 4);
    req = String();
    Args a;
    r = auth(body, a);
    if (!r.length() && a.has("k") && a.get("k") != cfg.key) r = errJson("board", "Địa chỉ này là mạch khác");
    if (!r.length()) r = handleCmd(a);
  } else {
    type = "text/html; charset=utf-8";
    r = "<!doctype html><meta name=viewport content='width=device-width'><body style='font:18px sans-serif;background:#1b2352;color:#fff;padding:32px'><h2>Trọng Phúc Smart, Arduino UNO R4</h2><p>Mạch đang chạy. Mở app để điều khiển:</p><p><a style='color:#ffb84d' href='" APP_URL "'>" APP_URL "</a></p>";
  }
  String h = "HTTP/1.1 200 OK\r\nContent-Type: " + type + "\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: " + r.length() + "\r\n\r\n";
  Out o(c);
  o.add(h); o.add(r); o.flush();
  c.flush();
  c.stop();
}

// ======================= WIFI, GIỜ, HẸN GIỜ =======================
void inLink() {
  Serial.println("\n==================================================");
  Serial.println("MO LINK NAY TREN DIEN THOAI DE THEM MACH VAO APP:");
  Serial.print(APP_URL "#k="); Serial.print(cfg.key);
  if (strcmp(MQTT_WSS, "wss://broker.emqx.io:8084/mqtt")) Serial.print("&w=" MQTT_WSS);
  Serial.println();
  Serial.print("Ma thiet bi (app): "); Serial.println(cfg.key);
  Serial.println("==================================================\n");
}
void wifiTask() {
  static uint32_t look = 0;
  const uint32_t now = millis();
  if (now - look < 1000 && look) return;
  look = now | 1;
  static uint32_t rssiAt = 0;
  const bool st = WiFi.status() == WL_CONNECTED;
  bool up = st && wifiUp;
  if (st && !wifiUp) { const IPAddress ip = WiFi.localIP(); up = ip != IPAddress(0, 0, 0, 0); snprintf(ipTxt, sizeof(ipTxt), "%d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]); rssiAt = 0; }
  if (up && (!rssiAt || now - rssiAt > 30000UL)) { rssiAt = now | 1; rssiNow = WiFi.RSSI(); }
  if (up != wifiUp) {
    wifiUp = up;
    digitalWrite(LED_BUILTIN, up);
    if (up) {
      Serial.print("[WIFI] Da vao WiFi, dia chi "); Serial.print(ipTxt); Serial.print(", song "); Serial.print(rssiNow); Serial.println(" dBm");
      inLink();
      if (!serverOn) { server.begin(); serverOn = true; }
      ntpTry = 0; lastTry = 0; tryBack = 5000;
      markState();
    } else Serial.println("[WIFI] Mat WiFi, dang noi lai...");
  }
  if (!up && (!wifiTry || now - wifiTry > 20000UL)) {
    digitalWrite(LED_BUILTIN, LOW);
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    wifiTry = millis() | 1;
  }
}
// Giờ Internet: tự hỏi máy chủ giờ bằng UDP. KHÔNG dùng WiFi.getTime(): chip WiFi bản 0.4.1 trở xuống
// chưa có lệnh đó, mỗi lần gọi mạch đứng im 10 giây nên app báo "không phản hồi"
WiFiUDP udp;
void ntpTask() {
  static uint32_t sent = 0, look = 0;
  static uint8_t miss = 0;
  static bool open_ = false;
  if (!wifiUp) { sent = 0; return; }
  const uint32_t now = millis();
  uint8_t b[48] = {0};
  if (!sent) {
    if (!mqtt.connected() && !epBase && now < 30000UL) return;      // vào app trước, lấy giờ sau
    if (ntpTry && now - ntpTry < (epBase ? 3600000UL : miss > 5 ? 300000UL : 15000UL)) return;
    ntpTry = now | 1;
    if (!open_) open_ = udp.begin(2390);
    if (!open_) { miss++; return; }
    b[0] = 0x23;                                    // hỏi giờ, NTP bản 4
    if (udp.beginPacket(miss & 1 ? "time.google.com" : "pool.ntp.org", 123) && udp.write(b, 48) == 48 && udp.endPacket()) { sent = millis() | 1; look = millis(); }
    else miss++;
    return;
  }
  if (now - look < 100) return;
  look = now;
  if (udp.parsePacket() >= 48 && udp.read(b, 48) == 48) {
    const uint32_t e = ((uint32_t)b[40] << 24 | (uint32_t)b[41] << 16 | (uint32_t)b[42] << 8 | b[43]) - 2208988800UL;
    if ((b[0] & 7) == 4 && b[1] && e > 1700000000UL) {
      if (!epBase) { Serial.println("[GIO] Da co gio Internet"); markState(); }
      epBase = e; epAt = millis(); sent = 0; miss = 0;
      return;
    }
  }
  if (now - sent > 3000UL) { sent = 0; if (miss < 200) miss++; }
}
void clockTask() {
  static uint32_t last = 0;
  const uint32_t now = millis();
  if (now - last < 500) return;
  last = now;
  if (now - useLast >= 1000) usageTick();
  for (uint8_t i = 0; i < N_PIN; i++) if (tmrDur[i] && now - tmrStart[i] >= tmrDur[i]) { tmrDur[i] = 0; setPin(i, tmrAct[i], true); }
  struct tm t;
  if (localTime(t)) {
    const int32_t key = t.tm_yday * 1440L + t.tm_hour * 60 + t.tm_min;
    if (key != schedKey) {
      schedKey = key;
      for (uint8_t s = 0; s < cfg.nSch; s++) {
        const Sched& x = cfg.sch[s];
        int i = idxOf(x.gpio);
        if (x.en && (x.days >> t.tm_wday & 1) && x.hh == t.tm_hour && x.mm == t.tm_min && i >= 0 && cfg.p[i].used) setPin(i, x.act);
      }
    }
  }
  if ((saveAt && (int32_t)(now - saveAt) >= 0 && runDirty) || (useDirty && now - useSaved > 900000UL)) { saveAt = 0; saveRun(); }
  if (pwAt && now - pwAt > 600) { pwAt = 0; strcpy(cfg.pw, newPw); saveCfg(); applyPassword(cfg.pw); markState(); Serial.println("[BAO MAT] Da doi mat khau thiet bi"); }
}

// ======================= SETUP / LOOP =======================
void setup() {
#if defined(R_MPU_SPMON)
  R_MPU_SPMON->SP[0].CTL = 0;                       // ngăn xếp mặc định chỉ 1 KB, tính chữ ký cần nhiều hơn: cho phép dùng lấn sang vùng nhớ trống phía dưới
#endif
  Serial.begin(115200);
  for (uint32_t t = millis(); !Serial && millis() - t < 1500;) { }
  Serial.println("\n===== Trong Phuc Smart v" FW_VERSION " - " BOARD_NAME " =====");
  pinMode(LED_BUILTIN, OUTPUT);
  randomSeed(analogRead(A5) * 7919UL + micros());
  loadRun();
  { uint8_t m[6] = {0}; WiFi.macAddress(m); snprintf(macTxt, sizeof(macTxt), "%02X:%02X:%02X:%02X:%02X:%02X", m[5], m[4], m[3], m[2], m[1], m[0]); uint32_t s = micros(); for (uint8_t i = 0; i < 6; i++) s = s * 131 + m[i]; for (uint8_t i = 0; i < 32; i++) s = s * 33 + analogRead(A5) + micros(); randomSeed(s); }
  loadCfg();
  applyPassword(cfg.pw);
  for (uint8_t i = 0; i < N_PIN; i++) { on_[i] = cfg.p[i].used && (run.on >> i & 1) && (cfg.restore || i == AC_IDX); if (cfg.p[i].used) applyPin(i); }
  acLoad();
  irBegin();
  useLast = useSaved = millis();
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setBufferSize(CMD_MAX);
  mqtt.setKeepAlive(30);
  mqtt.setSocketTimeout(5);
  mqtt.setCallback(onMqtt);
  WiFi.setTimeout(8000);
  if (WiFi.status() == WL_NO_MODULE) Serial.println("[LOI] Khong thay mach WiFi tren UNO R4");
  Serial.print("Ma thiet bi (app): "); Serial.println(cfg.key);
  if (!strcmp(cfg.pw, "htp12345")) Serial.println("[CANH BAO] Dang dung mat khau mac dinh htp12345, hay doi trong config.h");
}
void loop() {
  wifiTask();
  webTask();
  mqttTask();
  ntpTask();
  clockTask();
  acTask();
  if (Serial.available()) { while (Serial.available()) Serial.read(); inLink(); }   // gõ phím bất kỳ rồi Enter: in lại link
}
