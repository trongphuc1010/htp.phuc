# Trọng Phúc Smart

Công tắc thông minh bật tắt đèn, thiết bị và máy lạnh bằng điện thoại và giọng nói tiếng Việt.
Ý tưởng và phát triển: **Trọng Phúc (htp.phuc)**

- **Mở app:** https://trongphuc1010.github.io/htp.phuc/
- **App Android Trọng Phúc Talk** (nghe ngầm, nút ngoài màn hình chính, nhắc tắt): `trong-phuc-talk.apk`, tải trong app ở tab Giọng nói
- **Code mạch:** tải trong app, trang *Tạo code nạp* (điền sẵn mật khẩu và loại mạch). Bản gốc nằm ở `firmware/`: ESP32, ESP8266 và `firmware/trong_phuc_uno_r4/` cho Arduino UNO R4 WiFi
- **Code test WiFi:** `firmware/test_wifi_esp32c3/` và `firmware/test_wifi_uno_r4/`, tải trong app ở cuối trang *Tạo code nạp*

## Sửa code thì nhớ

1. Chạy `node kiem_thu/chay.js`: thử hơn 120 câu nói và kiểm tra các file có khớp nhau không. Báo hỏng thì chưa đưa lên.
2. Sửa `index.html` thì chạy `node kiem_thu/tao_web_mach.js` để tạo lại `firmware/web_index.h` (web nằm trong mạch ESP).
3. Đổi số ở `APP_VER` (index.html), `CACHE` (sw.js) và dòng cuối file này. Không đổi `CACHE` thì điện thoại vẫn chạy bản cũ.

App 3.8 · Firmware 2.8.5 (ESP32, ESP8266), 2.8.1 (Arduino UNO R4 WiFi) · Trọng Phúc Talk 2.4
