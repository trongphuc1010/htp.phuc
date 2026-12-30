/*********************************************************************
 *  htp.phuc – Bộ điều khiển đèn / thiết bị thông minh
 *  Ý tưởng & phát triển: htp.phuc
 *
 *  Một bộ code chạy cho: ESP32-S3 · ESP32 · ESP32-C3 · ESP8266
 *  (tự nhận chip khi biên dịch, chọn phiên bản bo trên web của mạch)
 *
 *  - Bật/tắt các chân digital an toàn (mức LOW = BẬT)
 *  - Web trên mạch + app điện thoại (PWA) qua MQTT: điều khiển ở mọi nơi
 *  - Lệnh giọng nói tiếng Việt: "hey bật đèn phòng khách"
 *  - Cài WiFi bằng điện thoại: mạch phát WiFi "htp.phuc-XXXX" + captive portal
 *  - Đèn báo (độ sáng thấp):
 *      LED RGB : ĐỎ chưa kết nối | VÀNG đang cài WiFi | XANH đã kết nối
 *      LED đơn : nháy chậm        | nháy nhanh         | sáng
 *      Đã kết nối 10 phút -> tự TẮT để tiết kiệm điện
 *  - Hẹn giờ đếm ngược + lịch hằng ngày (giờ Việt Nam, NTP)
 *  - Đếm thời gian BẬT của từng thiết bị (hôm nay / tháng / tổng) để app tính tiền điện
 *
 *  - Bảo mật: mọi lệnh phải có chữ ký từ MẬT KHẨU THIẾT BỊ (config.h),
 *    nhà khác không điều khiển được dù dùng chung máy chủ MQTT
 *
 *  Thư viện cần cài: PubSubClient (Nick O'Leary)
 *  Cài đặt nạp cho từng loại mạch: xem HUONG_DAN.md hoặc trang
 *  "Thêm mạch mới" trong app htp.phuc.
 *********************************************************************/
#include <Arduino.h>
#include "config.h"

#if defined(ESP8266)
  #include <ESP8266WiFi.h>
  #include <ESP8266WebServer.h>
  #include <ESP8266mDNS.h>
  #include <LittleFS.h>
  typedef ESP8266WebServer WebServerT;
  #define HTP_CHIP "ESP8266"
  #define HTP_RANDOM() (ESP.random())
  #define HTP_AUTH_OPEN ENC_TYPE_NONE
  #define HTP_MQTT_BUF 4096
#elif defined(ESP32)
  #include <WiFi.h>
  #include <WebServer.h>
  #include <ESPmDNS.h>
  #include <Preferences.h>
  #include "driver/gpio.h"
  #include "esp_wifi.h"
  typedef WebServer WebServerT;
  #if CONFIG_IDF_TARGET_ESP32S3
    #define HTP_CHIP "ESP32-S3"
  #elif CONFIG_IDF_TARGET_ESP32C3
    #define HTP_CHIP "ESP32-C3"
  #elif CONFIG_IDF_TARGET_ESP32
    #define HTP_CHIP "ESP32"
  #else
    #error "htp.phuc hiện hỗ trợ ESP32, ESP32-S3, ESP32-C3 và ESP8266"
  #endif
  #define HTP_RANDOM() (esp_random())
  #define HTP_AUTH_OPEN WIFI_AUTH_OPEN
  #define HTP_MQTT_BUF 8192
  #if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR < 3
    #define rgbLedWrite neopixelWrite   // tương thích core 2.x
  #endif
#else
  #error "htp.phuc chỉ chạy trên ESP32 hoặc ESP8266"
#endif

// ---------- MÁY LẠNH HỒNG NGOẠI (từ firmware 2.6.0) ----------
// Cần thư viện IRremoteESP8266 (crankyoldgit) bản 2.9.0 trở lên: Arduino IDE → Library Manager.
// Không dùng máy lạnh và không muốn cài thư viện: đặt #define HTP_AC 0 trong config.h
// ESP8266: bộ board esp8266 bản 3.1.2 có lỗi "dangerous relocation: j: cannot encode" khi code lớn
// (lỗi của bộ board, đã sửa nhưng chưa ra bản mới) → máy lạnh trên ESP8266 cần esp8266 bản 3.1.1.
#if defined(ESP8266)
  #include <core_version.h>
  #if defined(ARDUINO_ESP8266_MAJOR) && ARDUINO_ESP8266_MAJOR == 3 && ARDUINO_ESP8266_MINOR == 1 && ARDUINO_ESP8266_REVISION == 2
    #define HTP_ESP8266_312 1
  #endif
#endif
#ifndef HTP_AC
  #if defined(HTP_ESP8266_312)
    #define HTP_AC 0
    #warning "May lanh (IR) dang TAT: esp8266 3.1.2 khong bien dich duoc code lon. Muon dung may lanh: Boards Manager -> esp8266 -> chon ban 3.1.1"
  #else
    #define HTP_AC 1
  #endif
#elif HTP_AC && defined(HTP_ESP8266_312)
  #error "May lanh tren ESP8266 can bo board esp8266 ban 3.1.1: Tools -> Board -> Boards Manager -> go esp8266 -> chon 3.1.1 -> Install (hoac dat #define HTP_AC 0 trong config.h)"
#endif
#define AC_GPIO 60   // "chân ảo" của máy lạnh trong danh sách thiết bị (không phải chân thật)
#if HTP_AC
  #include <IRremoteESP8266.h>
  #include <IRrecv.h>
  #include <IRac.h>
  #include <IRutils.h>
  #include <ir_Whirlpool.h>
#endif

#include <DNSServer.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <time.h>
#include "boards.h"
#include "voice_match.h"
#include "htp_crypto.h"
#include "web_index.h"

// ======================= CẤU HÌNH NHANH =======================
#define HOST_PREFIX       "htpphuc-"           // -> http://htpphuc-xxxx.local
#define AP_PREFIX         "htp.phuc-"          // tên WiFi phát ra khi cài đặt
#define TZ_INFO           "<+07>-7"            // giờ Việt Nam (UTC+7)
#define FW_VERSION        "2.8.3"

#define STANDBY_MS        (10UL * 60UL * 1000UL)  // đã kết nối 10 phút -> tắt đèn báo
#define TEST_TIMEOUT_MS   (5UL * 60UL * 1000UL)   // test đèn tự về trạng thái sau 5 phút
#define STA_TIMEOUT_MS    20000UL                 // thời gian chờ thử mật khẩu WiFi mới
#define STA_WAIT_SAVED_MS 180000UL                // có WiFi đã lưu: chờ modem 3 phút rồi mới phát WiFi cài đặt
#define STA_KICK_MS       20000UL                 // chưa vào được WiFi: 20 giây bấm nối lại từ đầu một lần
#define STA_RETRY_MS      30000UL                 // đang phát WiFi cài đặt: thử lại WiFi nhà mỗi 30 giây
#define AP_KEEP_MS        90000UL                 // giữ WiFi cài đặt thêm 90s sau khi kết nối OK
#define PORTAL_MANUAL_MS  (10UL * 60UL * 1000UL)  // mở cài WiFi bằng tay: tự đóng sau 10 phút
#define MAX_SCHED         32
#define MAX_PINS          32
#define USE_SAVE_MS       (10UL * 60UL * 1000UL)  // lưu thời gian sử dụng mỗi 10 phút (mất điện chỉ mất tối đa 10 phút đếm)

#define AUTH_SALT         "htp.phuc-v1"
#define AUTH_ITER         2048                    // PBKDF2: làm chậm việc dò mật khẩu
#define AUTH_SKEW_S       300                     // lệch giờ tối đa của lệnh (giây)
#define NONCE_RING        24
#define DEFAULT_PASSWORD_HINT "htp12345"

static_assert(sizeof(DEVICE_PASSWORD) - 1 >= 8, "DEVICE_PASSWORD trong config.h phai co it nhat 8 ky tu");

// ======================= KIỂU DỮ LIỆU =======================
struct OutPin {
  uint8_t gpio;
  bool on;
  bool hidden;
  String name;
  String voice;
  uint32_t tmrStart;
  uint32_t tmrDur;   // 0 = không hẹn giờ
  bool tmrAct;       // true = bật khi hết giờ, false = tắt
  uint16_t volt;     // điện áp U (V)      – chỉ để tính dòng điện trên app
  uint32_t dw;       // công suất P (0,1 W) – để tính tiền điện
  uint32_t uDay, uMon, uPrev, uTot;  // số GIÂY đã bật: hôm nay, tháng này, tháng trước, tổng
  uint16_t uMs;      // phần lẻ mili-giây chưa đủ 1 giây
  uint8_t lv;        // mức kích: 0 = LOW bật (tắt thả nổi), 1 = HIGH bật, 2 = LOW bật (tắt xuất HIGH)
};

struct Sched {       // 6 byte
  uint8_t en, gpio, act, hh, mm, days;  // days: bit0 = CN, bit1 = T2 ... bit6 = T7
};

struct UseRec { uint32_t gpio, day, mon, prev, tot; };  // bản lưu thời gian sử dụng (dòng đầu: gpio = phiên bản, day = ngày yyyymmdd)

struct Args {        // tham số lệnh (dùng chung cho HTTP và MQTT)
  static const int MAXA = 16;
  String k[MAXA], v[MAXA];
  int n = 0;
  void add(const String& key, const String& val) { if (n < MAXA) { k[n] = key; v[n] = val; n++; } }
  bool has(const char* key) const { for (int i = 0; i < n; i++) if (k[i] == key) return true; return false; }
  String get(const char* key, const char* def = "") const {
    for (int i = 0; i < n; i++) if (k[i] == key) return v[i];
    return String(def);
  }
  long getInt(const char* key, long def = 0) const {
    for (int i = 0; i < n; i++) if (k[i] == key) return v[i].toInt();
    return def;
  }
};

enum RgbMode { RGB_STATUS, RGB_TEST, RGB_RAINBOW };
enum TryState { TRY_IDLE, TRY_RUN, TRY_OK, TRY_FAIL };

// ======================= LƯU TRỮ (NVS / LittleFS) =======================
#if defined(ESP32)
class Store {
  Preferences p;
 public:
  void begin() { p.begin("htp", false); }
  String getStr(const char* k, const String& d) { return p.isKey(k) ? p.getString(k, d) : d; }
  void putStr(const char* k, const String& v) { p.putString(k, v); }
  size_t getBytes(const char* k, void* buf, size_t maxLen) {
    size_t n = p.getBytesLength(k);
    if (!n || n > maxLen) return 0;
    return p.getBytes(k, buf, n);
  }
  void putBytes(const char* k, const void* b, size_t n) { p.putBytes(k, b, n); }
  void remove(const char* k) { if (p.isKey(k)) p.remove(k); }
};
#else
class Store {
  String path(const char* k) { return String("/k_") + k; }
 public:
  void begin() { if (!LittleFS.begin()) { LittleFS.format(); LittleFS.begin(); } }
  String getStr(const char* k, const String& d) {
    File f = LittleFS.open(path(k), "r");
    if (!f) return d;
    String s = f.readString();
    f.close();
    return s;
  }
  void putStr(const char* k, const String& v) {
    File f = LittleFS.open(path(k), "w");
    if (f) { f.print(v); f.close(); }
  }
  size_t getBytes(const char* k, void* buf, size_t maxLen) {
    File f = LittleFS.open(path(k), "r");
    if (!f) return 0;
    size_t n = f.size() <= maxLen ? f.read((uint8_t*)buf, f.size()) : 0;
    f.close();
    return n;
  }
  void putBytes(const char* k, const void* b, size_t n) {
    File f = LittleFS.open(path(k), "w");
    if (f) { f.write((const uint8_t*)b, n); f.close(); }
  }
  void remove(const char* k) { LittleFS.remove(path(k)); }
};
#endif

// ======================= BIẾN TOÀN CỤC =======================
WebServerT server(80);
DNSServer dns;
Store store;
WiFiClient netPlain;
WiFiClientSecure netTls;
PubSubClient mqtt;

const BoardProfile* board = &BOARDS[0];
OutPin pins[MAX_PINS];
uint8_t nPins = 0;
Sched sch[MAX_SCHED];
uint8_t nSch = 0;

String devName, devKey, wakeWords, appUrl, wssUrl, hostName;
bool restoreStates = true;
uint8_t ledLevel = 10;                 // độ sáng đèn báo (1-60)
String wSsid, wPass;
bool mqEn = true, mqTls = false;
String mqHost, mqUser, mqPass;
uint16_t mqPort = MQTT_PORT;

// Bảo mật
String devPass, apiKey;
uint8_t authKey[32];
hc::Hmac authH;
String nonceRing[NONCE_RING];
uint8_t nonceIdx = 0;
struct Guard { uint8_t fails; uint32_t winStart; uint32_t lockUntil; bool locked; };
Guard gHttp = {0, 0, 0, false}, gMqtt = {0, 0, 0, false};
String pwPending;
uint32_t pwApplyAt = 0;

bool apOn = false;
uint32_t apStopAt = 0;
bool staWasUp = false;
bool bootConnecting = false;
uint32_t connectStart = 0;
bool staPaused = false;
uint32_t lastStaRetry = 0;
bool lowTx = false;   // giảm công suất phát WiFi khi nguồn yếu (chống sụt áp)
// Kiểu ngõ ra khi TẮT:
//   true  = thả nổi chân (khuyên dùng): module relay 5V kích mức thấp tự kéo lên 5V → nhả hẳn.
//   false = xuất mức cao 3.3V (kiểu cũ) – relay 5V có thể KHÔNG tắt được vì 3.3V chưa đủ cao.
bool odOut = true;
uint8_t apClients = 0;
uint32_t lastApCheck = 0;
TryState tryState = TRY_IDLE;
uint32_t tryStart = 0;
String trySsid, tryPass, tryMsg;
bool mdnsOn = false;

uint32_t lastMqttTry = 0;
bool statePending = true;
uint32_t lastStatePub = 0;

RgbMode rgbMode = RGB_STATUS;
uint8_t tR = 255, tG = 0, tB = 0, tBr = 40;
uint32_t testStart = 0;
uint32_t ledWakeAt = 0;
uint8_t logR = 0, logG = 0, logB = 0;  // màu "logic" báo lên web
uint8_t outR = 1, outG = 1, outB = 1;  // màu thật đang xuất
const char* rgbState = "red";
const char* rgbPat = "on";
uint32_t lastLed = 0;

uint32_t saveAt = 0;

// Thời gian sử dụng / tiền điện
uint32_t useLast = 0;        // lần đếm gần nhất (millis)
uint32_t useKey = 0;         // ngày đang đếm, dạng yyyymmdd (0 = chưa biết giờ)
uint32_t useSavedAt = 0;
bool useDirty = false;
UseRec useBuf[MAX_PINS + 1]; // bộ đệm dùng chung khi lưu / đọc
String kwhPrice;             // giá 1 kWh (đồng), chuỗi số đã kiểm tra
uint32_t rebootAt = 0;
uint32_t lastWebAt = 0;        // lần cuối có người dùng trang web / app gọi thẳng tới mạch
uint32_t lastAliveAt = 0;      // lần cuối mạch còn liên lạc được (MQTT đang nối hoặc có người gọi)
uint32_t mqttBack = 5000;      // chờ bao lâu rồi thử lại MQTT (tăng dần 5 → 60 giây)

bool btnPrev = true;
uint32_t btnDownAt = 0;
bool btnLongDone = false;
bool btnResetDone = false;

int32_t lastSchedKey = -1;
uint32_t lastSchedCheck = 0;

// ======================= TIỆN ÍCH =======================
String jsonEsc(const String& s) {
  String o;
  o.reserve(s.length() + 4);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    switch (c) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': break;
      default:
        if ((uint8_t)c < 0x20) o += ' ';
        else o += c;
    }
  }
  return o;
}

String clipUtf8(String s, size_t maxBytes) {
  s.trim();
  if (s.length() <= maxBytes) return s;
  size_t cut = maxBytes;
  while (cut > 0 && (((uint8_t)s[cut]) & 0xC0) == 0x80) cut--;
  return s.substring(0, cut);
}

int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

String urlDecode(const String& s) {
  String o;
  o.reserve(s.length());
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '+') o += ' ';
    else if (c == '%' && i + 2 < s.length() && hexVal(s[i + 1]) >= 0 && hexVal(s[i + 2]) >= 0) {
      o += (char)(hexVal(s[i + 1]) * 16 + hexVal(s[i + 2]));
      i += 2;
    } else o += c;
  }
  return o;
}

void parseQuery(const String& q, Args& a) {
  int start = 0;
  while (start < (int)q.length()) {
    int amp = q.indexOf('&', start);
    if (amp < 0) amp = q.length();
    String pair = q.substring(start, amp);
    int eq = pair.indexOf('=');
    if (eq > 0) a.add(urlDecode(pair.substring(0, eq)), urlDecode(pair.substring(eq + 1)));
    else if (pair.length()) a.add(urlDecode(pair), "");
    start = amp + 1;
  }
}

String randKey(uint8_t len) {
  const char* cs = "abcdefghijkmnpqrstuvwxyz23456789";
  String k;
  for (uint8_t i = 0; i < len; i++) k += cs[HTP_RANDOM() % 32];
  return k;
}

String macSuffix(bool upper) {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char b[8];
  snprintf(b, sizeof(b), upper ? "%02X%02X" : "%02x%02x", mac[4], mac[5]);
  return String(b);
}
String apSsid() { return String(AP_PREFIX) + macSuffix(true); }

String u64str(uint64_t v) {
  char b[24];
  int i = 23;
  b[i] = 0;
  do { b[--i] = (char)('0' + (int)(v % 10)); v /= 10; } while (v && i > 0);
  return String(b + i);
}
uint64_t strU64(const String& s) {
  uint64_t v = 0;
  for (size_t i = 0; i < s.length() && s[i] >= '0' && s[i] <= '9'; i++) v = v * 10 + (uint64_t)(s[i] - '0');
  return v;
}
long getNum(const char* k, long d) { String s = store.getStr(k, ""); return s.length() ? s.toInt() : d; }
void putNum(const char* k, long v) { store.putStr(k, String(v)); }

