/*
  TEST WIFI ESP32-C3 SUPER MINI
  1. Quét các mạng WiFi xung quanh, in độ mạnh sóng (RSSI)
  2. Đo thời gian kết nối (5 lần, lấy trung bình)
  3. Đo tốc độ tải từ Internet
  4. In RSSI liên tục để bạn cầm board đi thử từng vị trí

  Arduino IDE:
  - Board: ESP32C3 Dev Module
  - USB CDC On Boot: Enabled   (không bật thì Serial Monitor trống)
  - Serial Monitor: 115200
  Gõ phím bất kỳ rồi Enter trong Serial Monitor để đo lại từ đầu.
*/

#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

// ====== SỬA 2 DÒNG NÀY ======
const char* WIFI_TEN     = "TEN_WIFI";
const char* WIFI_MATKHAU = "MAT_KHAU";
// ============================

// Nếu board không kết nối được dù đứng gần router, đổi thành true.
// Một số board Super Mini chạy ổn định hơn khi giảm công suất phát.
const bool GIAM_CONG_SUAT = false;

const int      SO_LAN_KET_NOI = 5;
const uint32_t CHO_KET_NOI_MS = 15000;
const uint32_t CHO_TAI_MS     = 15000;

const char* danhGia(int rssi) {
  if (rssi >= -50) return "RAT TOT";
  if (rssi >= -67) return "TOT";
  if (rssi >= -75) return "TAM DUOC";
  if (rssi >= -80) return "YEU";
  return "RAT YEU, DE ROT";
}

void batWifi() {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  // Khi nhiều cục phát trùng tên, chọn cục có sóng mạnh nhất
  WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
  if (GIAM_CONG_SUAT) WiFi.setTxPower(WIFI_POWER_8_5dBm);
}

void quetWifi() {
  Serial.println("\n===== 1. QUET WIFI XUNG QUANH =====");
  batWifi();
  int n = WiFi.scanNetworks();
  if (n <= 0) {
    Serial.println("Khong thay mang nao. Kiem tra anten hoac lai gan router.");
    return;
  }
  Serial.println("RSSI  Kenh  Ma cuc phat (BSSID)  Ten WiFi");
  for (int i = 0; i < n; i++) {
    Serial.printf("%4d  %4d  %s    %s%s\n",
                  (int)WiFi.RSSI(i), (int)WiFi.channel(i),
                  WiFi.BSSIDstr(i).c_str(), WiFi.SSID(i).c_str(),
                  WiFi.SSID(i) == WIFI_TEN ? "  <-- mang cua ban" : "");
  }
  WiFi.scanDelete();
}

// Trả về số mili giây để kết nối, hoặc -1 nếu thất bại
long ketNoi() {
  WiFi.disconnect(true);
  delay(500);
  batWifi();
  uint32_t t0 = millis();
  WiFi.begin(WIFI_TEN, WIFI_MATKHAU);
  while (WiFi.status() != WL_CONNECTED) {
    if (millis() - t0 > CHO_KET_NOI_MS) return -1;
    delay(10);
  }
  return millis() - t0;
}

void testKetNoi() {
  Serial.println("\n===== 2. THOI GIAN KET NOI =====");
  long tong = 0;
  int ok = 0;
  for (int i = 1; i <= SO_LAN_KET_NOI; i++) {
    long ms = ketNoi();
    if (ms < 0) {
      Serial.printf("Lan %d: THAT BAI\n", i);
    } else {
      Serial.printf("Lan %d: %ld ms, RSSI %d dBm\n", i, ms, (int)WiFi.RSSI());
      tong += ms;
      ok++;
    }
  }
  Serial.printf("Thanh cong: %d/%d lan\n", ok, SO_LAN_KET_NOI);
  if (ok > 0) Serial.printf("Trung binh: %ld ms\n", tong / ok);
  else Serial.println("Kiem tra ten, mat khau va song 2.4 GHz.");
}

// Trả về tốc độ Mbps, hoặc -1 nếu lỗi
float taiThu(NetworkClient& client, const char* url) {
  HTTPClient http;
  http.setConnectTimeout(8000);
  http.setTimeout(8000);
  if (!http.begin(client, url)) return -1;
  int ma = http.GET();
  if (ma != HTTP_CODE_OK) {
    Serial.printf("May chu tra ve ma %d\n", ma);
    http.end();
    return -1;
  }

  static uint8_t buf[4096];
  NetworkClient* s = http.getStreamPtr();
  int conLai = http.getSize();  // -1 nếu máy chủ không báo dung lượng
  uint32_t tong = 0;
  uint32_t t0 = millis();
  while (millis() - t0 < CHO_TAI_MS && conLai != 0) {
    int co = s->available();
    if (co > 0) {
      int doc = s->read(buf, min(co, (int)sizeof(buf)));
      if (doc > 0) {
        tong += doc;
        if (conLai > 0) conLai -= doc;
      }
    } else if (!s->connected()) {
      break;
    } else {
      delay(1);
    }
  }
  uint32_t ms = millis() - t0;
  http.end();
  if (tong == 0 || ms == 0) return -1;
  Serial.printf("Da tai %lu KB trong %.2f giay\n",
                (unsigned long)(tong / 1024), ms / 1000.0);
  return tong * 8.0f / ms / 1000.0f;
}

void testTocDo() {
  Serial.println("\n===== 3. TOC DO TAI =====");
  if (WiFi.status() != WL_CONNECTED && ketNoi() < 0) {
    Serial.println("Chua co WiFi, bo qua.");
    return;
  }
  float mbps;
  {
    WiFiClientSecure bao_mat;
    bao_mat.setInsecure();  // chỉ để đo tốc độ, không gửi dữ liệu riêng
    mbps = taiThu(bao_mat, "https://speed.cloudflare.com/__down?bytes=1000000");
  }
  if (mbps < 0) {
    Serial.println("Thu may chu du phong...");
    WiFiClient thuong;
    mbps = taiThu(thuong, "http://speedtest.tele2.net/1MB.zip");
  }
  if (mbps < 0) Serial.println("Khong do duoc. Kiem tra mang co Internet khong.");
  else Serial.printf("TOC DO: %.2f Mbps\n", mbps);
}

void chayTatCa() {
  quetWifi();
  testKetNoi();
  testTocDo();
  Serial.println("\n===== 4. THEO DOI SONG (go phim + Enter de do lai) =====");
}

void setup() {
  Serial.begin(115200);
  delay(3000);  // chờ mở Serial Monitor
  WiFi.persistent(false);
  chayTatCa();
}

void loop() {
  if (Serial.available()) {
    while (Serial.available()) Serial.read();
    chayTatCa();
  }
  if (WiFi.status() == WL_CONNECTED) {
    int r = WiFi.RSSI();
    Serial.printf("RSSI %d dBm  %s  (cuc phat %s)\n",
                  r, danhGia(r), WiFi.BSSIDstr().c_str());
  } else {
    Serial.println("Mat ket noi, dang thu lai...");
    ketNoi();
  }
  delay(1000);
}
