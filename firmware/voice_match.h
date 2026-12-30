/*********************************************************************
 *  htp.phuc – Bộ hiểu câu lệnh giọng nói tiếng Việt
 *  - Bỏ dấu tiếng Việt (có cả dấu tổ hợp), chuyển chữ thường
 *  - Tìm từ đánh thức ("hey"...), hành động (bật/tắt), thiết bị
 *  Viết bằng C++ chuẩn (std::string) để chạy được cả trên ESP32
 *  lẫn máy tính (kiểm thử).
 *********************************************************************/
#pragma once
#include <string>
#include <vector>
#include <stdint.h>
#include <stddef.h>

namespace vm {

static const uint16_t VI_A[] = {0xc0,0xc1,0xc2,0xc3,0xe0,0xe1,0xe2,0xe3,0x102,0x103,0x1ea0,0x1ea1,0x1ea2,0x1ea3,0x1ea4,0x1ea5,0x1ea6,0x1ea7,0x1ea8,0x1ea9,0x1eaa,0x1eab,0x1eac,0x1ead,0x1eae,0x1eaf,0x1eb0,0x1eb1,0x1eb2,0x1eb3,0x1eb4,0x1eb5,0x1eb6,0x1eb7};
static const uint16_t VI_E[] = {0xc8,0xc9,0xca,0xe8,0xe9,0xea,0x1eb8,0x1eb9,0x1eba,0x1ebb,0x1ebc,0x1ebd,0x1ebe,0x1ebf,0x1ec0,0x1ec1,0x1ec2,0x1ec3,0x1ec4,0x1ec5,0x1ec6,0x1ec7};
static const uint16_t VI_I[] = {0xcc,0xcd,0xec,0xed,0x128,0x129,0x1ec8,0x1ec9,0x1eca,0x1ecb};
static const uint16_t VI_O[] = {0xd2,0xd3,0xd4,0xd5,0xf2,0xf3,0xf4,0xf5,0x1a0,0x1a1,0x1ecc,0x1ecd,0x1ece,0x1ecf,0x1ed0,0x1ed1,0x1ed2,0x1ed3,0x1ed4,0x1ed5,0x1ed6,0x1ed7,0x1ed8,0x1ed9,0x1eda,0x1edb,0x1edc,0x1edd,0x1ede,0x1edf,0x1ee0,0x1ee1,0x1ee2,0x1ee3};
static const uint16_t VI_U[] = {0xd9,0xda,0xf9,0xfa,0x168,0x169,0x1af,0x1b0,0x1ee4,0x1ee5,0x1ee6,0x1ee7,0x1ee8,0x1ee9,0x1eea,0x1eeb,0x1eec,0x1eed,0x1eee,0x1eef,0x1ef0,0x1ef1};
static const uint16_t VI_Y[] = {0xdd,0xfd,0x1ef2,0x1ef3,0x1ef4,0x1ef5,0x1ef6,0x1ef7,0x1ef8,0x1ef9};
static const uint16_t VI_D[] = {0x110,0x111};

struct VMap { const uint16_t* cps; size_t n; char base; };
static const VMap VI_MAPS[] = {
  {VI_A, sizeof(VI_A) / 2, 'a'}, {VI_E, sizeof(VI_E) / 2, 'e'}, {VI_I, sizeof(VI_I) / 2, 'i'},
  {VI_O, sizeof(VI_O) / 2, 'o'}, {VI_U, sizeof(VI_U) / 2, 'u'}, {VI_Y, sizeof(VI_Y) / 2, 'y'},
  {VI_D, sizeof(VI_D) / 2, 'd'},
};

inline char viBase(uint32_t cp) {
  for (const VMap& m : VI_MAPS)
    for (size_t i = 0; i < m.n; i++)
      if (m.cps[i] == cp) return m.base;
  return 0;
}

// "Hey, BẬT đèn Phòng Khách!" -> " hey bat den phong khach "
inline std::string normalize(const std::string& in) {
  std::string out;
  out.reserve(in.size() + 2);
  out.push_back(' ');
  bool lastSpace = true;
  size_t i = 0;
  while (i < in.size()) {
    uint8_t c = (uint8_t)in[i];
    uint32_t cp;
    size_t len;
    if (c < 0x80) { cp = c; len = 1; }
    else if ((c >> 5) == 0x6 && i + 1 < in.size()) { cp = ((c & 0x1F) << 6) | ((uint8_t)in[i + 1] & 0x3F); len = 2; }
    else if ((c >> 4) == 0xE && i + 2 < in.size()) { cp = ((c & 0x0F) << 12) | (((uint8_t)in[i + 1] & 0x3F) << 6) | ((uint8_t)in[i + 2] & 0x3F); len = 3; }
    else if ((c >> 3) == 0x1E && i + 3 < in.size()) { cp = ((c & 0x07) << 18) | (((uint8_t)in[i + 1] & 0x3F) << 12) | (((uint8_t)in[i + 2] & 0x3F) << 6) | ((uint8_t)in[i + 3] & 0x3F); len = 4; }
    else { cp = ' '; len = 1; }
    i += len;

    if (cp >= 0x300 && cp <= 0x36F) continue;  // dấu tổ hợp (NFD) -> bỏ
    char o;
    if (cp < 0x80) {
      if (cp >= 'A' && cp <= 'Z') o = (char)(cp + 32);
      else if ((cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9')) o = (char)cp;
      else o = ' ';
    } else {
      o = viBase(cp);
      if (!o) o = ' ';
    }
    if (o == ' ') {
      if (!lastSpace) { out.push_back(' '); lastSpace = true; }
    } else {
      out.push_back(o);
      lastSpace = false;
    }
  }
  if (!lastSpace) out.push_back(' ');
  return out;
}

inline std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(' ');
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(' ');
  return s.substr(a, b - a + 1);
}

// "đèn phòng khách, phòng khách" -> {" den phong khach ", " phong khach "}
inline std::vector<std::string> splitPhrases(const std::string& csv) {
  std::vector<std::string> out;
  size_t start = 0;
  while (start <= csv.size()) {
    size_t p = csv.find_first_of(",;|", start);
    if (p == std::string::npos) p = csv.size();
    std::string n = normalize(csv.substr(start, p - start));
    if (n.size() > 2) out.push_back(n);
    start = p + 1;
  }
  return out;
}

struct Target {
  int gpio;
  std::string name;     // tên hiển thị
  std::string phrases;  // các câu lệnh, cách nhau bởi dấu phẩy
  bool hidden;
};

enum { OK = 0, E_NOWAKE = 1, E_NOACTION = 2, E_NODEVICE = 3, E_EMPTY = 4, E_SCHED = 5 };

struct Result {
  int err = OK;
  int action = -1;           // 1 = bật, 0 = tắt
  bool all = false;          // tất cả thiết bị đang hiển thị
  bool wake = false;         // có từ đánh thức
  std::vector<int> idx;      // chỉ số thiết bị khớp
  std::string heard;         // câu đã chuẩn hoá
};

inline bool findEarliest(const std::string& s, const char* const* words, size_t n, size_t& pos, size_t& wlen) {
  bool found = false;
  for (size_t k = 0; k < n; k++) {
    size_t p = s.find(words[k]);
    if (p != std::string::npos && (!found || p < pos)) {
      found = true;
      pos = p;
      wlen = std::string(words[k]).size();
    }
  }
  return found;
}

// "Tắt tất cả các ĐÈN" chỉ đụng tới thiết bị có chữ "đèn", "tắt hết QUẠT" chỉ đụng tới quạt… (giống khối HEN trong index.html)
static const char* const GRP_W[] = {" den ", " quat ", " o cam ", " may bom ", " may lanh ", " dieu hoa "};
inline bool startsAt(const std::string& s, size_t at, const std::string& w) { return s.compare(at, w.size(), w) == 0; }
// Bỏ các chữ đệm sau vị trí at (at trỏ vào dấu cách). many: có chữ "các" / "những"
inline size_t skipFill(const std::string& s, size_t at, bool& many) {
  static const char* const F[] = {" tat ca ", " het ", " toan bo ", " ca nha ", " moi ", " cac ", " nhung ", " cai ", " chiec ", " bong "};
  for (bool go = true; go;) {
    go = false;
    for (uint8_t i = 0; i < 10; i++)
      if (startsAt(s, at, F[i])) { if (i == 5 || i == 6) many = true; at += std::string(F[i]).size() - 1; go = true; break; }
  }
  return at;
}
inline int grpAt(const std::string& s, size_t at) {
  for (int g = 0; g < 6; g++)
    if (startsAt(s, at, GRP_W[g])) {
      size_t e = at + 5;                                   // "đến 5 giờ" bỏ dấu cũng là "den"
      if (g == 0 && e < s.size() && s[e] >= '0' && s[e] <= '9') return -1;
      return g;
    }
  return -1;
}
inline bool hasGrp(const Target& t, int g) {
  for (const std::string& p : splitPhrases(t.phrases + "," + t.name))
    if (p.find(GRP_W[g]) != std::string::npos || (g >= 4 && p.find(GRP_W[g == 4 ? 5 : 4]) != std::string::npos)) return true;
  return false;
}
// Câu lệnh dài nhất của một thiết bị bắt đầu đúng ở vị trí at
inline size_t devLen(const std::string& s, size_t at, const std::vector<Target>& t) {
  size_t best = 0;
  for (const Target& x : t) {
    if (x.hidden) continue;
    for (const std::string& p : splitPhrases(x.phrases + "," + x.name)) if (p.size() > best && startsAt(s, at, p)) best = p.size();
  }
  return best;
}

inline Result parse(const std::string& text, const std::vector<Target>& t,
                    const std::string& wakeCsv, bool requireWake) {
  Result r;
  std::string s = normalize(text);
  r.heard = trim(s);
  if (r.heard.empty()) { r.err = E_EMPTY; return r; }

  // 1) Từ đánh thức
  size_t start = 0;
  {
    bool any = false;
    size_t bestPos = 0, bestLen = 0;
    for (const std::string& w : splitPhrases(wakeCsv)) {
      size_t p = s.find(w);
      if (p != std::string::npos && (!any || p < bestPos)) { any = true; bestPos = p; bestLen = w.size(); }
    }
    if (any) { r.wake = true; start = bestPos + bestLen - 1; }
  }
  if (requireWake && !r.wake) { r.err = E_NOWAKE; return r; }
  std::string rest = s.substr(start);

  // Câu hẹn giờ ("hẹn giờ ... 5h bật 17h tắt") do app xử lý – ở đây KHÔNG được bật/tắt ngay
  static const char* const SCHED_W[] = {" hen gio ", " hen ", " dat lich ", " len lich ", " luc "};
  size_t ps = 0, ls = 0;
  if (findEarliest(s, SCHED_W, 5, ps, ls)) { r.err = E_SCHED; return r; }

  // 2) Hành động: lấy từ xuất hiện sớm nhất
  static const char* const ON_W[] = {" bat ", " mo ", " on "};
  static const char* const OFF_W[] = {" tat ", " dong ", " off "};
  size_t pOn = 0, lOn = 0, pOff = 0, lOff = 0;
  bool hasOn = findEarliest(rest, ON_W, 3, pOn, lOn);
  bool hasOff = findEarliest(rest, OFF_W, 3, pOff, lOff);
  if (!hasOn && !hasOff) { r.err = E_NOACTION; return r; }
  size_t actEnd;
  if (hasOn && (!hasOff || pOn < pOff)) { r.action = 1; actEnd = pOn + lOn - 1; }
  else { r.action = 0; actEnd = pOff + lOff - 1; }
  std::string obj = rest.substr(actEnd);

  // 3) Tất cả? Có nói rõ nhóm ("đèn", "quạt"…) thì chỉ nhóm đó, nói tên một thiết bị thì để bước 4 làm
  static const char* const ALL_W[] = {" tat ca ", " het ", " toan bo ", " moi ", " ca nha ", " all ", " cac ", " nhung "};
  size_t pa = 0, la = 0;
  if (findEarliest(obj, ALL_W, 8, pa, la)) {
    bool many = false;
    size_t at = skipFill(obj, pa, many);
    if (at == pa) at = pa + la - 1;                        // " all "
    int g = grpAt(obj, at);
    size_t dev = devLen(obj, at, t);
    const bool one = g >= 0 ? dev > std::string(GRP_W[g]).size() : dev > 0;
    if (!one) {
      std::vector<int> gs;
      if (g >= 0) {
        for (;;) {                                         // "các đèn và quạt"
          gs.push_back(g);
          at += std::string(GRP_W[g]).size() - 1;
          size_t n = startsAt(obj, at, " va ") ? 3 : startsAt(obj, at, " voi ") ? 4 : startsAt(obj, at, " cung ") ? 5 : 0;
          if (!n) break;
          at = skipFill(obj, at + n, many);
          g = grpAt(obj, at);
          if (g < 0 || devLen(obj, at, t) > std::string(GRP_W[g]).size()) break;
        }
      } else {
        for (int k = 0; k < 6; k++) {                      // "tắt đèn hết", "tắt đèn tất cả"
          const size_t n = std::string(GRP_W[k]).size();
          if (pa + 1 >= n && startsAt(obj, pa + 1 - n, GRP_W[k])) gs.push_back(k);
        }
      }
      for (size_t i = 0; i < t.size(); i++) {
        if (t[i].hidden) continue;
        bool in = gs.empty();
        for (int k : gs) if (hasGrp(t[i], k)) in = true;
        if (in) r.idx.push_back((int)i);
      }
      static const char* const ANY_W[] = {" thiet bi ", " do ", " thu ", " may "};
      bool any = false;
      for (const char* w : ANY_W) if (startsAt(obj, at, w)) any = true;
      if (gs.empty() && many && !any) r.idx.clear();       // "tắt tất cả các …" nghe không rõ nhóm nào: đừng tắt bừa
      r.all = gs.empty() && !r.idx.empty();                // tắt theo nhóm thì không phải "tất cả"
      if (r.idx.empty()) r.err = E_NODEVICE;
      return r;
    }
  }

  // 4) Thiết bị: câu lệnh dài nhất khớp được
  std::string best;
  for (int pass = 0; pass < 2 && best.empty(); pass++) {
    const std::string& hay = pass == 0 ? obj : rest;
    for (size_t i = 0; i < t.size(); i++) {
      std::vector<std::string> ph = splitPhrases(t[i].phrases + "," + t[i].name);
      for (const std::string& p : ph)
        if (p.size() > best.size() && hay.find(p) != std::string::npos) best = p;
    }
  }
  if (!best.empty()) {
    for (size_t i = 0; i < t.size(); i++) {
      std::vector<std::string> ph = splitPhrases(t[i].phrases + "," + t[i].name);
      for (const std::string& p : ph)
        if (p == best) { r.idx.push_back((int)i); break; }
    }
    return r;
  }

  // 5) Dự phòng: "chân 4", "gpio 4", "số 4"
  static const char* const NUM_W[] = {" gpio ", " chan ", " so "};
  for (const char* w : NUM_W) {
    size_t p = obj.find(w);
    if (p == std::string::npos) continue;
    size_t q = p + std::string(w).size();
    int num = 0, digits = 0;
    while (q < obj.size() && obj[q] >= '0' && obj[q] <= '9' && digits < 3) { num = num * 10 + (obj[q] - '0'); q++; digits++; }
    if (!digits) continue;
    for (size_t i = 0; i < t.size(); i++)
      if (t[i].gpio == num) { r.idx.push_back((int)i); return r; }
  }

  r.err = E_NODEVICE;
  return r;
}

}  // namespace vm
