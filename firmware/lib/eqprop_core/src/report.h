// Small fixed-size line builder for serial reports. No printf, no floats
// (AVR printf has no %f and floats cost flash), no heap.
#pragma once
#include <stdint.h>

#include "progmem.h"

namespace eqprop {

class Line {
 public:
  Line() { clear(); }
  void clear() {
    n_ = 0;
    buf_[0] = '\0';
  }
  Line& str(const char* s);
  Line& str(FlashStr s);
  Line& chr(char c);
  Line& u32(uint32_t v);
  Line& i32(int32_t v);
  // value / 10^decimals printed with exactly `decimals` digits after the
  // point, e.g. fixed(-12345, 3) -> "-12.345".
  Line& fixed(int32_t value, uint8_t decimals);
  Line& hex16(uint16_t v);  // "0x8583"
  const char* c_str() const { return buf_; }
  uint8_t length() const { return n_; }

  static constexpr uint8_t kCapacity = 95;

 private:
  char buf_[kCapacity + 1];
  uint8_t n_;
};

}  // namespace eqprop