String topicBase() { return String("htpphuc/") + devKey; }
void markState() { statePending = true; }
void ledWake() { ledWakeAt = millis(); }
bool staUp() { return WiFi.status() == WL_CONNECTED; }
bool timeOk(struct tm& ti) {
  time_t now = time(nullptr);
  if (now < 1700000000) return false;
  localtime_r(&now, &ti);
  return true;
}

int idxOfGpio(long g) {
  for (uint8_t i = 0; i < nPins; i++) if (pins[i].gpio == g) return i;
  return -1;
}

// ======================= BẢO MẬT =======================
uint32_t epochNow() { time_t t = time(nullptr); return t < 1700000000 ? 0 : (uint32_t)t; }

void applyPassword(const String& pw) {
  devPass = pw;
  hc::pbkdf2((const uint8_t*)pw.c_str(), pw.length(), (const uint8_t*)AUTH_SALT, strlen(AUTH_SALT), AUTH_ITER, authKey);
  authH.init(authKey, 32);
}

String hmacHex(const String& msg) {
  uint8_t m[32];
  authH.mac((const uint8_t*)msg.c_str(), msg.length(), m);
  char hx[65];
  hc::toHex(m, 32, hx);
  return String(hx);
}

String sha16(const char* s) {
  uint8_t m[32];
  hc::sha256((const uint8_t*)s, strlen(s), m);
  char hx[65];
  hc::toHex(m, 32, hx);
  hx[16] = 0;
  return String(hx);
}

// Giải mã trường bí mật do app mã hoá (mật khẩu WiFi, mật khẩu mới…)
String unseal(const String& hexs, const char* label, const String& nonce) {
  size_t n = hexs.length() / 2;
  if (n > 96) n = 96;
  uint8_t buf[97];
  for (size_t i = 0; i < n; i++) {
    int a = hexVal(hexs[2 * i]), b = hexVal(hexs[2 * i + 1]);
    buf[i] = (a < 0 || b < 0) ? 0 : (uint8_t)(a * 16 + b);
  }
  for (size_t blk = 0; blk * 32 < n; blk++) {
    String lbl = String(label) + "|" + nonce + "|" + (unsigned)blk;
    uint8_t ks[32];
    authH.mac((const uint8_t*)lbl.c_str(), lbl.length(), ks);
    for (size_t j = 0; j < 32 && blk * 32 + j < n; j++) buf[blk * 32 + j] ^= ks[j];
  }
  buf[n] = 0;
  return String((const char*)buf);
}

String secretField(const Args& a, const char* name, const String& nonce) {
  String xk = String(name) + "_x";
  if (a.has(xk.c_str())) return unseal(a.get(xk.c_str()), name, nonce);
  return a.get(name);
}

bool guardLocked(Guard& g, long& wait) {
  uint32_t now = millis();
  if (g.locked && (int32_t)(g.lockUntil - now) > 0) { wait = (long)((g.lockUntil - now) / 1000) + 1; return true; }
  g.locked = false;
  return false;
}

void guardFail(Guard& g) {
  uint32_t now = millis();
  if (now - g.winStart > 60000) { g.winStart = now; g.fails = 0; }
  if (++g.fails >= 8) {
    g.locked = true;
    g.lockUntil = now + 60000;
    g.fails = 0;
    Serial.println("[BAO MAT] Sai mat khau qua nhieu lan -> khoa 60 giay");
  }
}

bool keyAllowed(const String& act) {
  return act == "status" || act == "set" || act == "all" || act == "timer" || act == "say" || act == "ac";
}

String lockedJson(long wait) {
  return String("{\"ok\":false,\"err\":\"locked\",\"wait\":") + wait + ",\"msg\":\"Nhập sai nhiều lần, thử lại sau " + wait + " giây\"}";
}

// Kiểm tra lệnh có chữ ký: "...&ts=..&n=..&sig=<hmac>". Trả về "" nếu hợp lệ.
String authSigned(const String& raw, Args& a, Guard& g) {
  int p = raw.lastIndexOf("&sig=");
  String msg = p >= 0 ? raw.substring(0, p) : raw;
  parseQuery(msg, a);
  String act = a.get("a", "status");
  if (p < 0) {
    if (act == "hello") return "";
    return String("{\"ok\":false,\"err\":\"auth\",\"msg\":\"Cần đăng nhập\"}");
  }
  long wait;
  if (guardLocked(g, wait)) return lockedJson(wait);
  String sig = raw.substring(p + 5);
  String want = hmacHex(msg);
  if (sig.length() != 64 || !hc::eq(sig.c_str(), want.c_str(), 64)) {
    guardFail(g);
    return String("{\"ok\":false,\"err\":\"auth\",\"msg\":\"Sai mật khẩu\"}");
  }
  uint32_t now = epochNow();
  long ts = a.getInt("ts", 0);
  if (now && (ts > (long)now + AUTH_SKEW_S || ts < (long)now - AUTH_SKEW_S))
    return String("{\"ok\":false,\"err\":\"time\",\"now\":") + (unsigned long)now + ",\"msg\":\"Lệch giờ\"}";
  String n = a.get("n");
  if (n.length() < 6) return String("{\"ok\":false,\"err\":\"auth\",\"msg\":\"Thiếu mã lệnh\"}");
  for (uint8_t i = 0; i < NONCE_RING; i++)
    if (nonceRing[i] == n) return String("{\"ok\":false,\"err\":\"replay\",\"msg\":\"Lệnh này đã dùng rồi\"}");
  nonceRing[nonceIdx] = n;
  nonceIdx = (nonceIdx + 1) % NONCE_RING;
  return "";
}

// Lệnh GET đơn giản cho Siri Phím tắt: ?a=set&gpio=4&v=1&key=<khoá API>
String authApiKey(const Args& a, Guard& g) {
  String act = a.get("a", "status");
  if (act == "hello") return "";
  if (!a.has("key")) return String("{\"ok\":false,\"err\":\"auth\",\"msg\":\"Cần đăng nhập\"}");
  long wait;
  if (guardLocked(g, wait)) return lockedJson(wait);
  String k = a.get("key");
  if (apiKey.length() >= 8 && k.length() == apiKey.length() && hc::eq(k.c_str(), apiKey.c_str(), k.length()) && keyAllowed(act)) return "";
  guardFail(g);
  return String("{\"ok\":false,\"err\":\"auth\",\"msg\":\"Khoá API sai hoặc lệnh không được phép\"}");
}

String helloJson() {
  String s = "{\"ok\":true,\"hello\":1,\"name\":\"";
  s += jsonEsc(devName);
  s += "\",\"fw\":\"" FW_VERSION "\",\"chip\":\"" HTP_CHIP "\",\"board\":\"";
  s += board->id;
  s += "\",\"boardName\":\"";
  s += jsonEsc(board->name);
  s += "\",\"now\":"; s += (unsigned long)epochNow();
  s += ",\"sta\":"; s += staUp() ? 1 : 0;
  s += ",\"ap\":"; s += apOn ? 1 : 0;
  s += ",\"defpw\":"; s += devPass == DEFAULT_PASSWORD_HINT ? 1 : 0;
  s += ",\"auth\":\"hmac-pbkdf2-" AUTH_SALT "\"}";
  return s;
}

// ======================= LOẠI MẠCH =======================
const BoardProfile* findBoard(const String& id) {
  for (size_t i = 0; i < BOARD_COUNT; i++) if (id == BOARDS[i].id) return &BOARDS[i];
  return nullptr;
}

const char* autoBoardId() {
#if defined(ESP8266)
  return ESP.getFlashChipRealSize() <= 1048576UL ? "esp8266-esp01" : "esp8266-nodemcu";
#elif CONFIG_IDF_TARGET_ESP32S3
  return ESP.getPsramSize() >= 4194304UL ? "s3-oct-v10" : "s3-n8";
#elif CONFIG_IDF_TARGET_ESP32
  return ESP.getPsramSize() > 0 ? "esp32-wrover" : "esp32-devkit";
#elif CONFIG_IDF_TARGET_ESP32C3
  return "c3-supermini";       // không ghi loại mạch trong config.h: coi là SuperMini (trước đây nhận nhầm thành DevKitM-1)
#else
  return BOARDS[0].id;
#endif
}

void chooseBoard() {
  const BoardProfile* b = findBoard(store.getStr("board", ""));
  if (!b) b = findBoard(HTP_DEFAULT_BOARD);
  if (!b) b = findBoard(autoBoardId());
  board = b ? b : &BOARDS[0];
}

String pinLabel(uint8_t g) {
  if (g == AC_GPIO) return "Máy lạnh · hồng ngoại";
  if (board->dLabels) {
    const char* d = nullptr;
    switch (g) {
      case 16: d = "D0"; break;  case 5: d = "D1"; break;  case 4: d = "D2"; break;
      case 0: d = "D3"; break;   case 2: d = "D4"; break;  case 14: d = "D5"; break;
      case 12: d = "D6"; break;  case 13: d = "D7"; break; case 15: d = "D8"; break;
    }
    if (d) return String(d) + " · GPIO" + g;
  }
  return String("GPIO ") + g;
}

String chipInfoJson() {
  String s = "{\"chip\":\"" HTP_CHIP "\"";
#if defined(ESP8266)
  s += ",\"model\":\"ESP8266\",\"rev\":0";
  s += ",\"flash\":"; s += (unsigned long)ESP.getFlashChipRealSize();
  s += ",\"psram\":0";
#else
  s += ",\"model\":\""; s += ESP.getChipModel();
  s += "\",\"rev\":"; s += (int)ESP.getChipRevision();
  s += ",\"flash\":"; s += (unsigned long)ESP.getFlashChipSize();
  s += ",\"psram\":"; s += (unsigned long)ESP.getPsramSize();
#endif
  s += ",\"mhz\":"; s += (unsigned long)ESP.getCpuFreqMHz();
  s += ",\"mac\":\""; s += WiFi.macAddress();
  s += "\"}";
  return s;
}

// ======================= MÁY LẠNH HỒNG NGOẠI (IR) =======================
// Máy lạnh là một THIẾT BỊ ẢO ở chân AC_GPIO (60) trong danh sách thiết bị, nên
// bật/tắt, hẹn giờ, lịch, giọng nói, nút một chạm, tiền điện… dùng chung như đèn.
// Nhiệt độ / chế độ / quạt / đảo gió dùng lệnh a=ac. Mạch phát IR (LED + transistor)
// ở chân tx, mắt thu VS1838B ở chân rx (nghe remote gốc để biết trạng thái máy).
#if HTP_AC
void usageTick();
IRac* acTx = nullptr;
IRrecv* acRx = nullptr;
decode_results acRes;
stdAc::state_t acSt, acPrev;
int8_t acTxPin = -1, acRxPin = -1;
bool acRunning = false;
uint32_t acIgnoreUntil = 0, acLastRx = 0, acSaveAt = 0, acSentN = 0;   // acSentN: số lần đã phát hồng ngoại từ lúc khởi động
int8_t acEcho = -1;            // mắt thu có nghe lại được mã mạch vừa phát không: 1 có, 0 không, -1 chưa biết
bool acEchoWait = false, acEchoEver = false;
const char* acSrc = "";

// Tắt rồi bật lại liền: máy lạnh cần vài giây mới nhận lệnh nguồn tiếp theo, mà mã nguồn của nhiều hãng chỉ là
// "đảo trạng thái" → lỡ một lệnh là app và máy ngược nhau. Mạch chờ đủ acGap giây kể từ lệnh nguồn trước rồi mới phát.
// acPrev = trạng thái máy lạnh đã nhận, acSt = trạng thái muốn có; khác nhau thì còn việc phải gửi.
uint32_t acPwAt = 0;           // lúc máy lạnh nhận lệnh nguồn gần nhất (mạch phát hoặc remote gốc), 0 = đã lâu
uint32_t acDueAt = 0;          // hẹn gửi phần còn lại, 0 = không chờ gì
uint8_t acGap = 8;             // giây, đổi được trong phần sửa thiết bị
uint8_t acRep = 0;             // lệnh gửi lúc máy vừa bật nên có thể bị lỡ: 1 chế độ, 2 quạt, 4 nhiệt độ → gửi lại 1 lần khi đủ acGap giây
#define AC_SETTLE_MS 1500UL    // vừa bật nguồn: chờ thêm một nhịp rồi mới gửi nhiệt độ/chế độ
bool acPending() { return acDueAt && acSt.power != acPrev.power; }
bool acFresh() { return acPwAt && millis() - acPwAt < acGap * 1000UL; }   // máy vừa nhận lệnh nguồn, chưa đủ thời gian chờ
uint32_t acTick() { uint32_t t = millis(); return t ? t : 1; }

#if defined(ESP8266)
  #define AC_DEF_TX 4    // D2
  #define AC_DEF_RX 14   // D5
#else
  #define AC_DEF_TX 4
  #define AC_DEF_RX 5
#endif
// Ghi sẵn trong config.h thì theo config.h
#ifdef AC_TX_PIN
  #undef AC_DEF_TX
  #define AC_DEF_TX AC_TX_PIN
#endif
#ifdef AC_RX_PIN
  #undef AC_DEF_RX
  #define AC_DEF_RX AC_RX_PIN
#endif
#ifndef AC_AUTO
  #define AC_AUTO false
#endif

// Học nút đảo gió: mỗi hãng đặt lệnh đảo gió một kiểu, thư viện có khi không khớp → chép đúng mã remote gốc gửi.
// acSwing[1] = mã lúc bấm cho cánh gió ĐẢO, acSwing[0] = mã lúc bấm cho ĐỨNG YÊN. Dạng "loại máy;mã hex".
String acSwing[2], acRaw;
int8_t acLearn = -1;           // -1 không học, 1 đang chờ mã ĐẢO, 0 đang chờ mã ĐỨNG YÊN
uint32_t acLearnAt = 0;
#define AC_LEARN_MS 30000UL

const char* const AC_MODES[] = {"auto", "cool", "heat", "dry", "fan"};          // = stdAc::opmode_t 0..4
const char* const AC_FANS[] = {"auto", "min", "low", "med", "high", "max", "mh"};  // = stdAc::fanspeed_t 0..6

int acIdx() { return idxOfGpio(AC_GPIO); }
bool acOn() { int i = acIdx(); return i >= 0 && !pins[i].hidden; }
bool acReserved(uint8_t g) { return g != AC_GPIO && acOn() && ((int)g == acTxPin || (int)g == acRxPin); }
bool acReady() { return acTx && acSt.protocol != decode_type_t::UNKNOWN && IRac::isProtocolSupported(acSt.protocol); }
const char* acModeStr(stdAc::opmode_t m) { int v = (int)m; return v >= 0 && v <= 4 ? AC_MODES[v] : "off"; }
const char* acFanStr(stdAc::fanspeed_t f) { int v = (int)f; return v >= 0 && v <= 6 ? AC_FANS[v] : "auto"; }
int acFind(const char* const* list, int n, const String& s) { for (int k = 0; k < n; k++) if (s == list[k]) return k; return -1; }

void acSaveNow() {
  String s = String((int)acSt.protocol) + ";" + String((int)acSt.model) + ";" + String((int)acSt.mode) + ";" +
             String((int)acSt.degrees) + ";" + String((int)acSt.fanspeed) + ";" + String((int)acSt.swingv) + ";" + String(acSt.light ? 1 : 0);
  store.putStr("acs", s);
  acSaveAt = 0;
}

// config.h ghi chân hồng ngoại / AC_AUTO khác lần nạp trước → làm theo config.h. Sau đó đổi trong app vẫn được giữ
void acFromConfig() {
#if defined(AC_TX_PIN) || defined(AC_RX_PIN)
  const String sig = String(AC_DEF_TX) + ";" + String(AC_DEF_RX) + ";" + (AC_AUTO ? "1" : "0");
  if (store.getStr("acdef", "") == sig) return;
  store.putStr("acdef", sig);
  store.putStr("actx", String(AC_DEF_TX));
  store.putStr("acrx", String(AC_DEF_RX));
  if (AC_AUTO) {                       // thêm sẵn máy lạnh mã Whirlpool (Nagakawa), làm lạnh 25 độ
    store.putStr("acen", "1");
    if (!store.getStr("acs", "").length()) store.putStr("acs", String((int)decode_type_t::WHIRLPOOL_AC) + ";2;1;25;0;-1;1");
  }
#endif
}

void acLoad() {
  IRac::initState(&acSt);
  acSt.protocol = decode_type_t::UNKNOWN;
  acSt.model = 1;
  acSt.mode = stdAc::opmode_t::kCool;
  acSt.degrees = 25;
  acSt.celsius = true;
  acSt.fanspeed = stdAc::fanspeed_t::kAuto;
  acSt.swingv = stdAc::swingv_t::kOff;
  acSt.light = true;
  acTxPin = (int8_t)store.getStr("actx", String(AC_DEF_TX)).toInt();
  acRxPin = (int8_t)store.getStr("acrx", String(AC_DEF_RX)).toInt();
  String s = store.getStr("acs", "");
  long v[7];
  int n = 0, from = 0;
  while (s.length() && n < 7 && from <= (int)s.length()) {
    int e = s.indexOf(';', from);
    if (e < 0) e = s.length();
    v[n++] = s.substring(from, e).toInt();
    from = e + 1;
  }
  if (n >= 6) {
    acSt.protocol = (decode_type_t)v[0];
    acSt.model = (int16_t)v[1];
    if (v[2] >= 0 && v[2] <= 4) acSt.mode = (stdAc::opmode_t)v[2];
    if (v[3] >= 16 && v[3] <= 30) acSt.degrees = v[3];
    if (v[4] >= 0 && v[4] <= 6) acSt.fanspeed = (stdAc::fanspeed_t)v[4];
    acSt.swingv = v[5] == -1 ? stdAc::swingv_t::kOff : stdAc::swingv_t::kAuto;
    if (n >= 7) acSt.light = v[6] == 1;
  }
  acGap = (uint8_t)constrain(store.getStr("acgap", "8").toInt(), 0L, 60L);
  acSwing[0] = store.getStr("acsw0", "");
  acSwing[1] = store.getStr("acsw1", "");
  int i = acIdx();
  acSt.power = i >= 0 && pins[i].on;
  acPrev = acSt;
}

