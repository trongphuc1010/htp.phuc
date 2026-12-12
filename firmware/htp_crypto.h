/*********************************************************************
 *  htp.phuc – Mã hoá dùng chung cho ESP32 / ESP8266 (không cần thư viện)
 *  SHA-256 · HMAC-SHA256 · PBKDF2-HMAC-SHA256
 *  Dùng để: ký mọi lệnh bằng mật khẩu thiết bị (người lạ không gửi
 *  lệnh giả được), chống phát lại lệnh cũ, giấu mật khẩu khi gửi.
 *********************************************************************/
#pragma once
#include <stdint.h>
#include <string.h>
#include <stddef.h>

namespace hc {

struct Sha256 {
  uint32_t h[8];
  uint8_t buf[64];
  uint64_t len;
  size_t bl;

  static uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

  void init() {
    static const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(h, iv, sizeof(h));
    len = 0;
    bl = 0;
  }

  void block(const uint8_t* p) {
    static const uint32_t K[64] = {
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
      0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
      0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
      0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
      0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
      0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
      0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
      0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
      w[i] = ((uint32_t)p[4 * i] << 24) | ((uint32_t)p[4 * i + 1] << 16) | ((uint32_t)p[4 * i + 2] << 8) | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
      uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
      uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
      uint32_t S1 = ror(e, 6) ^ ror(e, 11) ^ ror(e, 25);
      uint32_t ch = (e & f) ^ (~e & g);
      uint32_t t1 = hh + S1 + ch + K[i] + w[i];
      uint32_t S0 = ror(a, 2) ^ ror(a, 13) ^ ror(a, 22);
      uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
      uint32_t t2 = S0 + mj;
      hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }

  void update(const uint8_t* d, size_t n) {
    len += n;
    while (n) {
      size_t k = 64 - bl;
      if (k > n) k = n;
      memcpy(buf + bl, d, k);
      bl += k; d += k; n -= k;
      if (bl == 64) { block(buf); bl = 0; }
    }
  }

  void final(uint8_t out[32]) {
    uint64_t bits = len * 8;
    uint8_t one = 0x80, zero = 0;
    update(&one, 1);
    while (bl != 56) update(&zero, 1);
    uint8_t lb[8];
    for (int i = 0; i < 8; i++) lb[i] = (uint8_t)(bits >> (56 - 8 * i));
    update(lb, 8);
    for (int i = 0; i < 8; i++) {
      out[4 * i] = (uint8_t)(h[i] >> 24); out[4 * i + 1] = (uint8_t)(h[i] >> 16);
      out[4 * i + 2] = (uint8_t)(h[i] >> 8); out[4 * i + 3] = (uint8_t)h[i];
    }
  }
};

inline void sha256(const uint8_t* d, size_t n, uint8_t out[32]) {
  Sha256 s; s.init(); s.update(d, n); s.final(out);
}

// HMAC có chuẩn bị sẵn khoá để tính nhanh nhiều lần (PBKDF2)
struct Hmac {
  Sha256 in, out;
  void init(const uint8_t* key, size_t klen) {
    uint8_t k0[64];
    memset(k0, 0, 64);
    if (klen > 64) sha256(key, klen, k0); else memcpy(k0, key, klen);
    uint8_t pad[64];
    for (int i = 0; i < 64; i++) pad[i] = k0[i] ^ 0x36;
    in.init(); in.update(pad, 64);
    for (int i = 0; i < 64; i++) pad[i] = k0[i] ^ 0x5c;
    out.init(); out.update(pad, 64);
  }
  void mac(const uint8_t* msg, size_t n, uint8_t res[32]) const {
    Sha256 a = in; a.update(msg, n);
    uint8_t ih[32]; a.final(ih);
    Sha256 b = out; b.update(ih, 32); b.final(res);
  }
};

inline void hmac(const uint8_t* key, size_t klen, const uint8_t* msg, size_t n, uint8_t res[32]) {
  Hmac h; h.init(key, klen); h.mac(msg, n, res);
}

// PBKDF2-HMAC-SHA256, lấy 32 byte (một khối)
inline void pbkdf2(const uint8_t* pw, size_t pl, const uint8_t* salt, size_t sl, uint32_t iter, uint8_t res[32]) {
  Hmac h; h.init(pw, pl);
  uint8_t msg[72];
  if (sl > 64) sl = 64;
  memcpy(msg, salt, sl);
  msg[sl] = 0; msg[sl + 1] = 0; msg[sl + 2] = 0; msg[sl + 3] = 1;
  uint8_t u[32];
  h.mac(msg, sl + 4, u);
  memcpy(res, u, 32);
  for (uint32_t i = 1; i < iter; i++) {
    h.mac(u, 32, u);
    for (int j = 0; j < 32; j++) res[j] ^= u[j];
  }
}

inline void toHex(const uint8_t* d, size_t n, char* out) {
  static const char* hx = "0123456789abcdef";
  for (size_t i = 0; i < n; i++) { out[2 * i] = hx[d[i] >> 4]; out[2 * i + 1] = hx[d[i] & 15]; }
  out[2 * n] = 0;
}

// So sánh không lộ thời gian
inline bool eq(const char* a, const char* b, size_t n) {
  uint8_t d = 0;
  for (size_t i = 0; i < n; i++) d |= (uint8_t)(a[i] ^ b[i]);
  return d == 0;
}

}  // namespace hc
