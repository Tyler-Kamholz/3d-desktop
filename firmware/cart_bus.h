#pragma once
// Slot-1 cartridge bus: power sequencing plus NTR (8-byte) and CTR (16-byte)
// command transport on an RP2040 PIO state machine.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// RP2040 pin assignment (see README for the Slot-1 side).
#define PIN_DAT_BASE 0   // GPIO 0..7  -> slot pins 9..16 (D0..D7)
#define PIN_CLK      8   // slot pin 2
#define PIN_RCS      9   // slot pin 4, /ROMCS (active low)
#define PIN_RST      10  // slot pin 5, /RESET (active low)
#define PIN_DET      11  // slot pin 18, insert switch to GND (active low)
#define PIN_PWR      13  // P-MOSFET gate for slot pin 8 VCC (low = power on)

void cart_bus_init(void);

// Bus clock (one byte per clock). The console uses 4.2..16.7 MHz (GBATEK,
// CTRCARD_CNT bits 24-26); bring-up should start at the slow end.
void cart_bus_set_clock_hz(uint32_t hz);

bool cart_inserted(void);
void cart_power_on(void);
// Drives every signal low before cutting VCC so the card is never back-powered
// through its I/O protection diodes.
void cart_power_off(void);

// Unencrypted 8-byte NTR command. Holds CLK high for the command/data gap,
// then clocks in `len` reply bytes (len may be 0).
void ntr_command(const uint8_t cmd[8], uint8_t *reply, size_t len);

// 16-byte CTR command (bytes are sent in array order, i.e. opcode first).
// When len > 0 the card first sends status bytes (0x00 = busy, 0x01 = ready);
// this polls until 0x01, then clocks in `len` bytes. Returns false on timeout,
// with the last status byte seen in *last_status (if non-NULL).
bool ctr_command(const uint8_t cmd[16], uint8_t *reply, size_t len,
                 uint8_t *last_status);