// Mã đảo gió đã học cho trạng thái muốn đổi tới. Trả về số byte (0 = chưa học hoặc học từ loại máy khác)
uint8_t acSwingCode(bool on, uint8_t* out, uint8_t cap) {
  const String& s = acSwing[on].length() ? acSwing[on] : acSwing[!on];   // chỉ học được 1 lần bấm: nhiều máy dùng chung 1 mã đảo ↔ đứng
  int c = s.indexOf(';');
  if (c <= 0 || s.substring(0, c).toInt() != (long)acSt.protocol) return 0;
  uint8_t n = 0;
  for (size_t k = c + 1; k + 1 < s.length() && n < cap; k += 2) out[n++] = (uint8_t)strtoul(s.substring(k, k + 2).c_str(), nullptr, 16);
  return n;
}

// Chân hợp lệ cho IR: phải nằm trong danh sách chân an toàn của mạch
bool acPinOk(int g, bool rx) {
  if (g < 0) return rx;   // -1 = không dùng mắt thu (chân phát thì bắt buộc)
  for (uint8_t k = 0; k < board->nPins; k++) {
    if (board->pins[k] != g) continue;
#if defined(ESP8266)
    if (rx && g == 16) return false;   // GPIO16 (D0) không có ngắt → không thu được
#endif
    return true;
  }
  return false;
}

void acStart() {
  if (acRunning || !acOn()) return;
  if (!acPinOk(acTxPin, false)) { Serial.println("[MAY LANH] Chan phat IR khong hop le"); return; }
  acRunning = true;
  pinMode(acTxPin, OUTPUT);
  digitalWrite(acTxPin, LOW);         // LED IR tắt khi chưa phát
  acTx = new IRac(acTxPin);
  if (acRxPin >= 0 && acPinOk(acRxPin, true)) {
    acRx = new IRrecv(acRxPin, 1024, 50, true);
#if DECODE_HASH
    acRx->setUnknownThreshold(12);
#endif
    acRx->enableIRIn(true);          // kéo lên trong chip: chân thu hở dây không bắt nhiễu
  }
  Serial.printf("[MAY LANH] IR phat GPIO%d, thu GPIO%d | loai may: %s\n", acTxPin, acRx ? acRxPin : -1,
                acSt.protocol == decode_type_t::UNKNOWN ? "chua biet (bam remote goc 1 lan)" : typeToString(acSt.protocol).c_str());
}

// ESP32: phát bằng bộ phát xung phần cứng (RMT). Thư viện phát bằng phần mềm nên chip một nhân (C3) bận WiFi giữa chừng
// là xung bị méo, máy lạnh bỏ lỡ lệnh. Phần cứng tự phát đúng nhịp, WiFi không chen vào được.
#if defined(ESP32) && defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
#define HTP_IR_RMT 1
#define WP_SYMS 172                 // đầu + 48 + 64 + 56 bit + 3 xung cuối phần
uint16_t wpPulses(const uint8_t* st, rmt_data_t* o) {
  uint16_t n = 0;
  auto put = [&](uint16_t mark, uint16_t space) { o[n].level0 = 1; o[n].duration0 = mark; o[n].level1 = 0; o[n].duration1 = space; n++; };
  put(8950, 4484);
  for (uint8_t b = 0; b < kWhirlpoolAcStateLength; b++) {
    for (uint8_t k = 0; k < 8; k++) put(597, (st[b] >> k) & 1 ? 1649 : 533);
    if (b == 5 || b == 13 || b == 20) put(597, 7920);
  }
  return n;
}
bool acRmtSend(const uint8_t* st) {
  static rmt_data_t sym[WP_SYMS];
  if (!rmtInit(acTxPin, RMT_TX_MODE, RMT_MEM_NUM_BLOCKS_1, 1000000)) return false;
  if (!rmtSetCarrier(acTxPin, true, false, 38000, 0.5f)) return false;
  return rmtWrite(acTxPin, sym, wpPulses(st, sym), 1000);
}
#endif
// Remote thật DG11J1-91 ghi RÕ máy bật hay tắt ở byte 18: 0x38 = BẬT, 0x28 = TẮT (đọc từ remote gốc 30/12, 6 lần bấm nguồn).
// Trước đây mạch luôn gửi 0x28 nên bấm Bật thì máy lại hiểu là Tắt (kêu 1 tít).
void wpState(uint8_t* raw, bool on) {
  raw[17] |= 0x40;                                     // remote thật gửi kèm khi chạy bình thường
  raw[18] = (uint8_t)((raw[18] & ~0x10) | 0x20 | (on ? 0x10 : 0));
}
uint32_t acEchoOk = 0, acEchoBad = 0;   // mắt thu nghe lại mã vừa phát: rõ / méo

// Whirlpool (remote DG11J1-xx, VD máy Nagakawa): IRac luôn gắn "lệnh NGUỒN" vào mọi gói tin nên máy
// bỏ qua đổi nhiệt độ/chế độ. Gửi giống remote gốc: mỗi gói đúng 1 lệnh (nguồn / chế độ / quạt / đảo gió / nhiệt độ).
bool acSendWhirlpool(uint8_t again) {
  IRWhirlpoolAc w(acTxPin);
#if !defined(HTP_IR_RMT)
  w.begin();
#endif
  w.setModel((whirlpool_ac_remote_model_t)(acSt.model == 1 ? 1 : 2));
  auto base = [&]() {
    w.setMode(IRWhirlpoolAc::convertMode(acSt.mode));
    w.setFan(IRWhirlpoolAc::convertFan(acSt.fanspeed));
    w.setSwing(acSt.swingv != stdAc::swingv_t::kOff);
    w.setLight(acSt.light);
    w.setTemp((uint8_t)acSt.degrees);
    w.setPowerToggle(false);
    uint8_t* raw = w.getRaw(false);
    if (acSt.model != 1) wpState(raw, acSt.power);
    struct tm ti;
    if (timeOk(ti)) w.setClock(ti.tm_hour * 60 + ti.tm_min);   // remote thật gửi kèm giờ → máy không bị sai giờ hẹn
  };
  const bool pw = acSt.power != acPrev.power, md = acSt.mode != acPrev.mode || (again & 1), fn = acSt.fanspeed != acPrev.fanspeed || (again & 2),
             sw = acSt.swingv != acPrev.swingv, tp = acSt.degrees != acPrev.degrees || (again & 4);
  uint8_t n = 0;
  auto go = [&]() {
    if (n++) delay(350);
#if defined(HTP_IR_RMT)
    if (acRmtSend(w.getRaw())) return;
    w.begin();                       // không mở được bộ phát phần cứng: phát bằng phần mềm như cũ
#endif
    w.send();
  };
  if (pw) {
    base(); w.setPowerToggle(true); go();
    acPrev.power = acSt.power;
    if (acSt.power && (md || fn || sw || tp)) acDueAt = acTick() + AC_SETTLE_MS;   // máy đang khởi động: phần còn lại gửi sau một nhịp
    if (acSt.power) acRep = (md ? 1 : 0) | (fn ? 2 : 0) | (tp ? 4 : 0);
    return true;
  }
  if (!acSt.power) return true;                       // đang tắt: không có gì để gửi, giữ khác biệt cho lần bật tới
  if (md) { base(); w.setMode(IRWhirlpoolAc::convertMode(acSt.mode)); go(); }
  if (fn) { base(); w.setFan(IRWhirlpoolAc::convertFan(acSt.fanspeed)); go(); }
  if (sw) {
    const bool on = acSt.swingv != stdAc::swingv_t::kOff;
    uint8_t code[kWhirlpoolAcStateLength];
    if (acSwingCode(on, code, sizeof(code)) == kWhirlpoolAcStateLength) {   // đã học từ remote gốc: giữ nguyên mã, chỉ thay nhiệt độ/chế độ/quạt
      const uint8_t cmd = code[15];
      code[2] &= ~0x04;                                // chắc chắn không kèm lệnh nguồn
      w.setRaw(code, sizeof(code));
      w.setMode(IRWhirlpoolAc::convertMode(acSt.mode));
      w.setFan(IRWhirlpoolAc::convertFan(acSt.fanspeed));
      w.setTemp((uint8_t)acSt.degrees);
      if (acSt.model != 1) wpState(w.getRaw(false), acSt.power);
      w.getRaw(false)[15] = cmd;                       // các hàm trên đổi mã lệnh → trả lại lệnh đảo gió
      go();
    } else { base(); w.setSwing(on); go(); }
  }
  const bool tpNow = tp || n == 0;                    // không đổi gì: gửi lại nhiệt độ hiện tại
  if (tpNow) { base(); w.setTemp((uint8_t)acSt.degrees); go(); }
  if (acFresh()) acRep |= (md ? 1 : 0) | (fn ? 2 : 0) | (tpNow ? 4 : 0);
  acPrev = acSt;
  return true;
}

bool acFixWhirlpool(decode_results& r);

// Gửi cho máy lạnh phần khác nhau giữa acSt và acPrev. Chưa tới lúc gửi được thì hẹn lại (acTask gửi tiếp).
bool acSend(uint8_t again = 0) {
  if (!acReady()) return false;
  acSt.celsius = true;
  const bool pw = acSt.power != acPrev.power;
  const uint32_t since = acPwAt ? millis() - acPwAt : 0xFFFFFFFFUL, need = pw ? acGap * 1000UL : AC_SETTLE_MS;
  acDueAt = 0;
  acSrc = "app";
  acSaveAt = millis() + 2000;
  if (since < need && (pw || acSt.power)) {
    acDueAt = acPwAt + need;
    if (!acDueAt) acDueAt = 1;
    if (pw) Serial.printf("[MAY LANH] Cho %lu giay roi moi gui lenh %s\n", (unsigned long)((need - since + 999) / 1000), acSt.power ? "BAT" : "TAT");
    markState();
    return true;
  }
  if (pw) { acPwAt = acTick(); acRep = 0; }
  bool ok, sent = false;
  if (acSt.protocol == decode_type_t::WHIRLPOOL_AC) { ok = acSendWhirlpool(again); sent = true; }
  else if (acSt.power && acPrev.power && acSt.swingv != acPrev.swingv && acSt.mode == acPrev.mode && acSt.degrees == acPrev.degrees && acSt.fanspeed == acPrev.fanspeed) {
    uint8_t code[kStateSizeMax];                       // hãng khác, chỉ đổi đảo gió và đã học nút: phát lại đúng mã remote gốc
    uint8_t n = acSwingCode(acSt.swingv != stdAc::swingv_t::kOff, code, sizeof(code) > 200 ? 200 : sizeof(code));
    if (n) { IRsend tx(acTxPin); tx.begin(); ok = tx.send(acSt.protocol, code, n); sent = true; }
  }
  if (!sent) ok = acTx->sendAc(acSt, &acPrev);
  if (acSt.protocol != decode_type_t::WHIRLPOOL_AC) { if (!pw && acSt.power && acFresh()) acRep = 4; acPrev = acSt; }   // Whirlpool tự ghi acPrev theo từng lệnh đã gửi
  acSentN++;
  // Mắt thu nghe lại chính mã vừa phát (tiếng dội). Lấy ra bỏ NGAY tại đây: để lại cho acTask thì khi mạch bận Internet
  // lâu, tiếng dội bị tưởng là remote gốc và trạng thái bật/tắt bị đảo ngược.
  if (acRx) {
    bool heard = false;
    for (const uint32_t t0 = millis(); !heard && millis() - t0 < 150;) {
      if (acRx->decode(&acRes)) {
        heard = acRes.bits >= 28;
        if (heard) { if (acRes.decode_type != decode_type_t::UNKNOWN || acFixWhirlpool(acRes)) acEchoOk++; else acEchoBad++; }
        acRx->resume();
      } else delay(2);
    }
    Serial.printf("[MAY LANH] Da phat lenh, mat thu %s (ro %lu, meo %lu)\n", heard ? "co nghe lai" : "KHONG nghe lai", (unsigned long)acEchoOk, (unsigned long)acEchoBad);
    acEcho = heard ? 1 : 0;           // còn dùng để biết LED có phát thật không
    if (heard) acEchoEver = true;
    markState();
  }
  acEchoWait = false;
  acIgnoreUntil = millis() + 100;
  return ok;
}

// Đặt bật/tắt cho thiết bị ảo máy lạnh mà KHÔNG phát IR (nghe từ remote / đồng bộ tay)
void acSetPowerNoIr(bool on) {
  int i = acIdx();
  if (i < 0) return;
  acSt.power = acPrev.power = on;
  acDueAt = 0;
  acRep = 0;
  if (pins[i].on != on) {
    usageTick();
    pins[i].on = on;
    if (pins[i].tmrDur && pins[i].tmrAct == on) pins[i].tmrDur = 0;
    saveAt = millis() + 3000;
  }
}

// Remote Whirlpool nghe đủ xung nhưng độ dài xung bị lệch (mắt thu kéo dài xung, chip bận WiFi) thì thư viện báo UNKNOWN.
// Giải mã lại theo CHU KỲ xung (sáng + tắt, 0 ≈ 1,13 ms, 1 ≈ 2,25 ms) nên không sợ lệch, rồi kiểm 2 tổng kiểm tra để chắc là đúng.
bool acFixWhirlpool(decode_results& r) {
  if (r.rawlen != 344) return false;                      // 172 xung sáng: đầu + 48 + 64 + 56 bit + 3 xung cuối phần
  uint8_t st[kWhirlpoolAcStateLength] = {0};
  uint16_t n = 0;
  for (uint16_t i = 1; i + 1 < r.rawlen; i += 2) {
    const uint32_t us = ((uint32_t)r.rawbuf[i] + r.rawbuf[i + 1]) * kRawTick;
    if (us > 4000) continue;                              // xung đầu hoặc khoảng nghỉ giữa các phần
    if (n >= kWhirlpoolAcBits) return false;
    if (us > 1480 && us < 1900) return false;             // lưng chừng giữa 0 và 1: không đoán
    if (us > 1690) st[n / 8] |= 1 << (n % 8);
    n++;
  }
  if (n != kWhirlpoolAcBits || st[0] != 0x83 || !IRWhirlpoolAc::validChecksum(st, kWhirlpoolAcStateLength)) return false;
  memcpy(r.state, st, sizeof(st));
  r.bits = kWhirlpoolAcBits;
  r.decode_type = decode_type_t::WHIRLPOOL_AC;
  return true;
}

// Nghe remote gốc → cập nhật trạng thái (chế độ, nhiệt độ, quạt, bật/tắt)
void acTask() {
  if (acLearn >= 0 && millis() - acLearnAt > AC_LEARN_MS) { acLearn = -1; markState(); }
  if (acSaveAt && (int32_t)(millis() - acSaveAt) >= 0) acSaveNow();
  if (acPwAt && millis() - acPwAt > 61000UL) acPwAt = 0;
  if (acDueAt && (int32_t)(millis() - acDueAt) >= 0) { acSend(); markState(); }   // đủ thời gian chờ: gửi lệnh đang xếp hàng
  if (acRep && !acDueAt && !acFresh()) { uint8_t r = acRep; acRep = 0; if (acSt.power && acPrev.power) acSend(r); }
  if (acEchoWait && (int32_t)(millis() - acIgnoreUntil) >= 0) { acEchoWait = false; if (acEcho != 0) { acEcho = 0; markState(); } }   // phát xong mà mắt thu không nghe thấy gì
  if (!acRx || !acRx->decode(&acRes)) return;
  if ((int32_t)(millis() - acIgnoreUntil) < 0 || !acOn()) {
    if (acEchoWait && acRes.bits >= 28) { acEchoWait = false; acEchoEver = true; if (acEcho != 1) { acEcho = 1; markState(); } }
    acRx->resume();
    return;
  }
  if (acRes.decode_type == decode_type_t::UNKNOWN) acFixWhirlpool(acRes);
  decode_type_t t = acRes.decode_type;
  // Remote Whirlpool (DG11J1-xx) hay bị nhận nhầm thành KELON168: cùng 168 bit, cùng checksum
  if (t == decode_type_t::KELON168 && acRes.bits == kWhirlpoolAcBits &&
      IRWhirlpoolAc::validChecksum(acRes.state, kWhirlpoolAcStateLength)) {
    t = decode_type_t::WHIRLPOOL_AC;
    acRes.decode_type = t;
  }
  if (hasACState(t) && acRes.bits >= 16 && acRes.bits <= 8 * 60) {
    acRaw = "";
    for (uint16_t k = 0; k < acRes.bits / 8; k++) { char h[3]; snprintf(h, sizeof(h), "%02X", acRes.state[k]); acRaw += h; }
    if (acLearn >= 0 && (acSt.protocol == decode_type_t::UNKNOWN || acSt.protocol == t)) {
      acSwing[acLearn] = String((int)t) + ";" + acRaw;
      store.putStr(acLearn ? "acsw1" : "acsw0", acSwing[acLearn]);
      Serial.printf("[MAY LANH] Da hoc nut dao gio (%s): %s\n", acLearn ? "dao" : "dung yen", acRaw.c_str());
      acLearn = -1;
      markState();
    }
  }
  if (IRac::isProtocolSupported(t) && acSt.protocol != decode_type_t::UNKNOWN && acSt.protocol != t) {
    // đã biết loại máy: bỏ qua remote khác (remote phòng bên, mã nhận nhầm…). Đổi máy: chọn "Tự nhận" trong phần sửa thiết bị
    Serial.printf("[MAY LANH] Bo qua ma %s (may dang dung %s)\n", typeToString(t).c_str(), typeToString(acSt.protocol).c_str());
  } else if (IRac::isProtocolSupported(t)) {
    stdAc::state_t prev = acSt, ns;
    prev.protocol = t;
    prev.power = acPrev.power;        // mã nguồn dạng "đảo trạng thái": tính từ trạng thái máy đang có, không phải lệnh còn chờ gửi
    if (IRAcUtils::decodeToState(&acRes, &ns, &prev)) {
      bool learned = acSt.protocol != t;
      ns.protocol = t;
      ns.celsius = true;
      if (t == decode_type_t::WHIRLPOOL_AC && (acRes.state[18] & 0x28) == 0x28) ns.power = acRes.state[18] & 0x10;   // DG11J1-91 ghi rõ bật/tắt: app tự khớp lại máy thật
      if (ns.degrees < 16 || ns.degrees > 30) ns.degrees = acSt.degrees;
      if (ns.power != acPrev.power) acPwAt = acTick();
      acSt = ns;
      acSetPowerNoIr(ns.power);       // người dùng vừa cầm remote: lấy theo remote, bỏ lệnh đang chờ
      acPrev = acSt;
      acSrc = "remote";
      acLastRx = millis() ? millis() : 1;
      acSaveAt = millis() + (learned ? 10 : 2000);
      markState();
      Serial.printf("[MAY LANH] Remote: %s | %s | %s | %dC | quat %s%s\n", typeToString(t).c_str(), acSt.power ? "BAT" : "TAT",
                    acModeStr(acSt.mode), (int)acSt.degrees, acFanStr(acSt.fanspeed), learned ? " (da nho loai may)" : "");
      Serial.println("[MAY LANH]   " + IRAcUtils::resultAcToString(&acRes));    // chi tiết: đảo gió, lệnh…
      Serial.println("[MAY LANH]   ma: " + resultToHexidecimal(&acRes));
    }
  }
  acRx->resume();
}

