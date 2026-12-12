/*********************************************************************
 *  htp.phuc – Bảng cấu hình bo mạch
 *  Mỗi bo: danh sách chân điều khiển an toàn, loại đèn báo, nút BOOT.
 *  Chọn phiên bản bo trên web của mạch (Cài đặt → Loại mạch).
 *********************************************************************/
#pragma once
#include <Arduino.h>

enum LedKind : uint8_t { LED_NONE = 0, LED_WS2812 = 1, LED_SINGLE = 2 };

struct BoardProfile {
  const char* id;
  const char* name;
  const uint8_t* pins;
  uint8_t nPins;
  uint8_t led;      // LedKind
  int8_t ledPin;
  bool ledLow;      // LED đơn sáng khi ở mức LOW
  int8_t bootPin;   // nút BOOT / FLASH (-1 = không có)
  bool dLabels;     // ghi nhãn D0…D8 kiểu NodeMCU
  const char* note;
};
#define HTP_ARR(a) a, (uint8_t)(sizeof(a) / sizeof(a[0]))

#if defined(ESP8266)
// ---------------- ESP8266 ----------------
static const uint8_t P_NODEMCU[] = {5, 4, 14, 12, 13, 16};  // D1 D2 D5 D6 D7 D0
static const uint8_t P_ESP01[] = {0, 2};
static const BoardProfile BOARDS[] = {
  {"esp8266-nodemcu", "NodeMCU v2/v3 · Wemos D1 mini (LED GPIO2)", HTP_ARR(P_NODEMCU), LED_SINGLE, 2, true, 0, true,
   "Dùng D1, D2, D5, D6, D7, D0. Không dùng D3, D4, D8 (chân khởi động) và RX/TX."},
  {"esp8266-esp01", "ESP-01 / ESP-01S (1MB)", HTP_ARR(P_ESP01), LED_NONE, -1, false, -1, false,
   "GPIO0 và GPIO2 phải ở mức HIGH lúc cấp điện – module relay kích mức thấp (có điện trở kéo lên) đáp ứng được."},
};

#elif CONFIG_IDF_TARGET_ESP32S3
// ---------------- ESP32-S3 ----------------
static const uint8_t P_S3_OCT48[] = {1, 2, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 21, 38, 39, 40, 41, 42, 47};
static const uint8_t P_S3_OCT38[] = {1, 2, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 21, 39, 40, 41, 42, 47, 48};
static const uint8_t P_S3_N8[] = {1, 2, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 21, 35, 36, 37, 38, 39, 40, 41, 42, 47};
static const uint8_t P_S3_ALL[] = {1, 2, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 21, 38, 39, 40, 41, 42, 47, 48};
static const BoardProfile BOARDS[] = {
  {"s3-oct-v10", "ESP32-S3-DevKitC-1 N16R8 / N8R8 · bản v1.0 (RGB GPIO48)", HTP_ARR(P_S3_OCT48), LED_WS2812, 48, false, 0, false,
   "GPIO35–37 dành cho PSRAM octal nên không dùng."},
  {"s3-oct-v11", "ESP32-S3-DevKitC-1 N16R8 / N8R8 · bản v1.1 (RGB GPIO38)", HTP_ARR(P_S3_OCT38), LED_WS2812, 38, false, 0, false,
   "Bản v1.1 đặt LED RGB ở GPIO38; GPIO48 thành chân điều khiển."},
  {"s3-n8", "ESP32-S3 N4 / N8 / N8R2 (không PSRAM octal) · RGB GPIO48", HTP_ARR(P_S3_N8), LED_WS2812, 48, false, 0, false,
   "Không có PSRAM octal nên dùng thêm được GPIO35, 36, 37."},
  {"s3-noled", "ESP32-S3 khác (không có LED RGB)", HTP_ARR(P_S3_ALL), LED_NONE, -1, false, 0, false,
   "Không dùng đèn báo; GPIO48 thành chân điều khiển."},
};

#elif CONFIG_IDF_TARGET_ESP32C3
// ---------------- ESP32-C3 ----------------
static const uint8_t P_C3[] = {0, 1, 3, 4, 5, 6, 7, 10};
static const BoardProfile BOARDS[] = {
  {"c3-devkitm", "ESP32-C3-DevKitM-1 (RGB GPIO8)", HTP_ARR(P_C3), LED_WS2812, 8, false, 9, false,
   "GPIO2, 8, 9 là chân khởi động; GPIO18, 19 là USB; GPIO20, 21 là UART."},
  {"c3-supermini", "ESP32-C3 SuperMini (LED xanh GPIO8)", HTP_ARR(P_C3), LED_SINGLE, 8, true, 9, false,
   "GPIO2, 8, 9 là chân khởi động; GPIO18, 19 là USB."},
};

#elif CONFIG_IDF_TARGET_ESP32
// ---------------- ESP32 (bản gốc) ----------------
static const uint8_t P_ESP32[] = {4, 5, 13, 14, 16, 17, 18, 19, 21, 22, 23, 25, 26, 27, 32, 33};
static const uint8_t P_WROVER[] = {4, 5, 13, 14, 18, 19, 21, 22, 23, 25, 26, 27, 32, 33};
static const BoardProfile BOARDS[] = {
  {"esp32-devkit", "ESP32 DevKit V1 / WROOM-32 – 30 & 38 chân (LED GPIO2)", HTP_ARR(P_ESP32), LED_SINGLE, 2, false, 0, false,
   "GPIO5, 14 có thể nháy rất nhanh lúc khởi động. GPIO34–39 chỉ là chân vào nên không có trong danh sách."},
  {"esp32-wrover", "ESP32 WROVER – có PSRAM (LED GPIO2)", HTP_ARR(P_WROVER), LED_SINGLE, 2, false, 0, false,
   "GPIO16, 17 dành cho PSRAM nên không dùng."},
};
#endif

#define BOARD_COUNT (sizeof(BOARDS) / sizeof(BOARDS[0]))
