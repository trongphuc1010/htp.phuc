/*********************************************************************
 *  Trọng Phúc Smart – Máy lạnh mã Whirlpool (Nagakawa, Whirlpool…)
 *  Dùng cho Arduino UNO R4 WiFi, không cần thư viện hồng ngoại nào.
 *  Phần này chỉ tính toán (khung mã, thời điểm gửi), không đụng tới chân mạch.
 *
 *  Khung mã 21 byte, 3 đoạn 6 + 8 + 7 byte, bit thấp gửi trước:
 *   [2] bit0-1 quạt, bit2 = lệnh NGUỒN, bit7 đảo gió
 *   [3] bit0-2 chế độ, bit4-7 nhiệt độ - thấp nhất
 *   [6] [7] giờ, phút    [8] bit6 đảo gió    [13] [20] tổng kiểm tra
 *   [15] lệnh: 1 nguồn, 2 nhiệt độ, 6 chế độ, 7 đảo gió, 0x11 quạt
 *   [18] DG11J1-91 ghi rõ máy BẬT (0x38) hay TẮT (0x28)
 *********************************************************************/
#pragma once
#include <stdint.h>
#include <string.h>

namespace nk {

enum : uint8_t { C_POWER = 0x01, C_TEMP = 0x02, C_MODE = 0x06, C_SWING = 0x07, C_FAN = 0x11 };
static const uint8_t LEN = 21;

// mode: 0 tự động, 1 lạnh, 2 sưởi, 3 khô, 4 quạt · fan: 0 tự động, 1 nhẹ nhất, 2 nhẹ, 3 vừa, 4 mạnh, 5 mạnh nhất (giống bản ESP)
struct State { bool power; uint8_t mode, temp, fan; bool sw; };

inline uint8_t x(const uint8_t* p, uint8_t n) { uint8_t s = 0; while (n--) s ^= *p++; return s; }
inline bool valid(const uint8_t* r) { return r[0] == 0x83 && r[1] == 0x06 && r[13] == x(r + 2, 11) && r[20] == x(r + 14, 6); }
inline void sum(uint8_t* r) { r[13] = x(r + 2, 11); r[20] = x(r + 14, 6); }

inline uint8_t modeCode(uint8_t m) { static const uint8_t t[5] = {1, 2, 0, 3, 4}; return t[m < 5 ? m : 1]; }
inline uint8_t fanCode(uint8_t f) { return f == 1 || f == 2 ? 3 : f == 3 ? 2 : f == 4 || f == 5 ? 1 : 0; }

// Remote thật DG11J1-91: byte 18 = 0x38 khi máy BẬT, 0x28 khi TẮT. Bản trước luôn gửi 0x28 nên bấm Bật mà máy hiểu là Tắt (kêu 1 tít)
inline void mark(uint8_t* r, bool on) { r[17] |= 0x40; r[18] = (uint8_t)((r[18] & ~0x10) | 0x28 | (on ? 0x10 : 0)); }
inline bool hasPower(const uint8_t* r) { return (r[18] & 0x28) == 0x28; }     // khung mã có ghi rõ bật/tắt

// Tạo khung mã cho ĐÚNG MỘT lệnh, như remote thật. model 2 = DG11J1-91 (16–30 độ), 1 = DG11J1-3A (18–32 độ). minute < 0: chưa biết giờ
inline void build(uint8_t* r, const State& s, uint8_t cmd, uint8_t model, int minute) {
  memset(r, 0, LEN);
  const uint8_t lo = model == 1 ? 18 : 16, hi = model == 1 ? 32 : 30, t = s.temp < lo ? lo : s.temp > hi ? hi : s.temp;
  r[0] = 0x83;
  r[1] = 0x06;
  r[2] = fanCode(s.fan) | (cmd == C_POWER ? 0x04 : 0) | (s.sw ? 0x80 : 0);
  r[3] = modeCode(s.mode) | (uint8_t)((t - lo) << 4);
  r[6] = 0x80;
  if (minute >= 0) { r[6] |= minute / 60; r[7] = minute % 60; }
  if (s.sw) r[8] |= 0x40;
  r[15] = cmd;
  if (model != 1) mark(r, s.power);
  sum(r);
}
// Đọc khung mã của remote gốc. now = trạng thái máy đang có (chỉ cần khi mã không ghi rõ bật/tắt)
inline State read(const uint8_t* r, const State& now) {
  State s = now;
  static const uint8_t m[8] = {2, 0, 1, 3, 4, 1, 1, 1}, f[4] = {0, 5, 3, 1};
  s.mode = m[r[3] & 7];
  s.fan = f[r[2] & 3];
  s.temp = (r[3] >> 4) + ((r[18] & 0x08) ? 16 : 18);
  if (s.temp > 30) s.temp = 30;
  s.sw = (r[2] & 0x80) && (r[8] & 0x40);
  if (hasPower(r)) s.power = r[18] & 0x10;
  else if (r[2] & 0x04) s.power = !now.power;
  return s;
}

/* Khi nào gửi lệnh gì.
 * Máy lạnh cần vài giây sau khi bật/tắt mới nhận lệnh nguồn tiếp theo. Vì vậy hai lệnh nguồn luôn cách nhau ít nhất `gap` giây.
 *   want = trạng thái muốn có · has = trạng thái máy lạnh đã nhận */
struct Engine {
  State want, has;
  uint8_t gap = 8, model = 2, again = 0;           // again: lệnh gửi lúc máy vừa bật, gửi lại 1 lần (1 chế độ, 2 quạt, 4 nhiệt độ)
  uint8_t swCode[2][LEN]; bool swHas[2] = {false, false};   // mã đảo gió học từ remote gốc: [1] đảo, [0] đứng yên
  uint32_t pwAt = 0, dueAt = 0;
  static const uint32_t SETTLE = 1500;
  void (*fire)(const uint8_t* frame) = nullptr;    // phát hồng ngoại
  void (*rest)(uint32_t ms) = nullptr;             // nghỉ giữa hai lệnh
  int (*minute)() = nullptr;                       // phút trong ngày, -1 = chưa biết
  uint32_t (*clock)() = nullptr;                   // mili giây