String acStatusJson() {
  int i = acIdx();
  String s = ",\"ac\":{\"p\":";
  s += (i >= 0 && pins[i].on) ? 1 : 0;
  s += ",\"m\":\""; s += acModeStr(acSt.mode);
  s += "\",\"t\":"; s += (int)acSt.degrees;
  s += ",\"f\":\""; s += acFanStr(acSt.fanspeed);
  s += "\",\"sw\":"; s += acSt.swingv != stdAc::swingv_t::kOff ? 1 : 0;
  s += ",\"pr\":\""; if (acSt.protocol != decode_type_t::UNKNOWN) s += typeToString(acSt.protocol);
  s += "\",\"ok\":"; s += acReady() ? 1 : 0;
  s += ",\"rx\":"; s += acRx ? 1 : 0;
  s += ",\"src\":\""; s += acSrc;
  s += "\",\"w\":"; s += acPending() ? (int)((max((int32_t)(acDueAt - millis()), (int32_t)0) + 999) / 1000) : 0;   // còn mấy giây nữa mới gửi lệnh nguồn
  s += ",\"n\":"; s += (unsigned long)acSentN;                                     // đã phát bao nhiêu lần → app biết lệnh đã phát thật
  s += ",\"e\":"; s += acEcho == 0 && !acEchoEver ? -1 : (int)acEcho;                // 1 mắt thu nghe được mã vừa phát, 0 mọi khi nghe được mà lần này không, -1 chưa biết
  s += ",\"gap\":"; s += (int)acGap;
  s += ",\"ago\":"; s += acLastRx ? (long)((millis() - acLastRx) / 1000) : -1L;
  s += ",\"lrn\":"; s += (int)acLearn;                                            // đang chờ học nút đảo gió
  s += ",\"swl\":"; s += (acSwing[0].length() ? 1 : 0) + (acSwing[1].length() ? 2 : 0);   // đã học: 1 = đứng yên, 2 = đảo
  s += ",\"raw\":\""; s += acRaw;                                               // mã remote gốc vừa nghe (để chẩn đoán)
  s += "\"}";
  return s;
}

String acConfigJson() {
  String s = ",\"ac\":{\"tx\":";
  s += acTxPin;
  s += ",\"rx\":"; s += acRxPin;
  s += ",\"dtx\":" + String(AC_DEF_TX) + ",\"drx\":" + String(AC_DEF_RX);
  s += ",\"pr\":\""; if (acSt.protocol != decode_type_t::UNKNOWN) s += typeToString(acSt.protocol);
  s += "\",\"model\":"; s += (int)acSt.model;
  s += ",\"run\":"; s += acRunning ? 1 : 0;
  s += ",\"gap\":"; s += (int)acGap;
  s += "}";
  return s;
}

#else
bool acReserved(uint8_t) { return false; }
#endif

// ======================= CHÂN RA (chọn mức kích cho từng chân) =======================
// lv = 0: LOW = BẬT, TẮT = thả nổi (mặc định – hợp relay 5V có opto kích mức thấp)
// lv = 1: HIGH = BẬT, TẮT = LOW   (relay kích mức cao, module transistor/MOSFET, LED)
// lv = 2: LOW = BẬT, TẮT = xuất HIGH 3.3V (module kích mức thấp cần mức cao rõ ràng)
static inline void outLevel(uint8_t g, bool high) {
#if defined(ESP32)
  gpio_set_level((gpio_num_t)g, high ? 1 : 0);
#else
  digitalWrite(g, high ? HIGH : LOW);
#endif
}
// Đặt mức trước rồi mới đổi chế độ chân → relay không bị nháy.
void applyPin(uint8_t i) {
  uint8_t g = pins[i].gpio;
  if (g == AC_GPIO || acReserved(g)) return;   // máy lạnh (chân ảo) và 2 chân IR: không điều khiển như relay
  bool on = pins[i].on;
  if (pins[i].lv == 1) {           // HIGH = BẬT, TẮT = LOW
    outLevel(g, on);
    pinMode(g, OUTPUT);
    outLevel(g, on);
    return;
  }
  outLevel(g, !on);                // LOW = BẬT
  if (!on && pins[i].lv == 0 && odOut) pinMode(g, INPUT);
  else { pinMode(g, OUTPUT); outLevel(g, !on); }
}

// ======================= THỜI GIAN SỬ DỤNG (tính tiền điện) =======================
// Sang ngày mới: hôm nay = 0. Sang tháng mới: tháng này -> tháng trước.
void usageRoll() {
  struct tm ti;
  if (!timeOk(ti)) return;
  uint32_t ym = (uint32_t)(ti.tm_year + 1900) * 100 + ti.tm_mon + 1, key = ym * 100 + ti.tm_mday;
  if (key == useKey) return;
  if (useKey) {
    uint32_t oym = useKey / 100;
    long gap = (long)(ym / 100 * 12 + ym % 100) - (long)(oym / 100 * 12 + oym % 100);
    for (uint8_t i = 0; i < nPins; i++) {
      pins[i].uDay = 0;
      if (gap) { pins[i].uPrev = gap == 1 ? pins[i].uMon : 0; pins[i].uMon = 0; }
    }
  }
  useKey = key;
  useDirty = true;
}

// Cộng thời gian cho các chân đang BẬT (gọi mỗi giây và ngay trước khi đổi trạng thái)
void usageTick() {
  uint32_t now = millis(), dt = now - useLast;
  useLast = now;
  for (uint8_t i = 0; i < nPins; i++) {
    if (!pins[i].on || pins[i].hidden) continue;
    uint32_t ms = pins[i].uMs + dt, sec = ms / 1000;
    pins[i].uMs = (uint16_t)(ms % 1000);
    if (!sec) continue;
    pins[i].uDay += sec; pins[i].uMon += sec; pins[i].uTot += sec;
    useDirty = true;
  }
  usageRoll();
}

void saveUsage() {
  UseRec* r = useBuf;
  uint8_t n = 1;
  r[0] = {1, useKey, 0, 0, 0};
  for (uint8_t i = 0; i < nPins; i++)
    if (pins[i].uTot || pins[i].uPrev) r[n++] = {pins[i].gpio, pins[i].uDay, pins[i].uMon, pins[i].uPrev, pins[i].uTot};
  store.putBytes("use", r, n * sizeof(UseRec));
  useDirty = false;
  useSavedAt = millis();
}

void loadUsage() {
  UseRec* r = useBuf;
  size_t n = store.getBytes("use", r, sizeof(useBuf)) / sizeof(UseRec);
  if (n && r[0].gpio == 1) {
    useKey = r[0].day;
    for (size_t k = 1; k < n; k++)
      for (uint8_t i = 0; i < nPins; i++)
        if (pins[i].gpio == r[k].gpio) { pins[i].uDay = r[k].day; pins[i].uMon = r[k].mon; pins[i].uPrev = r[k].prev; pins[i].uTot = r[k].tot; }
  }
  useLast = useSavedAt = millis();
}

void usageTask() {
  if (millis() - useLast >= 1000) usageTick();
  if (useDirty && millis() - useSavedAt >= USE_SAVE_MS) saveUsage();
}

void clearUsage(uint8_t i) { pins[i].uDay = pins[i].uMon = pins[i].uPrev = pins[i].uTot = 0; pins[i].uMs = 0; useDirty = true; }

// Số dương có tối đa `dec` chữ số lẻ -> số nguyên đã nhân 10^dec ("9.5", 1 -> 95). Sai định dạng: -1
long parseFixed(const String& s, uint8_t dec) {
  long v = 0; int frac = -1; bool any = false;
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '.' && frac < 0) { frac = 0; continue; }
    if (c < '0' || c > '9') return -1;
    any = true;
    if (frac >= 0) { if (frac >= dec) continue; frac++; }
    if (v > 20000000L) return -1;
    v = v * 10 + (c - '0');
  }
  if (!any) return s.length() ? -1 : 0;
  for (int k = frac < 0 ? 0 : frac; k < dec; k++) v *= 10;
  return v;
}

String fixedStr(long v, uint8_t dec) {
  long p = 1;
  for (uint8_t k = 0; k < dec; k++) p *= 10;
  String s(v / p);
  if (v % p) { String f(v % p + p); s += '.'; s += f.substring(1); }
  return s;
}

void setPinEx(uint8_t i, bool on, bool fromTimer) {
  if (i >= nPins) return;
#if HTP_AC
  if (pins[i].gpio == AC_GPIO && !acReady()) return;   // chưa biết loại máy lạnh: không đổi trạng thái giả
#endif
  usageTick();            // chốt thời gian đã bật trước khi đổi trạng thái
  pins[i].on = on;
#if HTP_AC
  if (pins[i].gpio == AC_GPIO) { acSt.power = on; acSend(); } else
#endif
  applyPin(i);
  if (!fromTimer && pins[i].tmrDur && pins[i].tmrAct == on) pins[i].tmrDur = 0;
  saveAt = millis() + 3000;
  markState();
}
void setPin(uint8_t i, bool on) { setPinEx(i, on, false); }

void savePinCfg(uint8_t i) {
  char kn[8], kv[8];
  snprintf(kn, sizeof(kn), "n%u", (unsigned)pins[i].gpio);
  snprintf(kv, sizeof(kv), "v%u", (unsigned)pins[i].gpio);
  store.putStr(kn, pins[i].name);
  store.putStr(kv, pins[i].voice);
  char ke[8];
  snprintf(ke, sizeof(ke), "e%u", (unsigned)pins[i].gpio);   // "U;P" – điện áp (V) ; công suất (0,1 W)
  if (pins[i].volt || pins[i].dw) store.putStr(ke, String((unsigned)pins[i].volt) + ";" + String((unsigned long)pins[i].dw));
  else store.remove(ke);
  uint64_t hid = 0;
  for (uint8_t j = 0; j < nPins; j++) if (pins[j].hidden) hid |= (1ULL << pins[j].gpio);
  store.putStr("hid", u64str(hid));
#if HTP_AC
  if (pins[i].gpio == AC_GPIO) store.putStr("acen", pins[i].hidden ? "0" : "1");
#endif
  uint64_t lh = 0, lp = 0;
  for (uint8_t j = 0; j < nPins; j++) {
    if (pins[j].lv == 1) lh |= (1ULL << pins[j].gpio);
    if (pins[j].lv == 2) lp |= (1ULL << pins[j].gpio);
  }
  store.putStr("lvh", u64str(lh));
  store.putStr("lvp", u64str(lp));
}

void saveStates() {
  uint64_t st = 0;
  for (uint8_t i = 0; i < nPins; i++) if (pins[i].on) st |= (1ULL << pins[i].gpio);
  store.putStr("st", u64str(st));
}

String defaultName(uint8_t idx, uint8_t gpio) {
  switch (idx) {
    case 0: return "Đèn phòng khách";
    case 1: return "Đèn phòng ngủ";
    case 2: return "Đèn bếp";
    case 3: return "Quạt";
    default: return String("Thiết bị ") + (int)(idx + 1) + " (GPIO" + gpio + ")";
  }
}
String defaultVoice(uint8_t idx) {
  switch (idx) {
    case 0: return "đèn phòng khách, phòng khách";
    case 1: return "đèn phòng ngủ, phòng ngủ";
    case 2: return "đèn bếp, nhà bếp";
    case 3: return "quạt";
    default: return "";
  }
}

void initPins() {
  uint64_t st = strU64(store.getStr("st", "0"));
  String hs = store.getStr("hid", "");
  uint64_t hid = hs.length() ? strU64(hs) : ~0ULL;   // mạch mới: chưa gán chân nào, người dùng tự thêm thiết bị
  uint64_t lvh = strU64(store.getStr("lvh", "0")), lvp = strU64(store.getStr("lvp", "0"));
  nPins = 0;
  for (uint8_t k = 0; k < board->nPins && nPins < MAX_PINS; k++) {
    uint8_t g = board->pins[k];
    OutPin& p = pins[nPins];
    p.gpio = g;
    char kn[8], kv[8];
    snprintf(kn, sizeof(kn), "n%u", (unsigned)g);
    snprintf(kv, sizeof(kv), "v%u", (unsigned)g);
    p.name = store.getStr(kn, defaultName(k, g));
    p.voice = store.getStr(kv, defaultVoice(k));
    p.hidden = (hid >> g) & 1ULL;
    char ke[8];
    snprintf(ke, sizeof(ke), "e%u", (unsigned)g);
    String es = p.hidden ? String("") : store.getStr(ke, "");
    int sc = es.indexOf(';');
    p.volt = sc > 0 ? (uint16_t)es.substring(0, sc).toInt() : 0;
    p.dw = sc >= 0 ? (uint32_t)es.substring(sc + 1).toInt() : 0;
    p.uDay = p.uMon = p.uPrev = p.uTot = 0;
    p.uMs = 0;
    p.lv = p.hidden ? 0 : ((lvh >> g) & 1ULL) ? 1 : ((lvp >> g) & 1ULL) ? 2 : 0;
    p.on = restoreStates && ((st >> g) & 1ULL) && !p.hidden;
    p.tmrDur = 0;
    p.tmrStart = 0;
    p.tmrAct = false;
    applyPin(nPins);   // đặt mức trước rồi mới đổi chế độ chân → relay không nháy lúc khởi động
    nPins++;
  }
#if HTP_AC
  if (board->nPins >= 3 && nPins < MAX_PINS) {   // thiết bị ảo MÁY LẠNH (IR), mặc định chưa thêm
    OutPin& p = pins[nPins];
    p.gpio = AC_GPIO;
    p.name = store.getStr("n60", "Máy lạnh");
    p.voice = store.getStr("v60", "máy lạnh, điều hòa, điều hoà");
    p.hidden = store.getStr("acen", "0") != "1";
    String es = p.hidden ? String("") : store.getStr("e60", "");
    int sc = es.indexOf(';');
    p.volt = sc > 0 ? (uint16_t)es.substring(0, sc).toInt() : 0;
    p.dw = sc >= 0 ? (uint32_t)es.substring(sc + 1).toInt() : 0;
    p.uDay = p.uMon = p.uPrev = p.uTot = 0;
    p.uMs = 0;
    p.lv = 0;
    p.on = ((st >> AC_GPIO) & 1ULL) && !p.hidden;   // luôn nhớ (mạch khởi động lại thì máy lạnh vẫn chạy), không phát IR lúc khởi động
    p.tmrDur = 0;
    p.tmrStart = 0;
    p.tmrAct = false;
    nPins++;
  }
#endif
}

// ======================= LỊCH HẸN =======================
void loadSched() {
  nSch = (uint8_t)(store.getBytes("sch", sch, sizeof(sch)) / sizeof(Sched));
}
void saveSched() {
  if (nSch == 0) store.remove("sch");
  else store.putBytes("sch", sch, nSch * sizeof(Sched));
}

void schedTask() {
  uint32_t now = millis();
  if (now - lastSchedCheck < 1000) return;
  lastSchedCheck = now;
  struct tm ti;
  if (!timeOk(ti)) return;
  int32_t key = ti.tm_yday * 1440 + ti.tm_hour * 60 + ti.tm_min;
  if (key == lastSchedKey) return;
  lastSchedKey = key;
  for (uint8_t s = 0; s < nSch; s++) {
    const Sched& x = sch[s];
    if (!x.en || !((x.days >> ti.tm_wday) & 1)) continue;
    if (x.hh == ti.tm_hour && x.mm == ti.tm_min) {
      int i = idxOfGpio(x.gpio);
      if (i >= 0) {
        setPin(i, x.act == 1);
        Serial.printf("[LICH] %02d:%02d GPIO%u -> %s\n", x.hh, x.mm, (unsigned)x.gpio, x.act ? "BAT" : "TAT");
      }
    }
  }
}

void timersTask() {
  uint32_t now = millis();
  for (uint8_t i = 0; i < nPins; i++) {
    if (pins[i].tmrDur && now - pins[i].tmrStart >= pins[i].tmrDur) {
      pins[i].tmrDur = 0;
      setPinEx(i, pins[i].tmrAct, true);
      Serial.printf("[HEN GIO] GPIO%u -> %s\n", (unsigned)pins[i].gpio, pins[i].tmrAct ? "BAT" : "TAT");
    }
  }
}

