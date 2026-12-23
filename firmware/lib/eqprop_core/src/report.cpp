#include "report.h"

namespace eqprop {

Line& Line::chr(char c) {
  if (n_ < kCapacity) {
    buf_[n_++] = c;
    buf_[n_] = '\0';
  }
  return *this;
}

Line& Line::str(const char* s) {
  while (s && *s) chr(*s++);
  return *this;
}

Line& Line::str(FlashStr s) {
  if (!s.p) return *this;
  for (const char* q = s.p;; q++) {
    char c = charP(q);
    if (!c) break;
    chr(c);
  }
  return *this;
}

Line& Line::u32(uint32_t v) {
  char tmp[10];
  uint8_t k = 0;
  do {
    tmp[k++] = static_cast<char>('0' + (v % 10));
    v /= 10;
  } while (v && k < sizeof(tmp));
  while (k) chr(tmp[--k]);
  return *this;
}

Line& Line::i32(int32_t v) {
  if (v < 0) {
    chr('-');
    return u32(static_cast<uint32_t>(-(v + 1)) + 1u);
  }
  return u32(static_cast<uint32_t>(v));
}

Line& Line::fixed(int32_t value, uint8_t decimals) {
  uint32_t mag = value < 0 ? static_cast<uint32_t>(-(value + 1)) + 1u : static_cast<uint32_t>(value);
  if (value < 0) chr('-');
  uint32_t scale = 1;
  for (uint8_t i = 0; i < decimals; i++) scale *= 10;
  u32(mag / scale);
  if (decimals) {
    chr('.');
    uint32_t frac = mag % scale;
    for (uint32_t d = scale / 10; d; d /= 10) {
      chr(static_cast<char>('0' + (frac / d) % 10));
    }
  }
  return *this;
}

Line& Line::hex16(uint16_t v) {
  static const char kHex[] = "0123456789ABCDEF";
  chr('0').chr('x');
  for (int8_t s = 12; s >= 0; s -= 4) chr(kHex[(v >> s) & 0xF]);
  return *this;
}

}  // namespace eqprop
