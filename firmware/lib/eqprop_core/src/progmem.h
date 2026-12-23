// Constant data and text kept in flash on the Nano (the ATmega328P has
// 32 KB of flash but only 2 KB of RAM), and in ordinary memory in the
// native tests. Read flash data only through these helpers.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(__AVR__)
#include <avr/pgmspace.h>
#define EQ_PROGMEM PROGMEM
#define EQ_FS(s) (::eqprop::FlashStr{PSTR(s)})
namespace eqprop {
inline void loadP(void* dst, const void* src, size_t n) { memcpy_P(dst, src, n); }
inline char charP(const char* p) { return static_cast<char>(pgm_read_byte(p)); }
}  // namespace eqprop
#else
#define EQ_PROGMEM
#define EQ_FS(s) (::eqprop::FlashStr{s})
namespace eqprop {
inline void loadP(void* dst, const void* src, size_t n) { memcpy(dst, src, n); }
inline char charP(const char* p) { return *p; }
}  // namespace eqprop
#endif

namespace eqprop {
// A string that lives in flash. Make one with EQ_FS("text").
struct FlashStr {
  const char* p;
};

// Copy one element of a flash table into RAM.
template <typename T>
T loadP(const T* src) {
  T v;
  loadP(&v, src, sizeof(T));
  return v;
}
}  // namespace eqprop