// ======================= ĐÈN BÁO =======================
void ledOut(uint8_t r, uint8_t g, uint8_t b) {
  if (board->led == LED_WS2812) {
#if defined(ESP32)
    rgbLedWrite(board->ledPin, r, g, b);
#endif
  } else if (board->led == LED_SINGLE) {
    uint8_t v = r > g ? r : g;
    if (b > v) v = b;
    analogWrite(board->ledPin, board->ledLow ? 255 - v : v);
  }
}

void hsvToRgb(uint16_t h, uint8_t& r, uint8_t& g, uint8_t& b) {
  uint8_t region = h / 60;
  uint8_t rem = (uint8_t)((h % 60) * 255 / 60);
  switch (region) {
    case 0: r = 255; g = rem; b = 0; break;
    case 1: r = 255 - rem; g = 255; b = 0; break;
    case 2: r = 0; g = 255; b = rem; break;
    case 3: r = 0; g = 255 - rem; b = 255; break;
    case 4: r = rem; g = 0; b = 255; break;
    default: r = 255; g = 0; b = 255 - rem; break;
  }
}

void ledTask() {
  uint32_t now = millis();
  if (now - lastLed < 25) return;
  lastLed = now;
  uint8_t r = 0, g = 0, b = 0;
  const char* st;
  const char* pat = "on";
  if (rgbMode != RGB_STATUS && now - testStart > TEST_TIMEOUT_MS) rgbMode = RGB_STATUS;

  if (rgbMode == RGB_TEST) {
    r = (uint16_t)tR * tBr / 255; g = (uint16_t)tG * tBr / 255; b = (uint16_t)tB * tBr / 255;
    st = "test";
  } else if (rgbMode == RGB_RAINBOW) {
    uint8_t rr, gg, bb;
    hsvToRgb((now / 15) % 360, rr, gg, bb);
    r = (uint16_t)rr * tBr / 255; g = (uint16_t)gg * tBr / 255; b = (uint16_t)bb * tBr / 255;
    st = "rainbow";
  } else if (staUp()) {
    if (now - ledWakeAt < STANDBY_MS) { g = ledLevel; st = "green"; }
    else { st = "standby"; pat = "off"; }
  } else if (tryState == TRY_RUN || (apOn && apClients > 0)) {
    r = ledLevel; g = (ledLevel * 55 + 50) / 100; st = "yellow"; pat = "fast";
  } else {
    r = ledLevel; st = "red"; pat = "slow";
  }

  // Màu thật đang xuất: LED đơn thì nháy theo trạng thái
  uint8_t pr = r, pg = g, pb = b;
  if (board->led == LED_SINGLE) {
    bool lit = true;
    if (pat[0] == 's') lit = (now % 2000) < 150;       // nháy chậm
    else if (pat[0] == 'f') lit = (now % 400) < 200;   // nháy nhanh
    if (!lit) pr = pg = pb = 0;
  }
  if (pr != outR || pg != outG || pb != outB) {
    ledOut(pr, pg, pb);
    outR = pr; outG = pg; outB = pb;
  }
  bool changed = st != rgbState || (rgbMode != RGB_RAINBOW && (r != logR || g != logG || b != logB));
  rgbState = st; rgbPat = pat;
  logR = r; logG = g; logB = b;
  if (changed) markState();
}

// ======================= WIFI =======================
// Nguồn yếu (sụt áp khi phát WiFi) -> giảm công suất phát
// ESP32-C3: ăng-ten nhỏ, mỗi mạch hợp một mức phát khác nhau. Bắt đầu ở 8,5 dBm, dò tới mức giữ được WiFi 2 phút
// thì NHỚ mức đó (cả khi mất điện). Đang chạy tốt mà rớt một lần thì giữ nguyên mức, không đổi lung tung.
#if defined(ESP32)
volatile uint8_t wifiWhy = 0;     // lý do rớt WiFi gần nhất (mã của ESP-IDF)
uint8_t txStep = 0;
bool txProven = false;            // mức đang dùng đã từng giữ WiFi được 2 phút
uint8_t kickN = 0, shortSess = 0; // số lần nối lại chưa được / số lần vào được rồi rớt ngay (dưới 2 phút)
uint32_t staUpAt = 0;
#define TX_STABLE_MS 120000UL
const wifi_power_t TX_STEPS[] = {WIFI_POWER_8_5dBm, WIFI_POWER_11dBm, WIFI_POWER_15dBm, WIFI_POWER_5dBm, WIFI_POWER_19_5dBm};
const char* const TX_NAMES[] = {"8,5", "11", "15", "5", "19,5"};
#define TX_COUNT (sizeof(TX_STEPS) / sizeof(TX_STEPS[0]))
#endif
uint32_t lastKick = 0;
void applyTxPower() {
#if defined(ESP32)
#if CONFIG_IDF_TARGET_ESP32C3
  WiFi.setTxPower(TX_STEPS[txStep % TX_COUNT]);
  return;
#endif
#endif
  if (!lowTx) return;
#if defined(ESP8266)
  WiFi.setOutputPower(11.0f);
#else
  WiFi.setTxPower(WIFI_POWER_11dBm);
#endif
}

#if defined(ESP32)
// Đổi sang mức phát kế tiếp. Nguồn từng bị sụt áp thì không dùng các mức mạnh (15 và 19,5 dBm)
void nextTxPower() {
#if CONFIG_IDF_TARGET_ESP32C3
  do txStep = (txStep + 1) % TX_COUNT; while (lowTx && (txStep == 2 || txStep == 4));
  txProven = false;
  shortSess = 0;
  Serial.printf("[WIFI] Doi muc phat sang %s dBm\n", TX_NAMES[txStep]);
#endif
}
#endif

// Phản hồi nhanh: TẮT chế độ ngủ WiFi (modem sleep). Mặc định ESP8266/ESP32 ngủ giữa các nhịp
// beacon của router nên lệnh bật/tắt tới mạch bị giữ lại 0,1–3 giây (rõ nhất trên ESP8266).
void wifiFast() {
#if defined(ESP8266)
  WiFi.setSleepMode(WIFI_NONE_SLEEP);
#else
  WiFi.setSleep(false);
#endif
}

// Bắt đầu nối WiFi. ESP32 core 3.x: thư viện để trống kiểu WPA3 nên cục phát WPA3 đời mới (chỉ nhận H2E) từ chối
// với mã 210 → đặt nhận cả hai kiểu rồi mới nối. Không đổi gì với WiFi WPA2 thường.
void staConnect(const String& ssid, const String& pass) {
#if defined(ESP32) && defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  WiFi.begin(ssid.c_str(), pass.c_str(), 0, nullptr, false);
  wifi_config_t c;
  if (esp_wifi_get_config(WIFI_IF_STA, &c) == ESP_OK) {
    c.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    esp_wifi_set_config(WIFI_IF_STA, &c);
  }
  esp_wifi_connect();
#else
  WiFi.begin(ssid.c_str(), pass.c_str());
#endif
}

#if defined(ESP32)
// Thấy WiFi mà không khớp bảo mật (mã 210, 211): quét một lần và in ra WiFi nhà đang dùng kiểu gì
void wifiSecDiag() {
  static bool done = false;
  if (done) return;
  done = true;
  const int n = WiFi.scanNetworks();
  for (int i = 0; i < n; i++) {
    if (WiFi.SSID(i) != wSsid) continue;
    const int t = (int)WiFi.encryptionType(i);
    Serial.printf("[WIFI]   \"%s\" kenh %d, song %d dBm, bao mat %d%s\n", wSsid.c_str(), (int)WiFi.channel(i), (int)WiFi.RSSI(i), t,
                  t == 0 && wPass.length() ? " = WiFi KHONG co mat khau, nhung mach dang luu mat khau -> cai lai WiFi, bo trong mat khau"
                  : t != 0 && !wPass.length() ? " = WiFi CO mat khau, nhung mach chua co mat khau -> cai lai WiFi" : "");
  }
  WiFi.scanDelete();
}
#endif

void beginSta() {
  if (!wSsid.length()) return;
  applyTxPower();
  wifiFast();
  staPaused = false;
  staConnect(wSsid, wPass);
  applyTxPower();
  lastKick = millis();
}
// Chưa vào được WiFi: in lý do, đổi mức phát rồi nối lại từ đầu (tự nối lại của thư viện bỏ cuộc với vài loại lỗi)
void kickSta() {
#if defined(ESP32)
  const uint8_t w = wifiWhy;
  Serial.printf("[WIFI] Chua vao duoc \"%s\", ma ly do %u%s -> thu lai\n", wSsid.c_str(), (unsigned)w,
                w == 201 ? " (khong thay ten WiFi nay)" : w == 210 || w == 211 ? " (thay WiFi nhung khong khop kieu bao mat)" : w == 15 || w == 202 || w == 204 ? " (thuong la sai mat khau WiFi)" : "");
  kickN++;
  // 201 = không thấy tên WiFi (thường là modem đang tắt), 210–212 = không khớp bảo mật: không phải lỗi mức phát nên đổi thưa hơn
  if (w < 210 || w > 212) { if (txProven ? kickN % 3 == 0 : (w != 201 || kickN % 2 == 0)) nextTxPower(); }
#endif
  WiFi.disconnect(false);
#if defined(ESP32)
  if (w == 210 || w == 211) wifiSecDiag();
#endif
  delay(100);
  beginSta();
}

// Mật khẩu WiFi (WPA2) chỉ nhận 8–63 ký tự ASCII in được
bool apPassOk() {
  if (!AP_USE_PASSWORD || devPass.length() < 8 || devPass.length() > 63) return false;
  for (size_t i = 0; i < devPass.length(); i++) {
    uint8_t c = (uint8_t)devPass[i];
    if (c < 32 || c > 126) return false;
  }
  return true;
}

void startAP(uint32_t autoStopMs) {
  if (!apOn) {
    WiFi.mode(WIFI_AP_STA);
    String ssid = apSsid();
    if (apPassOk()) WiFi.softAP(ssid.c_str(), devPass.c_str());
    else {
      WiFi.softAP(ssid.c_str());
      if (AP_USE_PASSWORD) Serial.println("[WIFI] Mat khau co dau/ky tu dac biet hoac > 63 ky tu -> WiFi cai dat de mo (web van can mat khau)");
    }
    applyTxPower();
    delay(100);
    dns.setErrorReplyCode(DNSReplyCode::NoError);
    dns.start(53, "*", WiFi.softAPIP());
    apOn = true;
    Serial.printf("[WIFI] Phat WiFi cai dat: %s  ->  http://%s\n", ssid.c_str(), WiFi.softAPIP().toString().c_str());
  }
  apStopAt = autoStopMs ? millis() + autoStopMs : 0;
  ledWake();
  markState();
}

void stopAP() {
  if (!apOn) return;
  dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  applyTxPower();
  apOn = false;
  apStopAt = 0;
  apClients = 0;
  Serial.println("[WIFI] Tat WiFi cai dat");
  markState();
}

bool ntpStarted = false;
void startNtp() {
  if (ntpStarted) return;
  ntpStarted = true;
#if defined(ESP8266)
  configTime(TZ_INFO, "pool.ntp.org", "time.google.com");
#else
  configTzTime(TZ_INFO, "pool.ntp.org", "time.google.com", "vn.pool.ntp.org");
#endif
}

void printLink() {
  Serial.println("\n==================================================");
  Serial.println("MO LINK NAY TREN DIEN THOAI DE THEM MACH VAO APP:");
  Serial.printf("%s#k=%s%s%s\n", appUrl.c_str(), devKey.c_str(), wssUrl == "wss://broker.emqx.io:8084/mqtt" ? "" : "&w=", wssUrl == "wss://broker.emqx.io:8084/mqtt" ? "" : wssUrl.c_str());
  Serial.printf("Ma thiet bi (app): %s\n", devKey.c_str());
  Serial.println("==================================================\n");
}

void onStaUp() {
  wifiFast();
  startNtp();
  Serial.printf("[WIFI] Da ket noi %s, IP: %s  ->  http://%s.local\n", WiFi.SSID().c_str(), WiFi.localIP().toString().c_str(), hostName.c_str());
  Serial.printf("[WIFI] Song: %d dBm (tren -70 la tot, duoi -80 la yeu)\n", (int)WiFi.RSSI());
  if (mdnsOn) MDNS.end();
  mdnsOn = MDNS.begin(hostName.c_str());
  if (mdnsOn) MDNS.addService("http", "tcp", 80);
  printLink();
  lastMqttTry = 0;
  mqttBack = 5000;
  lastAliveAt = millis();
  ledWake();
  markState();
}

void startTry(const String& ssid, const String& pass) {
  trySsid = ssid;
  tryPass = pass;
  tryState = TRY_RUN;
  tryStart = millis();
  tryMsg = "";
  WiFi.disconnect(false);
  delay(50);
  staPaused = false;
  staConnect(trySsid, tryPass);
  applyTxPower();
  Serial.printf("[WIFI] Thu ket noi: %s\n", trySsid.c_str());
  markState();
}

void netTask() {
  uint32_t now = millis();
  bool up = staUp();

  if (apOn && now - lastApCheck > 500) {
    lastApCheck = now;
    uint8_t c = WiFi.softAPgetStationNum();
    if (c != apClients) { apClients = c; markState(); }
  }

  // Mật khẩu mới kết nối thành công -> lưu lại
  if (tryState == TRY_RUN && up && WiFi.SSID() == trySsid) {
    tryState = TRY_OK;
    wSsid = trySsid;
    wPass = tryPass;
    store.putStr("ssid", wSsid);
    store.putStr("pass", wPass);
    Serial.printf("[WIFI] Da LUU WiFi \"%s\" - mat dien van nho, chi xoa khi bam Quen WiFi\n", wSsid.c_str());
    tryMsg = WiFi.localIP().toString();
    if (apOn) apStopAt = now + AP_KEEP_MS;
    markState();
  }

  if (up && !staWasUp) {
    staWasUp = true;
    bootConnecting = false;
#if defined(ESP32)
    staUpAt = now;
    kickN = 0;
#endif
    if (apOn) apStopAt = now + AP_KEEP_MS;
    onStaUp();
  } else if (!up && staWasUp) {
    staWasUp = false;
    lastStaRetry = now;
#if defined(ESP32)
    Serial.printf("[WIFI] Mat ket noi sau %lu giay, ma ly do %u\n", (unsigned long)((now - staUpAt) / 1000), (unsigned)wifiWhy);
    if (now - staUpAt >= TX_STABLE_MS) shortSess = 0;
    else if (++shortSess >= 2) { nextTxPower(); applyTxPower(); }   // vào được mà cứ rớt ngay: mức phát này không hợp
#else
    Serial.println("[WIFI] Mat ket noi");
#endif
    lastKick = millis();   // vừa rớt: để thư viện tự nối lại (1–4 giây), 20 giây chưa được mới nối lại từ đầu
    ledWake();
    markState();
  }

#if CONFIG_IDF_TARGET_ESP32C3
  if (up && staWasUp && !txProven && millis() - staUpAt >= TX_STABLE_MS) {   // giữ được 2 phút: nhớ mức phát này
    txProven = true;
    shortSess = 0;
    if (getNum("txstep", -1) != txStep) putNum("txstep", txStep);
    Serial.printf("[WIFI] Muc phat %s dBm chay on -> da nho\n", TX_NAMES[txStep]);
  }
#endif

  if (!up && !apOn && wSsid.length() && tryState != TRY_RUN && !staPaused && (int32_t)(millis() - lastKick) > (int32_t)STA_KICK_MS) kickSta();

  // Khởi động có WiFi đã lưu: chờ modem (mất điện cả nhà thì modem lên chậm) rồi mới phát WiFi cài đặt
  if (bootConnecting && !up && now - connectStart > STA_WAIT_SAVED_MS) {
    bootConnecting = false;
    lastStaRetry = now;
    Serial.printf("[WIFI] Chua vao duoc \"%s\" -> phat WiFi cai dat, van tu thu lai moi 30 giay (WiFi da luu KHONG bi xoa)\n", wSsid.c_str());
    startAP(0);
  }

  if (tryState == TRY_RUN && now - tryStart > STA_TIMEOUT_MS) {
    tryState = TRY_FAIL;
    wl_status_t s = WiFi.status();
    tryMsg = (s == WL_NO_SSID_AVAIL) ? "Không tìm thấy WiFi này" : "Sai mật khẩu hoặc WiFi không phản hồi";
    WiFi.disconnect(false);
    staPaused = true;
    if (wSsid.length()) beginSta();
    markState();
  }

  if (!up && !apOn && !bootConnecting && tryState != TRY_RUN && now - lastStaRetry > STA_WAIT_SAVED_MS) startAP(0);

  if (apOn && !up && tryState != TRY_RUN) {
    // Có người đang cài WiFi thì tạm ngừng dò WiFi nhà (dò làm trang cài đặt bị đứng). Nhưng điện thoại hay TỰ vào
    // WiFi htp.phuc-XXXX đã lưu: 3 phút không ai mở trang thì vẫn phải dò, nếu không mạch nằm ngoài mạng mãi.
    if (apClients > 0 && (!wSsid.length() || (lastWebAt && now - lastWebAt < 180000))) {
      if (!staPaused) { WiFi.disconnect(false); staPaused = true; }
    } else if (wSsid.length() && now - lastStaRetry > STA_RETRY_MS) {
      lastStaRetry = now;
      kickSta();
    }
  }

  // Báo "đã nối WiFi" mà 20 phút không liên lạc được với ai (modem treo, khởi động lại…): nối lại WiFi từ đầu
  if (up && mqEn && !apOn && tryState != TRY_RUN && (int32_t)(millis() - lastAliveAt) > 1200000L) {   // millis() mới: onStaUp vừa đặt lastAliveAt SAU now, trừ ra số âm là ngắt nhầm
    lastAliveAt = millis();
    Serial.println("[WIFI] 20 phut khong lien lac duoc -> noi lai WiFi");
    WiFi.disconnect(false);
    delay(50);
    beginSta();
  }

  if (apOn && up && apStopAt && (int32_t)(now - apStopAt) >= 0 && tryState != TRY_RUN) stopAP();
  if (apOn && !up && apStopAt) apStopAt = 0;
}