  uint32_t tick() const { uint32_t t = clock(); return t ? t : 1; }
  bool pending() const { return dueAt && want.power != has.power; }
  bool fresh() const { return pwAt && clock() - pwAt < gap * 1000UL; }
  uint8_t waitSec() const { if (!pending()) return 0; int32_t d = (int32_t)(dueAt - clock()); return d > 0 ? (uint8_t)((d + 999) / 1000) : 0; }

  void one(uint8_t cmd, uint8_t& n) {
    uint8_t r[LEN];
    if (n++) rest(350);
    build(r, want, cmd, model, minute());
    fire(r);
  }
  // Gửi phần khác nhau giữa want và has. Chưa tới lúc thì hẹn lại, task() gửi tiếp
  void send(uint8_t redo = 0) {
    const bool pw = want.power != has.power;
    const uint32_t since = pwAt ? clock() - pwAt : 0xFFFFFFFFUL, need = pw ? gap * 1000UL : SETTLE;
    dueAt = 0;
    if (since < need && (pw || want.power)) { dueAt = pwAt + need; if (!dueAt) dueAt = 1; return; }
    const bool md = want.mode != has.mode || (redo & 1), fn = want.fan != has.fan || (redo & 2), sw = want.sw != has.sw, tp = want.temp != has.temp || (redo & 4);
    uint8_t n = 0;
    if (pw) {
      pwAt = tick();
      one(C_POWER, n);
      has.power = want.power;
      again = want.power ? (md ? 1 : 0) | (fn ? 2 : 0) | (tp ? 4 : 0) : 0;
      if (want.power && (md || fn || sw || tp)) dueAt = tick() + SETTLE;
      return;
    }
    if (!want.power) return;                       // máy đang tắt: giữ lại cho lần bật tới
    if (md) one(C_MODE, n);
    if (fn) one(C_FAN, n);
    if (sw) {
      const uint8_t* c = swHas[want.sw] ? swCode[want.sw] : swHas[!want.sw] ? swCode[!want.sw] : nullptr;
      if (c) {                                     // đã học từ remote gốc: phát đúng mã đó, chỉ thay nhiệt độ/chế độ/quạt
        uint8_t r[LEN], b[LEN];
        memcpy(r, c, LEN);
        build(b, want, C_SWING, model, -1);
        r[2] = (r[2] & ~0x07) | (b[2] & 0x03);
        r[3] = (r[3] & 0x08) | (b[3] & 0xF7);
        if (model != 1) mark(r, true);
        sum(r);
        if (n++) rest(350);
        fire(r);
      } else one(C_SWING, n);
    }
    const bool tpNow = tp || n == 0;
    if (tpNow) one(C_TEMP, n);
    if (fresh()) again |= (md ? 1 : 0) | (fn ? 2 : 0) | (tpNow ? 4 : 0);
    has = want;
  }
  // Gọi liên tục trong loop(). true = vừa gửi gì đó
  bool task() {
    bool did = false;
    if (pwAt && clock() - pwAt > 61000UL) pwAt = 0;
    if (dueAt && (int32_t)(clock() - dueAt) >= 0) { send(); did = true; }
    if (again && !dueAt && !fresh()) { uint8_t r = again; again = 0; if (want.power && has.power) { send(r); did = true; } }
    return did;
  }
  // Sửa trạng thái cho khớp máy thật, không phát lệnh
  void sync(bool on) { want.power = has.power = on; dueAt = 0; again = 0; }
  // Remote gốc vừa bấm
  void heard(const uint8_t* r) {
    State s = read(r, has);
    if (s.power != has.power) pwAt = tick();
    want = has = s; dueAt = 0; again = 0;
  }
};

/* Giải mã tín hiệu mắt thu: t[] là độ dài xung/khoảng nghỉ xen kẽ (micro giây), bắt đầu bằng xung mở đầu */
inline bool decode(const uint16_t* t, uint16_t n, uint8_t* r) {
  if (n < 343 || t[0] < 7000 || t[0] > 11000 || t[1] < 3400 || t[1] > 5600) return false;
  static const uint8_t part[3] = {6, 8, 7};
  uint16_t i = 2; uint8_t b = 0;
  memset(r, 0, LEN);
  for (uint8_t p = 0; p < 3; p++) {
    for (uint8_t k = 0; k < part[p]; k++, b++)
      for (uint8_t bit = 0; bit < 8; bit++, i += 2) {
        if (i >= n || t[i] < 250 || t[i] > 1100) return false;
        if (i + 1 >= n) return false;
        if (t[i + 1] > 2600) return false;
        if (t[i + 1] > 1080) r[b] |= 1 << bit;
      }
    if (p < 2) { if (i + 1 >= n || t[i] > 1100 || t[i + 1] < 4500) return false; i += 2; }
  }
  return valid(r);
}
}  // namespace nk
