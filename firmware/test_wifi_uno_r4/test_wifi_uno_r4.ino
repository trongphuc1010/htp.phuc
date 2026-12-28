/*
  TEST WIFI ARDUINO UNO R4 WIFI
  1. Quét các mạng WiFi xung quanh, in độ mạnh sóng (RSSI)
  2. Đo thời gian kết nối (5 lần, lấy trung bình)
  3. Đo tốc độ tải từ Internet
  4. In RSSI liên tục để bạn thử từng vị trí

  Arduino IDE:
  - Board: Arduino UNO R4 WiFi (gói "Arduino UNO R4 Boards")
  - Serial Monitor: 115200
  Gõ phím bất kỳ rồi Enter trong Serial Monitor để đo lại từ đầu.
*/

#include <WiFiS3.h>

// ====== SỬA 2 DÒNG NÀY ======
const char WIFI_TEN[]     = "TEN_WIFI";
const char WIFI_MATKHAU[] = "MAT_KHAU";
// ============================

const int           SO_LAN_KET_NOI = 5;
const unsigned long CHO_KET_NOI_MS = 15000;
const unsigned long CHO_TAI_MS     = 15000;

const char MAY_CHU[] = "speedtest.tele2.net";
const char TEP_TAI[] = "/1MB.zip";

const char* danhGia(long rssi) {
  if (rssi >= -50) return "RAT TOT";
  if (rssi >= -67) return "TOT";
  if (rssi >= -75) return "TAM DUOC";
  if (rssi >= -80) return "YEU";
  return "RAT YEU, DE ROT";
}

void inMa(const uint8_t* m) {
  for (int i = 0; i < 6; i++) {
    if (i) Serial.print(":");
    if (m[i] < 16) Serial.print("0");
    Serial.print(m[i], HEX);
  }
}

void quetWifi() {
  Serial.println("\n===== 1. QUET WIFI XUNG QUANH =====");
  int n = WiFi.scanNetworks();
  if (n <= 0) {
    Serial.println("Khong thay mang nao. Lai gan router roi thu lai.");
    return;
  }
  Serial.println("RSSI\tKenh\tMa cuc phat (BSSID)\tTen WiFi  (toi da 10 mang)");
  uint8_t ma[6];
  for (int i = 0; i < n; i++) {
    Serial.print(WiFi.RSSI(i));
    Serial.print("\t");
    Serial.print(WiFi.channel(i));
    Serial.print("\t");
    if (WiFi.BSSID(i, ma)) inMa(ma);
    Serial.print("\t");
    Serial.print(WiFi.SSID(i));
    if (strcmp(WiFi.SSID(i), WIFI_TEN) == 0) Serial.print("  <-- mang cua ban");
    Serial.println();
  }
}

// Đã kết nối và đã được router cấp địa chỉ IP
bool daSanSang() {
  return WiFi.status() == WL_CONNECTED && WiFi.localIP() != IPAddress(0, 0, 0, 0);
}

// Trả về số mili giây để kết nối, hoặc -1 nếu thất bại
long ketNoi() {
  WiFi.disconnect();
  delay(500);
  unsigned long t0 = millis();
  WiFi.begin(WIFI_TEN, WIFI_MATKHAU);
  while (!daSanSang()) {
    if (millis() - t0 > CHO_KET_NOI_MS) return -1;
    delay(20);
  }
  return millis() - t0;
}

void testKetNoi() {
  Serial.println("\n===== 2. THOI GIAN KET NOI =====");
  long tong = 0;
  int ok = 0;
  for (int i = 1; i <= SO_LAN_KET_NOI; i++) {
    long ms = ketNoi();
    Serial.print("Lan ");
    Serial.print(i);
    if (ms < 0) {
      Serial.println(": THAT BAI");
    } else {
      Serial.print(": ");
      Serial.print(ms);
      Serial.print(" ms, RSSI ");
      Serial.print(WiFi.RSSI());
      Serial.println(" dBm");
      tong += ms;
      ok++;
    }
  }
  Serial.print("Thanh cong: ");
  Serial.print(ok);
  Serial.print("/");
  Serial.println(SO_LAN_KET_NOI);
  if (ok > 0) {
    Serial.print("Trung binh: ");
    Serial.print(tong / ok);
    Serial.println(" ms");
  } else {
    Serial.println("Kiem tra ten, mat khau va song 2.4 GHz.");
  }
}

void testTocDo() {
  Serial.println("\n===== 3. TOC DO TAI =====");
  if (!daSanSang() && ketNoi() < 0) {
    Serial.println("Chua co WiFi, bo qua.");
    return;
  }
  WiFiClient client;
  if (!client.connect(MAY_CHU, 80)) {
    Serial.println("Khong vao duoc may chu. Kiem tra mang co Internet khong.");
    return;
  }
  client.print("GET ");
  client.print(TEP_TAI);
  client.print(" HTTP/1.1\r\nHost: ");
  client.print(MAY_CHU);
  client.print("\r\nConnection: close\r\n\r\n");

  // Bỏ qua phần đầu trả lời, chỉ tính nội dung tệp
  client.setTimeout(8000);
  if (!client.find("\r\n\r\n")) {
    Serial.println("May chu khong tra loi.");
    client.stop();
    return;
  }

  static uint8_t buf[512];
  unsigned long tong = 0;
  unsigned long t0 = millis();
  while (millis() - t0 < CHO_TAI_MS) {
    if (client.available() > 0) {
      int doc = client.read(buf, sizeof(buf));
      if (doc > 0) tong += doc;
    } else if (!client.connected()) {
      break;
    }
  }
  unsigned long ms = millis() - t0;
  client.stop();
  if (tong == 0 || ms == 0) {
    Serial.println("Khong do duoc.");
    return;
  }
  Serial.print("Da tai ");
  Serial.print(tong / 1024);
  Serial.print(" KB trong ");
  Serial.print(ms / 1000.0, 2);
  Serial.println(" giay");
  Serial.print("TOC DO: ");
  Serial.print(tong * 8.0 / ms / 1000.0, 2);
  Serial.println(" Mbps");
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
  if (WiFi.status() == WL_NO_MODULE) {
    Serial.println("Khong giao tiep duoc voi khoi WiFi tren board!");
    while (true) delay(1000);
  }
  Serial.print("Firmware WiFi: ");
  Serial.println(WiFi.firmwareVersion());
  chayTatCa();
}

void loop() {
  if (Serial.available()) {
    while (Serial.available()) Serial.read();
    chayTatCa();
  }
  if (WiFi.status() == WL_CONNECTED) {
    long r = WiFi.RSSI();
    Serial.print("RSSI ");
    Serial.print(r);
    Serial.print(" dBm  ");
    Serial.print(danhGia(r));
    uint8_t ma[6] = {0};
    WiFi.BSSID(ma);
    Serial.print("  (cuc phat ");
    inMa(ma);
    Serial.println(")");
  } else {
    Serial.println("Mat ket noi, dang thu lai...");
    ketNoi();
  }
  delay(1000);
}