// ======================= JSON =======================
String rgbJson() {
  String s = "{\"mode\":\"";
  s += rgbMode == RGB_TEST ? "test" : (rgbMode == RGB_RAINBOW ? "rainbow" : "status");
  s += "\",\"st\":\""; s += rgbState;
  s += "\",\"pat\":\""; s += rgbPat;
  s += "\",\"kind\":\""; s += board->led == LED_WS2812 ? "ws2812" : (board->led == LED_SINGLE ? "single" : "none");
  s += "\",\"pin\":"; s += (int)board->ledPin;
  s += ",\"r\":"; s += logR; s += ",\"g\":"; s += logG; s += ",\"b\":"; s += logB;
  s += ",\"tr\":"; s += tR; s += ",\"tg\":"; s += tG; s += ",\"tb\":"; s += tB; s += ",\"tbr\":"; s += tBr;
  uint32_t now = millis();
  long standby = (staUp() && rgbMode == RGB_STATUS && now - ledWakeAt < STANDBY_MS) ? (long)((STANDBY_MS - (now - ledWakeAt)) / 1000) : -1;
  uint32_t el = now - testStart;
  long testLeft = rgbMode != RGB_STATUS ? (long)((el >= TEST_TIMEOUT_MS ? 0UL : TEST_TIMEOUT_MS - el) / 1000UL) : -1;
  s += ",\"standby\":"; s += standby;
  s += ",\"testLeft\":"; s += testLeft;
  s += ",\"lv\":"; s += ledLevel;
  s += "}";
  return s;
}

String statusJson() {
  String s;
  s.reserve(1600);
  struct tm ti;
  bool tok = timeOk(ti);
  char tbuf[24] = "";
  if (tok) strftime(tbuf, sizeof(tbuf), "%H:%M:%S", &ti);
  s += "{\"ok\":true,\"t\":\""; s += tbuf;
  s += "\",\"tok\":"; s += tok ? 1 : 0;
  if (tok) { s += ",\"wday\":"; s += ti.tm_wday; }
  s += ",\"up\":"; s += (unsigned long)(millis() / 1000);
  s += ",\"heap\":"; s += (unsigned long)ESP.getFreeHeap();
  s += ",\"chip\":\"" HTP_CHIP "\",\"board\":\""; s += board->id; s += "\"";

  bool up = staUp();
  s += ",\"wifi\":{\"sta\":"; s += up ? 1 : 0;
  s += ",\"ssid\":\""; s += jsonEsc(up ? WiFi.SSID() : wSsid);
  s += "\",\"ip\":\""; s += up ? WiFi.localIP().toString() : String("");
  s += "\",\"rssi\":"; s += up ? (long)WiFi.RSSI() : 0L;
  s += ",\"saved\":"; s += wSsid.length() ? 1 : 0;
  s += ",\"ap\":"; s += apOn ? 1 : 0;
  s += ",\"apSsid\":\""; s += jsonEsc(apSsid());
  s += "\",\"apIp\":\""; s += apOn ? WiFi.softAPIP().toString() : String("");
  s += "\",\"apClients\":"; s += apClients;
  s += ",\"apPw\":"; s += apPassOk() ? 1 : 0;
  s += ",\"try\":\"";
  s += tryState == TRY_RUN ? "run" : tryState == TRY_OK ? "ok" : tryState == TRY_FAIL ? "fail" : "idle";
  s += "\",\"trySsid\":\""; s += jsonEsc(trySsid);
  s += "\",\"tryMsg\":\""; s += jsonEsc(tryMsg);
  s += "\",\"host\":\""; s += hostName; s += ".local\"}";

  s += ",\"mqtt\":{\"en\":"; s += mqEn ? 1 : 0; s += ",\"conn\":"; s += mqtt.connected() ? 1 : 0; s += "}";
  s += ",\"rgb\":"; s += rgbJson();
#if HTP_AC
  if (acOn()) s += acStatusJson();
#endif

  s += ",\"pins\":[";
  uint32_t now = millis();
  for (uint8_t i = 0; i < nPins; i++) {
    if (i) s += ',';
    s += "{\"g\":"; s += pins[i].gpio;
    s += ",\"on\":"; s += pins[i].on ? 1 : 0;
    long left = pins[i].tmrDur ? (long)((pins[i].tmrDur - (now - pins[i].tmrStart)) / 1000) : 0;
    s += ",\"tm\":"; s += left;
    s += ",\"ta\":"; s += pins[i].tmrAct ? 1 : 0;
    s += "}";
  }
  s += "]}";
  return s;
}

String configJsonL(bool local) {
  String s;
  s.reserve(3200);
  s += "{\"ok\":true,\"name\":\""; s += jsonEsc(devName);
  s += "\",\"fw\":\"" FW_VERSION "\",\"key\":\""; s += devKey;
  s += "\",\"restore\":"; s += restoreStates ? 1 : 0;
  s += ",\"wake\":\""; s += jsonEsc(wakeWords);
  s += "\",\"ledlv\":"; s += ledLevel;
  s += ",\"rgbPin\":"; s += (int)board->ledPin;
  s += ",\"appurl\":\""; s += jsonEsc(appUrl);
  s += "\",\"wsurl\":\""; s += jsonEsc(wssUrl);
  s += "\",\"defpw\":"; s += devPass == DEFAULT_PASSWORD_HINT ? 1 : 0;
  s += ",\"lowtx\":"; s += lowTx ? 1 : 0;
  s += ",\"odr\":"; s += odOut ? 1 : 0;
  s += ",\"kwh\":"; s += kwhPrice.length() ? kwhPrice : String("0");
  s += ",\"apikey\":\""; if (local) s += apiKey;
  s += "\",\"boardName\":\""; s += jsonEsc(board->name);
  s += "\",\"host\":\""; s += hostName;
  s += ".local\",\"chip\":\"" HTP_CHIP "\",\"board\":\""; s += board->id;
  s += "\",\"chipInfo\":"; s += chipInfoJson();
  s += ",\"boards\":[";
  for (size_t i = 0; i < BOARD_COUNT; i++) {
    if (i) s += ',';
    s += "{\"id\":\""; s += BOARDS[i].id;
    s += "\",\"name\":\""; s += jsonEsc(BOARDS[i].name);
    s += "\",\"n\":"; s += BOARDS[i].nPins;
    s += ",\"note\":\""; s += jsonEsc(BOARDS[i].note);
    s += "\"}";
  }
  s += "],\"mqtt\":{\"en\":"; s += mqEn ? 1 : 0;
  s += ",\"host\":\""; s += jsonEsc(mqHost);
  s += "\",\"port\":"; s += mqPort;
  s += ",\"user\":\""; s += jsonEsc(mqUser);
  s += "\",\"hasPass\":"; s += mqPass.length() ? 1 : 0;
  s += ",\"tls\":"; s += mqTls ? 1 : 0;
  s += "},\"pins\":[";
  for (uint8_t i = 0; i < nPins; i++) {
    if (i) s += ',';
    s += "{\"g\":"; s += pins[i].gpio;
    s += ",\"l\":\""; s += pinLabel(pins[i].gpio);
    s += "\",\"n\":\""; s += jsonEsc(pins[i].name);
    s += "\",\"v\":\""; s += jsonEsc(pins[i].voice);
    s += "\",\"h\":"; s += pins[i].hidden ? 1 : 0;
    s += ",\"lv\":"; s += pins[i].lv;
#if HTP_AC
    if (pins[i].gpio == AC_GPIO) s += ",\"ac\":1";
    else if (acReserved(pins[i].gpio)) s += ",\"r\":1";
#endif
    if (pins[i].volt) { s += ",\"u\":"; s += pins[i].volt; }
    if (pins[i].dw) { s += ",\"w\":"; s += fixedStr((long)pins[i].dw, 1); }
    s += "}";
  }
  s += "]";
#if HTP_AC
  s += acConfigJson();
#endif
  s += "}";
  return s;
}

String schedJson() {
  String s = "{\"ok\":true,\"max\":";
  s += MAX_SCHED;
  s += ",\"list\":[";
  for (uint8_t i = 0; i < nSch; i++) {
    if (i) s += ',';
    s += "{\"id\":"; s += i;
    s += ",\"en\":"; s += sch[i].en;
    s += ",\"g\":"; s += sch[i].gpio;
    s += ",\"v\":"; s += sch[i].act;
    s += ",\"hh\":"; s += sch[i].hh;
    s += ",\"mm\":"; s += sch[i].mm;
    s += ",\"d\":"; s += sch[i].days;
    s += "}";
  }
  s += "]}";
  return s;
}

// Thời gian đã bật (giây) của từng thiết bị: d = hôm nay, m = tháng này, p = tháng trước, t = tổng
String usageJson() {
  usageTick();
  String s = "{\"ok\":true,\"day\":";
  s += (unsigned long)useKey;
  s += ",\"list\":[";
  bool first = true;
  for (uint8_t i = 0; i < nPins; i++) {
    if (pins[i].hidden) continue;
    if (!first) s += ',';
    first = false;
    s += "{\"g\":"; s += pins[i].gpio;
    s += ",\"d\":"; s += (unsigned long)pins[i].uDay;
    s += ",\"m\":"; s += (unsigned long)pins[i].uMon;
    s += ",\"p\":"; s += (unsigned long)pins[i].uPrev;
    s += ",\"t\":"; s += (unsigned long)pins[i].uTot;
    s += "}";
  }
  s += "]}";
  return s;
}

String errJson(const char* code, const String& msg) {
  String s = "{\"ok\":false,\"err\":\"";
  s += code;
  s += "\",\"msg\":\"";
  s += jsonEsc(msg);
  s += "\"}";
  return s;
}

// ======================= GIỌNG NÓI =======================
#if HTP_AC
// Đổi nhiệt độ/chế độ/quạt rồi phát (máy đang tắt thì chỉ lưu, lúc bật sẽ dùng)
// p: -1 = giữ nguyên, 0 = tắt, 1 = bật
String acApply(int p, bool& sent) {
  int i = acIdx();
  sent = false;
  if (i < 0) return "";
  if (p >= 0 && (bool)p != pins[i].on) {
    if (!acReady()) return "noir";
    setPinEx((uint8_t)i, p == 1, false);   // setPinEx tự phát IR kèm nhiệt độ/chế độ mới
    sent = true;
    return "";
  }
  if (pins[i].on) {
    if (!acReady()) return "noir";
    acSt.power = true;
    acSend();
    sent = true;
  } else {
    acSaveAt = millis() + 2000;
  }
  markState();
  return "";
}

// Câu lệnh giọng nói cho máy lạnh (Siri / API "say"): "máy lạnh 25 độ", "tăng nhiệt độ máy lạnh"…
// Trả về "" nếu câu không phải lệnh nhiệt độ/chế độ/quạt (để bộ hiểu bật/tắt thường xử lý)
String acSayCmd(const String& text) {
  int i = acIdx();
  if (i < 0 || pins[i].hidden) return "";
  std::string n = vm::normalize(std::string(text.c_str()));
  auto has = [&](const char* w) { return n.find(w) != std::string::npos; };
  bool named = has(" may lanh ") || has(" dieu hoa ");
  std::vector<std::string> ph = vm::splitPhrases(std::string(pins[i].name.c_str()) + "," + std::string(pins[i].voice.c_str()));
  for (const auto& x : ph) if (x.size() > 2 && n.find(x) != std::string::npos) named = true;
  int temp = -1, delta = 0, mode = -1, fan = -1;
  for (size_t k = 1; k + 1 < n.size(); k++) {   // "25 do", "nhiet do 25"
    if (n[k - 1] != ' ' || !isdigit((unsigned char)n[k])) continue;
    size_t e = k;
    while (e < n.size() && isdigit((unsigned char)n[e])) e++;
    int v = atoi(n.substr(k, e - k).c_str());
    bool deg = n.compare(e, 4, " do ") == 0, nd = k >= 9 && n.compare(k - 9, 9, "nhiet do ") == 0;
    if (v >= 16 && v <= 30 && (deg || nd)) temp = v;
    else if (v >= 1 && v <= 5 && deg && (has(" tang ") || has(" giam "))) delta = v;
  }
  if (has(" tang ")) delta = delta ? delta : 1;
  if (has(" giam ")) delta = -(delta ? delta : 1);
  if (has(" lanh hon ")) delta = -1;
  if (has(" nong hon ") || has(" am hon ")) delta = 1;
  if (has(" che do lanh ") || has(" lam lanh ")) mode = 1;
  else if (has(" che do quat ")) mode = 4;
  else if (has(" che do kho ") || has(" hut am ")) mode = 3;
  else if (has(" suoi ")) mode = 2;
  else if (has(" che do tu dong ")) mode = 0;
  if (has(" quat tu dong ")) fan = 0;
  else if (has(" quat manh nhat ") || has(" quat cuc manh ")) fan = 5;
  else if (has(" quat manh ") || has(" quat cao ")) fan = 4;
  else if (has(" quat vua ") || has(" quat trung binh ")) fan = 3;
  else if (has(" quat nhe ") || has(" quat thap ") || has(" quat yeu ")) fan = 2;
  if (!named && !(temp > 0 && (has(" nhiet do ") || n.find(" do ") != std::string::npos))) return "";
  if (!named) mode = fan = -1;   // chưa nói "máy lạnh": chỉ nhận lệnh nhiệt độ
  if (temp < 0 && !delta && mode < 0 && fan < 0) return "";
  int p = -1;
  if (has(" bat ") || has(" mo ")) p = 1;
  else if (has(" tat ")) p = 0;
  if (temp > 0) acSt.degrees = temp;
  if (delta) acSt.degrees = constrain((int)acSt.degrees + delta, 16, 30);
  if (mode >= 0) acSt.mode = (stdAc::opmode_t)mode;
  if (fan >= 0) acSt.fanspeed = (stdAc::fanspeed_t)fan;
  bool sent;
  String e = acApply(p, sent);
  if (e == "noir") return errJson("noir", "Chưa biết loại máy lạnh: bấm remote gốc 1 lần gần mắt thu");
  String msg = pins[i].name + ": " + String((int)acSt.degrees) + "°C";
  if (!pins[i].on) msg += " (máy đang tắt, đã lưu)";
  return String("{\"ok\":true,\"ac\":1,\"msg\":\"") + jsonEsc(msg) + "\"}";
}
#endif

String sayCmd(const String& text, bool requireWake) {
#if HTP_AC
  { String r = acSayCmd(text); if (r.length()) return r; }   // "máy lạnh 25 độ", "tăng nhiệt độ"…
#endif
  std::vector<vm::Target> t;
  t.reserve(nPins);
  for (uint8_t i = 0; i < nPins; i++)
    t.push_back({pins[i].hidden ? -1 : pins[i].gpio, pins[i].hidden ? std::string() : std::string(pins[i].name.c_str()),
                 pins[i].hidden ? std::string() : std::string(pins[i].voice.c_str()), pins[i].hidden});
  vm::Result r = vm::parse(std::string(text.c_str()), t, std::string(wakeWords.c_str()), requireWake);

  String heard = jsonEsc(String(r.heard.c_str()));
  if (r.err != vm::OK || r.idx.empty()) {
    const char* code = "nodevice";
    String msg = "Không tìm thấy thiết bị khớp câu lệnh";
    if (r.err == vm::E_NOWAKE) { code = "nowake"; msg = "Chưa nghe thấy từ đánh thức"; }
    else if (r.err == vm::E_NOACTION) { code = "noaction"; msg = "Hãy nói \"bật …\" hoặc \"tắt …\""; }
    else if (r.err == vm::E_SCHED) { code = "sched"; msg = "Câu hẹn giờ hãy nói trong app Trọng Phúc Smart"; }
    else if (r.err == vm::E_EMPTY) { code = "empty"; msg = "Không nghe rõ"; }
    String s = errJson(code, msg);
    s.remove(s.length() - 1);
    s += ",\"heard\":\""; s += heard; s += "\"}";
    return s;
  }

  bool on = r.action == 1;
  String names, list;
  for (size_t k = 0; k < r.idx.size(); k++) {
    uint8_t i = (uint8_t)r.idx[k];
    if (r.all && on && pins[i].gpio == AC_GPIO) continue;   // "bật tất cả" không bật máy lạnh
    setPin(i, on);
    if (k) list += ',';
    list += pins[i].gpio;
    if (k < 3) { if (k) names += ", "; names += pins[i].name; }
  }
  if (r.idx.size() > 3) { names += " và "; names += (int)(r.idx.size() - 3); names += " thiết bị khác"; }
  String msg = on ? "Đã bật " : "Đã tắt ";
  msg += r.all ? String("tất cả (") + (int)r.idx.size() + " thiết bị)" : names;
  Serial.printf("[GIONG NOI] '%s' -> %s\n", r.heard.c_str(), msg.c_str());

  String s = "{\"ok\":true,\"v\":";
  s += on ? 1 : 0;
  s += ",\"all\":"; s += r.all ? 1 : 0;
  s += ",\"pins\":["; s += list;
  s += "],\"msg\":\""; s += jsonEsc(msg);
  s += "\",\"heard\":\""; s += heard;
  s += "\"}";
  return s;
}

