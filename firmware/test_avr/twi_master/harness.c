// simavr host for avr_main.cpp: an ADS1115-like I2C slave at 0x48
// (pointer register + two 16-bit registers) and a UART capture.
#include <simavr/avr_twi.h>
#include <simavr/avr_uart.h>
#include <simavr/sim_avr.h>
#include <simavr/sim_elf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static avr_irq_t* slave_irq;
static int selected;  // SLA byte while addressed, else 0
static int nbytes;    // bytes written since START
static uint8_t pointer;
static uint16_t regs[2] = {0x1234, 0x0000};
static int read_hi;
static char line[256];
static int line_len;
static int fails, oks;

static void twi_out(struct avr_irq_t* irq, uint32_t value, void* param) {
  (void)irq;
  (void)param;
  avr_twi_msg_irq_t v;
  v.u.v = value;
  if (v.u.twi.msg & TWI_COND_STOP) selected = 0;
  if (v.u.twi.msg & TWI_COND_START) {
    selected = 0;
    nbytes = 0;
    read_hi = 1;
    if ((v.u.twi.addr >> 1) == 0x48) {
      selected = v.u.twi.addr;
      avr_raise_irq(slave_irq + TWI_IRQ_INPUT, avr_twi_irq_msg(TWI_COND_ACK, selected, 1));
    }
  }
  if (!selected) return;
  if (v.u.twi.msg & TWI_COND_WRITE) {
    uint8_t d = v.u.twi.data;
    int ack = 1;
    if (nbytes == 0) {
      pointer = d;
    } else if (pointer == 0x7F) {
      ack = 0;  // refuse data for this pointer
    } else if (pointer <= 1) {
      if (nbytes == 1) regs[pointer] = (uint16_t)((regs[pointer] & 0x00FF) | (d << 8));
      if (nbytes == 2) regs[pointer] = (uint16_t)((regs[pointer] & 0xFF00) | d);
    }
    nbytes++;
    if (ack) avr_raise_irq(slave_irq + TWI_IRQ_INPUT, avr_twi_irq_msg(TWI_COND_ACK, selected, 1));
  }
  if (v.u.twi.msg & TWI_COND_READ) {
    uint16_t r = regs[pointer & 1];
    uint8_t d = read_hi ? (uint8_t)(r >> 8) : (uint8_t)(r & 0xFF);
    read_hi = !read_hi;
    avr_raise_irq(slave_irq + TWI_IRQ_INPUT, avr_twi_irq_msg(TWI_COND_READ, selected, d));
  }
}

static void uart_out(struct avr_irq_t* irq, uint32_t value, void* param) {
  (void)irq;
  (void)param;
  char c = (char)value;
  if (c == '\n' || line_len == (int)sizeof(line) - 1) {
    line[line_len] = 0;
    printf("  %s\n", line);
    if (!strncmp(line, "FAIL", 4)) fails++;
    if (!strncmp(line, "OK", 2)) oks++;
    line_len = 0;
  } else {
    line[line_len++] = c;
  }
}

// simavr 1.6 keeps TWINT set when the program writes 1 to it (it marks
// the TWI interrupt flag "sticky" for Wire's interrupt handler), so a
// polled master would never see a step finish. On the real chip writing 1
// clears TWINT; this handler runs after simavr's own TWCR handler and
// does that. simavr never sets TWINT inside that handler (status changes
// arrive later through timers), so this only undoes the stuck bit.
#define TWCR_ADDR 0xBC
static void twcr_written(struct avr_t* avr, avr_io_addr_t addr, uint8_t v, void* param) {
  (void)param;
  if (v & 0x80) avr->data[addr] &= (uint8_t)~0x80;
}

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  elf_firmware_t fw;
  memset(&fw, 0, sizeof(fw));
  if (elf_read_firmware(argv[1], &fw)) return 2;
  avr_t* avr = avr_make_mcu_by_name("atmega328p");
  if (!avr) return 2;
  avr_init(avr);
  avr->frequency = 16000000;
  avr_load_firmware(avr, &fw);
  avr->log = 0;

  static const char* names[] = {"slave.in", "slave.out"};
  slave_irq = avr_alloc_irq(&avr->irq_pool, 0, TWI_IRQ_COUNT, names);
  avr_irq_register_notify(slave_irq + TWI_IRQ_OUTPUT, twi_out, NULL);
  avr_connect_irq(slave_irq + TWI_IRQ_INPUT, avr_io_getirq(avr, AVR_IOCTL_TWI_GETIRQ(0), TWI_IRQ_INPUT));
  avr_connect_irq(avr_io_getirq(avr, AVR_IOCTL_TWI_GETIRQ(0), TWI_IRQ_OUTPUT), slave_irq + TWI_IRQ_OUTPUT);

  avr_register_io_write(avr, TWCR_ADDR, twcr_written, NULL);

  uint32_t f = 0;
  avr_ioctl(avr, AVR_IOCTL_UART_GET_FLAGS('0'), &f);
  f &= ~AVR_UART_FLAG_STDIO;
  avr_ioctl(avr, AVR_IOCTL_UART_SET_FLAGS('0'), &f);
  avr_irq_register_notify(avr_io_getirq(avr, AVR_IOCTL_UART_GETIRQ('0'), UART_IRQ_OUTPUT), uart_out, NULL);

  int state = cpu_Running;
  long steps = 0;
  while (state != cpu_Done && state != cpu_Crashed && steps++ < 50000000) state = avr_run(avr);
  printf("%d passed, %d failed%s\n", oks, fails, state == cpu_Done ? "" : " (did not finish)");
  return (fails || !oks || state != cpu_Done) ? 1 : 0;
}
