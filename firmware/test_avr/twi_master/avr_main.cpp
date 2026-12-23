// Runs on the simulated ATmega328P (simavr): drives twi_master against a
// fake ADS1115 in harness.c and prints one line per check on the UART.
#include <avr/interrupt.h>
#include <avr/io.h>
#include <avr/sleep.h>

#include "twi_master.h"

namespace {
void put(char c) {
  while (!(UCSR0A & _BV(UDRE0))) {
  }
  UDR0 = c;
}
void puts_(const char* s) {
  while (*s) put(*s++);
}
void hex(uint8_t v) {
  const char* d = "0123456789ABCDEF";
  put(d[v >> 4]);
  put(d[v & 15]);
}
void check(const char* name, bool ok) {
  puts_(ok ? "OK " : "FAIL ");
  puts_(name);
  put('\n');
}
}  // namespace

int main() {
  UBRR0H = 0;
  UBRR0L = 8;  // 115200 at 16 MHz (U2X0 off)
  UCSR0B = _BV(TXEN0);
  twi::begin(400000);
  check("twbr_400k", TWBR == 12);

  // Config write: pointer 1, then 0x8583.
  const uint8_t cfg[3] = {0x01, 0x85, 0x83};
  check("write_ack", twi::write(0x48, cfg, 3));

  // Pointer write then a 2-byte read of the config register.
  uint8_t ptr = 0x01;
  uint8_t buf[2] = {0, 0};
  bool ok = twi::write(0x48, &ptr, 1) && twi::read(0x48, buf, 2);
  check("read_back", ok && buf[0] == 0x85 && buf[1] == 0x83);
  puts_("got ");
  hex(buf[0]);
  hex(buf[1]);
  put('\n');

  // Conversion register (pointer 0) holds 0x1234 in the fake chip.
  ptr = 0x00;
  ok = twi::write(0x48, &ptr, 1) && twi::read(0x48, buf, 2);
  check("read_conversion", ok && buf[0] == 0x12 && buf[1] == 0x34);

  // Nobody at 0x49.
  check("absent_write_false", !twi::write(0x49, cfg, 3));
  check("absent_read_false", !twi::read(0x49, buf, 2));

  // The fake chip NACKs data written to pointer 0x7F.
  const uint8_t bad[3] = {0x7F, 0x00, 0x00};
  check("data_nack_false", !twi::write(0x48, bad, 3));

  // Zero-length read is refused.
  check("zero_len_read_false", !twi::read(0x48, buf, 0));

  // The bus still works after the failures.
  ptr = 0x00;
  buf[0] = buf[1] = 0;
  ok = twi::write(0x48, &ptr, 1) && twi::read(0x48, buf, 2);
  check("recovers", ok && buf[0] == 0x12 && buf[1] == 0x34);

  // Unit left enabled, no interrupt enable, no pending STOP.
  check("idle_state", (TWCR & _BV(TWEN)) && !(TWCR & _BV(TWIE)) && !(TWCR & _BV(TWSTO)));

  puts_("DONE\n");
  while (!(UCSR0A & _BV(TXC0))) {
  }
  cli();
  sleep_cpu();
  for (;;) {
  }
}