// ======================= XỬ LÝ LỆNH (HTTP + MQTT) =======================
String handleCmd(const Args& a, bool local) {
  String act = a.get("a", "status");

  if (act == "hello") return helloJson();
  if (act == "status") return statusJson();
  if (act == "config") return configJsonL(local);

  if (act == "passwd") {
    String np = secretField(a, "new", a.get("n"));
    if (np.length() < 8 || np.length() > 64) return errJson("bad", "Mật khẩu mới phải từ 8 đến 64 ký tự");
    pwPending = np;
    pwApplyAt = millis() + 600;  // trả lời xong mới đổi khoá
    return "{\"ok\":true}";
  }

  if (act == "set") {
    int i = idxOfGpio(a.getInt("gpio", -1));
    if (i < 0) return errJson("gpio", "Chân không hợp lệ");
#if HTP_AC
    if (pins[i].gpio == AC_GPIO && !acReady())
      return errJson("noir", "Chưa biết loại máy lạnh: bấm remote gốc 1 lần gần mắt thu, hoặc chọn loại máy trong phần sửa thiết bị");
#endif
    String v = a.get("v");
    bool on = (v == "t") ? !pins[i].on : (v == "1" || v == "on");
    setPin(i, on);
    return statusJson();
  }

  if (act == "all") {
    bool on = a.get("v") == "1" || a.get("v") == "on";
    for (uint8_t i = 0; i < nPins; i++)
      if (!pins[i].hidden && !(on && pins[i].gpio == AC_GPIO)) setPin(i, on);   // "Bật hết" không bật máy lạnh, "Tắt hết" có tắt
    return statusJson();
  }

  if (act == "timer") {
    int i = idxOfGpio(a.getInt("gpio", -1));
    if (i < 0) return errJson("gpio", "Chân không hợp lệ");
    long sec = a.has("sec") ? a.getInt("sec") : a.getInt("min") * 60;
    if (sec <= 0) pins[i].tmrDur = 0;
    else {
      if (sec > 7L * 24 * 3600) sec = 7L * 24 * 3600;
      pins[i].tmrStart = millis();
      pins[i].tmrDur = (uint32_t)sec * 1000UL;
      pins[i].tmrAct = a.get("v") == "1";
    }
    markState();
    return statusJson();
  }

  if (act == "say") return sayCmd(a.get("text"), a.get("w") == "1");

#if HTP_AC
  // Máy lạnh: a=ac&p=1|0|t|r&t=25&d=+1|-1&mode=cool|heat|dry|fan|auto&fan=auto|low|med|high|max&sw=1|0[&sync=1]
  //   p=r: gửi lại lệnh nguồn (máy lạnh lỡ lệnh vừa rồi), trạng thái trong app giữ nguyên
  //   sync=1: chỉ sửa trạng thái trong app cho khớp máy thật, không phát hồng ngoại
  if (act == "ac") {
    int i = acIdx();
    if (i < 0 || pins[i].hidden) return errJson("noac", "Mạch này chưa thêm máy lạnh");
    if (a.has("mode")) { int m = acFind(AC_MODES, 5, a.get("mode")); if (m < 0) return errJson("bad", "Chế độ không hợp lệ"); acSt.mode = (stdAc::opmode_t)m; }
    if (a.has("fan")) { int f = acFind(AC_FANS, 7, a.get("fan")); if (f < 0) return errJson("bad", "Tốc độ quạt không hợp lệ"); acSt.fanspeed = (stdAc::fanspeed_t)f; }
    if (a.has("t")) acSt.degrees = constrain(a.getInt("t", 25), 16L, 30L);
    if (a.has("d")) acSt.degrees = constrain((long)acSt.degrees + a.getInt("d", 0), 16L, 30L);
    if (a.has("sw")) acSt.swingv = a.get("sw") == "1" ? stdAc::swingv_t::kAuto : stdAc::swingv_t::kOff;
    String pv = a.get("p");
    int p = pv == "1" ? 1 : pv == "0" ? 0 : pv == "t" ? (pins[i].on ? 0 : 1) : -1;
    if (a.get("sync") == "1") {   // chỉ sửa trạng thái cho khớp máy thật, KHÔNG phát IR
      if (p >= 0) acSetPowerNoIr(p == 1);
      acPrev = acSt;
      acSrc = "sync";
      acSaveAt = millis() + 2000;
      markState();
      return statusJson();
    }
    if (pv == "r") {
      if (!acReady()) return errJson("noir", "Chưa biết loại máy lạnh: bấm remote gốc 1 lần gần mắt thu, hoặc chọn loại máy trong phần sửa thiết bị");
      if (!acPending()) {             // lệnh còn đang chờ gửi thì thôi, nó sẽ tự đi
        acPrev = acSt;
        acPrev.power = !acSt.power;
        acSend();
      }
      markState();
      return statusJson();
    }
    bool sent;
    if (acApply(p, sent) == "noir")
      return errJson("noir", "Chưa biết loại máy lạnh: bấm remote gốc 1 lần gần mắt thu, hoặc chọn loại máy trong phần sửa thiết bị");
    return statusJson();
  }

  // Học nút đảo gió từ remote gốc: a=aclearn&sw=1 (chờ mã ĐẢO) | sw=0 (chờ mã ĐỨNG YÊN) | sw=x (thôi) | sw=del (xoá mã đã học)
  if (act == "aclearn") {
    int i = acIdx();
    if (i < 0 || pins[i].hidden) return errJson("noac", "Mạch này chưa thêm máy lạnh");
    String v = a.get("sw");
    if (v == "del") { acSwing[0] = acSwing[1] = ""; store.remove("acsw0"); store.remove("acsw1"); acLearn = -1; }
    else if (v == "1" || v == "0") {
      if (!acRx) return errJson("norx", "Mạch chưa có mắt thu nên không học được");
      acLearn = v == "1" ? 1 : 0;
      acLearnAt = millis();
    } else acLearn = -1;
    markState();
    return statusJson();
  }

  // Cài máy lạnh: a=accfg&tx=4&rx=14&pr=WHIRLPOOL_AC|auto&model=2&gap=8 (giây chờ giữa hai lệnh nguồn)
  if (act == "accfg") {
    int i = acIdx();
    if (i < 0) return errJson("noac", "Loại mạch này không gắn được máy lạnh");
    bool repin = false;
    if (a.has("tx") || a.has("rx")) {
      long tx = a.has("tx") ? a.getInt("tx", -1) : acTxPin, rx = a.has("rx") ? a.getInt("rx", -1) : acRxPin;
      if (!acPinOk(tx, false)) return errJson("bad", "Chân phát IR không hợp lệ");
      if (!acPinOk(rx, true)) return errJson("bad", "Chân mắt thu không hợp lệ (ESP8266 không dùng D0)");
      if (tx == rx) return errJson("bad", "Chân phát và chân thu phải khác nhau");
      for (uint8_t j = 0; j < nPins; j++)
        if (!pins[j].hidden && pins[j].gpio != AC_GPIO && (pins[j].gpio == tx || pins[j].gpio == rx))
          return errJson("bad", "Chân " + pinLabel(pins[j].gpio) + " đang dùng cho " + pins[j].name);
      if (tx != acTxPin || rx != acRxPin) {
        repin = acRunning;            // IR đang chạy ở chân cũ → khởi động lại mạch
        acTxPin = (int8_t)tx;
        acRxPin = (int8_t)rx;
        store.putStr("actx", String(tx));
        store.putStr("acrx", String(rx));
      }
    }
    if (a.has("pr")) {
      String pr = a.get("pr");
      if (!pr.length() || pr == "auto") acSt.protocol = decode_type_t::UNKNOWN;
      else {
        decode_type_t t = strToDecodeType(pr.c_str());
        if (!IRac::isProtocolSupported(t)) return errJson("bad", "Loại máy lạnh này chưa hỗ trợ");
        if (t != acSt.protocol) acSt.model = 1;
        acSt.protocol = t;
      }
    }
    if (a.has("model")) acSt.model = (int16_t)constrain(a.getInt("model", 1), -1L, 20L);
    if (a.has("gap")) { acGap = (uint8_t)constrain(a.getInt("gap", 8), 0L, 60L); store.putStr("acgap", String((int)acGap)); }
    { bool pw = acPrev.power; acPrev = acSt; acPrev.power = pw; }   // lệnh nguồn đang chờ gửi thì vẫn chờ
    acSaveNow();
    if (repin) rebootAt = millis() + 1500;
    markState();
    String s = configJsonL(local);
    if (repin) { s.remove(s.length() - 1); s += ",\"reboot\":1}"; }
    return s;
  }
#endif

  if (act == "pincfg") {
    int i = idxOfGpio(a.getInt("gpio", -1));
    if (i < 0) return errJson("gpio", "Chân không hợp lệ");
    if (a.has("hidden")) {
      bool h = a.get("hidden") == "1";
      if (!h && acReserved(pins[i].gpio)) return errJson("bad", "Chân này đang dùng cho máy lạnh (hồng ngoại)");
      if (h && !pins[i].hidden) {  // XOÁ thiết bị: tắt chân, xoá tên, câu lệnh, hẹn giờ, lịch của chân này
#if HTP_AC
        if (pins[i].gpio == AC_GPIO) acSetPowerNoIr(false); else   // xoá máy lạnh: không phát lệnh tắt
#endif
        setPin(i, false);
        pins[i].tmrDur = 0;
        pins[i].name = pins[i].gpio == AC_GPIO ? String("Máy lạnh") : String("GPIO ") + pins[i].gpio;
        pins[i].voice = "";
        pins[i].lv = 0;            // chân trống: trở về mặc định (tắt = thả nổi)
        pins[i].volt = 0;
        pins[i].dw = 0;
        clearUsage(i);
        saveUsage();
        applyPin(i);
        uint8_t k = 0;
        for (uint8_t x = 0; x < nSch; x++) if (sch[x].gpio != pins[i].gpio) sch[k++] = sch[x];
        if (k != nSch) { nSch = k; saveSched(); }
      }
      pins[i].hidden = h;
#if HTP_AC
      if (pins[i].gpio == AC_GPIO && !h) acStart();   // vừa thêm máy lạnh → bật IR ngay, không cần khởi động lại
#endif
    }
    if (a.has("name")) {
      String n = clipUtf8(a.get("name"), 48);
      pins[i].name = n.length() ? n : String("GPIO ") + pins[i].gpio;
    }
    long nu = a.has("u") ? parseFixed(a.get("u"), 0) : 0, nw = a.has("w") ? parseFixed(a.get("w"), 1) : 0;
    if (nu < 0 || nu > 1000 || nw < 0 || nw > 500000) return errJson("bad", "Điện áp hoặc công suất không hợp lệ");
    if (a.has("u")) pins[i].volt = (uint16_t)nu;
    if (a.has("w")) pins[i].dw = (uint32_t)nw;
    if (a.has("from")) {  // chuyển chân: mang theo số giờ đã dùng
      int j = idxOfGpio(a.getInt("from", -1));
      if (j >= 0 && j != i) {
        usageTick();
        pins[i].uDay = pins[j].uDay; pins[i].uMon = pins[j].uMon; pins[i].uPrev = pins[j].uPrev; pins[i].uTot = pins[j].uTot;
        clearUsage(j);
        saveUsage();
      }
    }
    if (a.has("voice")) pins[i].voice = clipUtf8(a.get("voice"), 160);
    if (a.has("lv") && !pins[i].hidden) {
      long lv = a.getInt("lv", 0);
      if (lv < 0 || lv > 2) return errJson("bad", "Mức kích không hợp lệ");
      if (pins[i].lv != (uint8_t)lv) { pins[i].lv = (uint8_t)lv; applyPin(i); }
    }
    savePinCfg(i);
    markState();
    return configJsonL(local);
  }

  if (act == "usage") return usageJson();

  if (act == "usage_reset") {
    int i = idxOfGpio(a.getInt("gpio", -1));
    if (i < 0) return errJson("gpio", "Chân không hợp lệ");
    usageTick();
    clearUsage(i);
    saveUsage();
    return usageJson();
  }

  if (act == "sched_list") return schedJson();

  if (act == "sched_add") {
    long g = a.getInt("gpio", -1), hh = a.getInt("hh", -1), mm = a.getInt("mm", -1), d = a.getInt("d", 127);
    if (idxOfGpio(g) < 0 || hh < 0 || hh > 23 || mm < 0 || mm > 59 || d <= 0 || d > 127)
      return errJson("bad", "Dữ liệu lịch không hợp lệ");
    long id = a.getInt("id", -1);
    Sched x = {1, (uint8_t)g, (uint8_t)(a.get("v") == "1" ? 1 : 0), (uint8_t)hh, (uint8_t)mm, (uint8_t)d};
    if (id >= 0 && id < nSch) sch[id] = x;
    else {
      if (nSch >= MAX_SCHED) return errJson("full", "Đã đủ số lịch tối đa");
      sch[nSch++] = x;
    }
    saveSched();
    lastSchedKey = -1;
    return schedJson();
  }

  if (act == "sched_del" || act == "sched_en") {
    long id = a.getInt("id", -1);
    if (id < 0 || id >= nSch) return errJson("bad", "Không tìm thấy lịch");
    if (act == "sched_del") {
      for (long k = id; k < nSch - 1; k++) sch[k] = sch[k + 1];
      nSch--;
    } else sch[id].en = a.get("en") == "1" ? 1 : 0;
    saveSched();
    return schedJson();
  }

  if (act == "rgb") {
    String m = a.get("mode", "status");
    if (a.has("br")) tBr = constrain(a.getInt("br"), 1, 255);
    if (m == "test") {
      tR = constrain(a.getInt("r"), 0, 255);
      tG = constrain(a.getInt("g"), 0, 255);
      tB = constrain(a.getInt("b"), 0, 255);
      rgbMode = RGB_TEST;
      testStart = millis();
    } else if (m == "rainbow") {
      rgbMode = RGB_RAINBOW;
      testStart = millis();
    } else {
      rgbMode = RGB_STATUS;
      ledWake();
    }
    lastLed = 0;
    ledTask();
    return String("{\"ok\":true,\"rgb\":") + rgbJson() + "}";
  }

  if (act == "settings") {
    if (a.has("kwh")) {
      long k = parseFixed(a.get("kwh"), 2);
      if (k < 0 || k > 10000000L) return errJson("bad", "Giá điện không hợp lệ");
      kwhPrice = fixedStr(k, 2);
      store.putStr("kwh", kwhPrice);
    }
    if (a.has("name")) { devName = clipUtf8(a.get("name"), 40); if (!devName.length()) devName = "htp.phuc"; store.putStr("name", devName); }
    if (a.has("restore")) { restoreStates = a.get("restore") == "1"; putNum("restore", restoreStates ? 1 : 0); }
    if (a.has("wake")) { wakeWords = clipUtf8(a.get("wake"), 80); store.putStr("wake", wakeWords); }
    if (a.has("ledlv")) { ledLevel = constrain(a.getInt("ledlv"), 1, 60); putNum("ledlv", ledLevel); ledWake(); }
    if (a.has("appurl")) { appUrl = clipUtf8(a.get("appurl"), 120); store.putStr("appurl", appUrl); }
    if (a.has("wsurl")) { wssUrl = clipUtf8(a.get("wsurl"), 120); store.putStr("wsurl", wssUrl); }
    if (a.has("lowtx")) { lowTx = a.get("lowtx") == "1"; store.putStr("lowtx", lowTx ? "1" : "0"); applyTxPower(); }
    if (a.has("odr")) { odOut = a.get("odr") == "1"; store.putStr("odr", odOut ? "1" : "0"); for (uint8_t i = 0; i < nPins; i++) applyPin(i); }
    markState();
    return configJsonL(local);
  }

  // ----- Các lệnh dưới đây chỉ dùng trong mạng nội bộ (web trên mạch) -----
  if (!local) return errJson("local_only", "Lệnh này chỉ dùng được trên web của mạch");

  if (act == "board") {
    const BoardProfile* b = findBoard(a.get("id"));
    if (!b) return errJson("bad", "Loại mạch không hợp lệ cho chip " HTP_CHIP);
    store.putStr("board", b->id);
    rebootAt = millis() + 1200;
    return "{\"ok\":true,\"reboot\":1}";
  }

  if (act == "mqtt") {
    if (a.has("en")) mqEn = a.get("en") == "1";
    if (a.has("host")) mqHost = clipUtf8(a.get("host"), 80);
    if (a.has("port")) mqPort = constrain(a.getInt("port"), 1, 65535);
    if (a.has("user")) mqUser = clipUtf8(a.get("user"), 64);
    if (a.has("pass") || a.has("pass_x")) mqPass = clipUtf8(secretField(a, "pass", a.get("n")), 64);
    if (a.has("tls")) mqTls = a.get("tls") == "1";
    putNum("mq_en", mqEn ? 1 : 0);
    store.putStr("mq_host", mqHost);
    putNum("mq_port", mqPort);
    store.putStr("mq_user", mqUser);
    store.putStr("mq_pass", mqPass);
    putNum("mq_tls", mqTls ? 1 : 0);
    mqtt.disconnect();
    lastMqttTry = 0;
    return configJsonL(local);
  }

  if (act == "newapikey") {
    apiKey = randKey(12);
    store.putStr("apikey", apiKey);
    return configJsonL(local);
  }

  if (act == "newkey") {
    devKey = randKey(10);
    store.putStr("key", devKey);
    mqtt.disconnect();
    lastMqttTry = 0;
    return configJsonL(local);
  }

  if (act == "wifi_scan") {
    if (!staUp() && !staPaused) { WiFi.disconnect(false); staPaused = true; }
    int n = WiFi.scanNetworks();
    String s = "{\"ok\":true,\"list\":[";
    int cnt = 0;
    for (int i = 0; i < n && cnt < 30; i++) {
      String ss = WiFi.SSID(i);
      if (!ss.length()) continue;
      if (cnt++) s += ',';
      s += "{\"ssid\":\""; s += jsonEsc(ss);
      s += "\",\"rssi\":"; s += (long)WiFi.RSSI(i);
      s += ",\"lock\":"; s += WiFi.encryptionType(i) == HTP_AUTH_OPEN ? 0 : 1;
      s += ",\"ch\":"; s += (long)WiFi.channel(i);
      s += "}";
    }
    s += "]}";
    WiFi.scanDelete();
    return s;
  }

  if (act == "wifi_save") {
    String ss = a.get("ssid");
    if (!ss.length()) return errJson("bad", "Chưa chọn WiFi");
    startTry(ss, secretField(a, "pass", a.get("n")));
    return "{\"ok\":true}";
  }

  if (act == "wifi_forget") {
    wSsid = ""; wPass = "";
    store.remove("ssid"); store.remove("pass");
    WiFi.disconnect(false);
    startAP(0);
    return statusJson();
  }

  if (act == "portal") { startAP(PORTAL_MANUAL_MS); return statusJson(); }

  if (act == "reboot") { rebootAt = millis() + 800; return "{\"ok\":true}"; }

  return errJson("unknown", "Lệnh không hợp lệ");
}

// ======================= WEB SERVER =======================
bool isIp(const String& h) {
  for (size_t i = 0; i < h.length(); i++) {
    char c = h[i];
    if (c != '.' && c != ':' && (c < '0' || c > '9')) return false;
  }
  return h.length() > 0;
}

void handleRoot() {
  lastWebAt = lastAliveAt = millis();
  server.sendHeader("Cache-Control", "no-cache");
  server.sendHeader("Content-Encoding", "gzip");
  server.send_P(200, "text/html; charset=utf-8", (PGM_P)INDEX_HTML_GZ, INDEX_HTML_GZ_LEN);
}

void handleApi() {
  Args a;
  String err;
  if (server.hasArg("plain")) {
    err = authSigned(server.arg("plain"), a, gHttp);         // app/web: lệnh có chữ ký
  } else {
    for (int i = 0; i < server.args(); i++) a.add(server.argName(i), server.arg(i));
    err = authApiKey(a, gHttp);                                  // Siri/tự động hoá: khoá API
  }
  lastWebAt = lastAliveAt = millis();
  // App gửi thẳng trong nhà kèm mã mạch: modem đổi IP giữa hai mạch thì không bật nhầm thiết bị của mạch kia
  if (!err.length() && a.has("k") && a.get("k") != devKey) err = errJson("board", "Địa chỉ này là mạch khác");
  String r = err.length() ? err : handleCmd(a, true);
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json; charset=utf-8", r);
}

void handleNotFound() {
  // Captive portal: mọi địa chỉ lạ đều chuyển về trang cài đặt
  String host = server.hostHeader();
  int colon = host.indexOf(':');
  if (colon > 0) host = host.substring(0, colon);
  if (apOn && !isIp(host) && host != hostName + ".local") {
    server.sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/", true);
    server.send(302, "text/plain", "");
    return;
  }
  server.send(404, "text/plain", "Not found");
}

void setupWeb() {
  server.on("/", HTTP_GET, handleRoot);
  server.on("/api", HTTP_ANY, handleApi);
  server.on("/favicon.ico", HTTP_GET, []() { server.send(204); });
  server.on("/manifest.webmanifest", HTTP_GET, []() {
    server.send(200, "application/manifest+json",
                "{\"name\":\"htp.phuc\",\"short_name\":\"htp.phuc\",\"start_url\":\"/\",\"display\":\"standalone\","
                "\"background_color\":\"#0a0f1c\",\"theme_color\":\"#0a0f1c\"}");
  });
  server.onNotFound(handleNotFound);
  server.begin();
}

// ======================= MQTT =======================
void onMqtt(char* topic, byte* payload, unsigned int len) {
  (void)topic;
  String body;
  body.reserve(len + 1);
  for (unsigned int i = 0; i < len; i++) body += (char)payload[i];
  Args a;
  String err = authSigned(body, a, gMqtt);
  String id = a.get("id");
  String resp = err.length() ? err : handleCmd(a, false);
  if (id.length()) resp = String("{\"id\":\"") + jsonEsc(id) + "\"," + resp.substring(1);
  resp = hmacHex(resp) + "|" + resp;  // ký trả lời: app biết chắc là mạch thật trả lời
  String t = topicBase() + "/resp";
  if (mqtt.publish(t.c_str(), (const uint8_t*)resp.c_str(), resp.length(), false)) return;
  // Không gửi được (câu trả lời quá dài hoặc thiếu bộ nhớ): báo lỗi ngắn thay vì im lặng để app khỏi chờ
  resp = String("{") + (id.length() ? String("\"id\":\"") + jsonEsc(id) + "\"," : String("")) + "\"ok\":false,\"err\":\"big\",\"msg\":\"Mạch không gửi được câu trả lời\"}";
  resp = hmacHex(resp) + "|" + resp;
  mqtt.publish(t.c_str(), (const uint8_t*)resp.c_str(), resp.length(), false);
}

void mqttTask() {
  if (!mqEn || !staUp() || !mqHost.length()) {
    if (mqtt.connected()) mqtt.disconnect();
    return;
  }
  uint32_t now = millis();
  if (!mqtt.connected()) {
    // Mất kết nối: thử lại sau 5, 10, 20, 40, rồi mỗi 60 giây. Mỗi lần thử mạch phải đứng chờ vài giây,
    // nên khi mất Internet mà thử dồn dập thì app gọi thẳng trong nhà cũng bị chậm.
    if (lastMqttTry && now - lastMqttTry < mqttBack) return;
    if (lastWebAt && now - lastWebAt < 3000 && now - lastMqttTry < mqttBack + 15000) return;   // đang có người bấm trong nhà: làm lệnh của họ trước
#if defined(ESP8266)
    netPlain.setTimeout(3000);
    netTls.setTimeout(6000);
#elif defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
    netPlain.setConnectionTimeout(6000);   // mặc định 3 giây: sóng chập chờn mất một gói là hỏng cả lần nối
#else
    netPlain.setTimeout(6);                // core 2.x (PlatformIO): tính bằng giây
#endif
    if (mqTls) netTls.setInsecure();
    mqtt.setClient(mqTls ? (Client&)netTls : (Client&)netPlain);
    mqtt.setServer(mqHost.c_str(), mqPort);
#if defined(ESP8266)
    WiFiClient::setDefaultNoDelay(true);   // gửi gói tin ngay, không gom (Nagle) → trả lời nhanh hơn
#endif
    String cid = String("htpphuc-") + devKey + "-" + String((uint32_t)(HTP_RANDOM() & 0xFFFF), HEX);
    String willT = topicBase() + "/online";
    bool ok = mqtt.connect(cid.c_str(),
                           mqUser.length() ? mqUser.c_str() : nullptr,
                           mqUser.length() ? mqPass.c_str() : nullptr,
                           willT.c_str(), 0, true, "0");
    lastMqttTry = millis() ? millis() : 1;                 // tính từ lúc thử xong
    if (ok) {
      mqttBack = 5000;
      if (!mqTls) netPlain.setNoDelay(true);
      mqtt.subscribe((topicBase() + "/cmd").c_str());
      mqtt.publish(willT.c_str(), "1", true);
      Serial.printf("[MQTT] Da ket noi %s:%u, topic: %s/#\n", mqHost.c_str(), (unsigned)mqPort, topicBase().c_str());
      markState();
    } else {
      mqttBack = mqttBack >= 40000 ? 60000 : mqttBack * 2;
      Serial.printf("[MQTT] Ket noi loi (%d), thu lai sau %lus\n", mqtt.state(), (unsigned long)(mqttBack / 1000));
      if (mqtt.state() == MQTT_CONNECT_FAILED) {   // -2: vào được WiFi mà không ra tới máy chủ → nói rõ kẹt ở đâu
        IPAddress ip;
        const bool dns = WiFi.hostByName(mqHost.c_str(), ip) == 1;
        Serial.printf("[MQTT] Song %d dBm | %s\n", (int)WiFi.RSSI(),
                      dns ? (String("tim ra may chu ") + ip.toString() + " nhung khong noi toi duoc").c_str()
                          : "khong tim ra may chu (WiFi khong co Internet hoac song qua yeu)");
      }
    }
    return;
  }
  mqtt.loop();
  lastAliveAt = now;
  if (now - lastStatePub > 60000) statePending = true;
  if (statePending && now - lastStatePub > 250) {
    String s = statusJson();
    s = hmacHex(s) + "|" + s;
    String t = topicBase() + "/state";
    mqtt.publish(t.c_str(), (const uint8_t*)s.c_str(), s.length(), true);
    statePending = false;
    lastStatePub = now;
  }
}

// ======================= NÚT BOOT / FLASH =======================
void buttonTask() {
  if (board->bootPin < 0) return;
  bool s = digitalRead(board->bootPin);
  uint32_t now = millis();
  if (!s && btnPrev) { btnDownAt = now; btnLongDone = false; btnResetDone = false; }
  if (!s && !btnResetDone && now - btnDownAt > 15000) {
    btnResetDone = true;
    store.remove("pw");
    applyPassword(DEVICE_PASSWORD);
    Serial.println("[NUT] Giu 15s -> mat khau ve lai mat khau trong code");
    for (int k = 0; k < 6; k++) { ledOut(k % 2 ? 0 : 40, 0, k % 2 ? 0 : 40); delay(120); }
    outR = outG = outB = 1;
  }
  if (!s && !btnLongDone && now - btnDownAt > 5000) {
    btnLongDone = true;
    Serial.println("[NUT] Giu 5s -> mo che do cai WiFi");
    startAP(staUp() ? PORTAL_MANUAL_MS : 0);
  }
  if (s && !btnPrev && !btnLongDone && now - btnDownAt > 40) {
    rgbMode = RGB_STATUS;
    ledWake();
  }
  btnPrev = s;
}

// ======================= SETUP / LOOP =======================
void loadSettings() {
  store.begin();
  devName = store.getStr("name", "htp.phuc");
  devKey = store.getStr("key", "");
  if (devKey.length() < 6) { devKey = randKey(10); store.putStr("key", devKey); }
  restoreStates = getNum("restore", 1) == 1;
  wakeWords = store.getStr("wake", "hey, hây, hê");
  ledLevel = constrain(getNum("ledlv", 10), 1, 60);
  appUrl = store.getStr("appurl", APP_URL);
  wssUrl = store.getStr("wsurl", MQTT_WSS);
  wSsid = store.getStr("ssid", "");
  wPass = store.getStr("pass", "");
#ifdef WIFI_SSID
  if (strlen(WIFI_SSID) && strcmp(WIFI_SSID, "TEN_WIFI")) {             // WiFi ghi trong config.h: dùng khi mới nạp hoặc khi config.h đổi WiFi
    String wb = sha16(WIFI_SSID "\n" WIFI_PASS);
    if (store.getStr("wfbase", "") != wb) {
      store.putStr("wfbase", wb);
      wSsid = WIFI_SSID; wPass = WIFI_PASS;
      store.putStr("ssid", wSsid); store.putStr("pass", wPass);
    }
  }
#endif
  mqEn = getNum("mq_en", 1) == 1;
  mqHost = store.getStr("mq_host", MQTT_HOST);
  mqPort = (uint16_t)getNum("mq_port", MQTT_PORT);
  mqUser = store.getStr("mq_user", MQTT_USER);
  mqPass = store.getStr("mq_pass", MQTT_PASS);
  mqTls = getNum("mq_tls", MQTT_TLS ? 1 : 0) == 1;

  // Mật khẩu: nạp code với mật khẩu khác -> bỏ mật khẩu đã đổi trên web
  String base = sha16(DEVICE_PASSWORD);
  if (store.getStr("pwbase", "") != base) { store.remove("pw"); store.putStr("pwbase", base); }
  applyPassword(store.getStr("pw", DEVICE_PASSWORD));
  kwhPrice = store.getStr("kwh", "");
  apiKey = store.getStr("apikey", "");
  if (apiKey.length() < 8) { apiKey = randKey(12); store.putStr("apikey", apiKey); }
}

#if defined(ESP32)
// "Out" do mạch khởi động lại hay do rớt WiFi: nhìn dòng này trên Serial là biết
const char* resetWhy() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "vua cap dien";
    case ESP_RST_BROWNOUT: return "SUT NGUON (nguon 5V yeu)";
    case ESP_RST_PANIC: return "LOI PHAN MEM (panic)";
    case ESP_RST_INT_WDT: case ESP_RST_TASK_WDT: case ESP_RST_WDT: return "TREO (watchdog)";
    case ESP_RST_SW: return "tu khoi dong lai theo lenh";
    default: return "nap code / nut RESET";
  }
}
#endif

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("\n===== htp.phuc Smart Switch v" FW_VERSION " – " HTP_CHIP " =====");

  loadSettings();
  odOut = store.getStr("odr", "1") == "1";
  chooseBoard();
#if HTP_AC
  acFromConfig();
#endif
  initPins();
  loadUsage();
  loadSched();
#if HTP_AC
  acLoad();
  #if defined(ESP32)
  if (acOn() && acPinOk(acTxPin, false)) { pinMode(acTxPin, OUTPUT); digitalWrite(acTxPin, LOW); }   // LED hồng ngoại tắt hẳn trong lúc chờ WiFi
  #endif
  #if defined(ESP8266)
  acStart();                          // ESP32: vào WiFi trước rồi mới bật hồng ngoại (xem loop)
  #endif
#endif
  if (board->bootPin >= 0) pinMode(board->bootPin, INPUT_PULLUP);
#if defined(ESP8266)
  analogWriteRange(255);
#endif
#if defined(ESP32)
  if (esp_reset_reason() == ESP_RST_BROWNOUT) {
    store.putStr("lowtx", "1");
    Serial.println("[NGUON] Lan truoc bi SUT NGUON -> tu giam cong suat WiFi. Nen doi cap/nguon 5V tot hon!");
  }
#endif
  lowTx = store.getStr("lowtx", "0") == "1";
#if defined(ESP32)
  Serial.printf("[KHOI DONG] Ly do: %s\n", resetWhy());
#endif
#if CONFIG_IDF_TARGET_ESP32C3
  {
    const long k = getNum("txstep", -1);
    if (k >= 0 && k < (long)TX_COUNT && !(lowTx && (k == 2 || k == 4))) { txStep = (uint8_t)k; txProven = true; }
    Serial.printf("[WIFI] Muc phat %s dBm%s\n", TX_NAMES[txStep], txProven ? " (da nho)" : "");
  }
#endif
  if (board->led == LED_SINGLE) pinMode(board->ledPin, OUTPUT);
  ledOut(ledLevel, 0, 0);  // đỏ / sáng: chưa kết nối
  outR = ledLevel; outG = 0; outB = 0;

  WiFi.persistent(false);
  hostName = String(HOST_PREFIX) + macSuffix(false);
#if defined(ESP8266)
  WiFi.mode(WIFI_STA);
  WiFi.hostname(hostName.c_str());
#else
  WiFi.setHostname(hostName.c_str());
  WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);      // nhà có nhiều cục phát trùng tên: chọn cục sóng mạnh nhất
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
  WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t info) { wifiWhy = info.wifi_sta_disconnected.reason; }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.mode(WIFI_STA);
#endif
  WiFi.setAutoReconnect(true);
  applyTxPower();
  if (wSsid.length()) {
    beginSta();
    bootConnecting = true;
    connectStart = millis();
    Serial.printf("[WIFI] WiFi da luu: \"%s\" -> dang ket noi (cho modem toi da 3 phut)...\n", wSsid.c_str());
  } else {
    startAP(0);
  }
  // Đồng bộ giờ Internet: gọi SAU khi vào WiFi nhà (xem onStaUp) – gọi sớm làm core 3.x báo lỗi lwIP

  mqtt.setBufferSize(HTP_MQTT_BUF);
  mqtt.setKeepAlive(30);
  mqtt.setSocketTimeout(5);
  mqtt.setCallback(onMqtt);

  setupWeb();
  Serial.printf("Loai mach: %s | So chan: %u | Ma thiet bi (app): %s\n", board->name, (unsigned)nPins, devKey.c_str());
  if (devPass == DEFAULT_PASSWORD_HINT) Serial.println("[CANH BAO] Dang dung mat khau mac dinh htp12345 - hay doi trong config.h hoac tren web!");
}

void loop() {
  if (Serial.available()) { while (Serial.available()) Serial.read(); printLink(); }   // gõ phím bất kỳ rồi Enter: in lại link
  if (apOn) dns.processNextRequest();
  server.handleClient();
#if defined(ESP8266)
  if (mdnsOn) MDNS.update();
#endif
  netTask();
  mqttTask();
  timersTask();
  schedTask();
  usageTask();
#if HTP_AC
  #if defined(ESP32)
  if (!acRunning && acOn() && (staUp() || apOn || millis() > STA_KICK_MS)) { static bool once = false; if (!once) { once = true; acStart(); } }
  #endif
  acTask();
#endif
  ledTask();
  buttonTask();
#if defined(ESP8266)
  {   // Bộ nhớ cạn liên tục 60 giây thì mạch sẽ không trả lời được nữa → lưu trạng thái rồi tự khởi động lại
    static uint32_t lowSince = 0;
    if (ESP.getFreeHeap() > 4000) lowSince = 0;
    else if (!lowSince) lowSince = millis() | 1;
    else if (!rebootAt && restoreStates && millis() - lowSince > 60000) {
      Serial.printf("[BO NHO] Con %u byte -> tu khoi dong lai\n", (unsigned)ESP.getFreeHeap());
      saveStates();
      rebootAt = millis() | 1;
    }
  }
#endif
  if (saveAt && (int32_t)(millis() - saveAt) >= 0) { saveAt = 0; saveStates(); if (useDirty) saveUsage(); }
  if (rebootAt && (int32_t)(millis() - rebootAt) >= 0) { usageTick(); saveUsage(); ESP.restart(); }
  if (pwApplyAt && (int32_t)(millis() - pwApplyAt) >= 0) {
    pwApplyAt = 0;
    store.putStr("pw", pwPending);
    applyPassword(pwPending);
    pwPending = "";
    Serial.println("[BAO MAT] Da doi mat khau thiet bi");
    markState();
  }
  delay(2);
}
