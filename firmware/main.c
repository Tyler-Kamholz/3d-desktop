// 3DS gamecard reader, stage 1: detection and the unencrypted CTR header.
//
// Command sequence follows GBATEK "3DS Cartridge Protocol". It stops before
// command 0x83: from there on the card bus is encrypted with a SNOW 2.0/RC4
// scheme whose constants are not public (see docs/protocol-notes.md). Each
// later read (NCSD at 0x0, unique ID 0xC6, CARD2 save via 0xBF) comes after
// that point.

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"

#include "cart_bus.h"
#include "crc32.h"
#include "link_protocol.h"

#define NTR_CLOCK_HZ 4000000u   // console boots NTR commands at ~4.2 MHz
#define CTR_CLOCK_HZ 4000000u   // raise toward 16.7 MHz once reads are stable

#define CHIPID_IS_3DS (1u << 28)  // GBATEK: 3DS cartridges have ChipID.bit28=1

static const uint8_t CMD_NTR_DUMMY[8]   = {0x9F, 0, 0, 0, 0, 0, 0, 0};
static const uint8_t CMD_NTR_71[8]      = {0x71, 0xC9, 0x3F, 0xE9, 0xBB, 0x0A, 0x3B, 0x18};
static const uint8_t CMD_NTR_CHIPID[8]  = {0x90, 0, 0, 0, 0, 0, 0, 0};
static const uint8_t CMD_NTR_TYPE[8]    = {0xA0, 0, 0, 0, 0, 0, 0, 0};
static const uint8_t CMD_NTR_TO_CTR[8]  = {0x3E, 0, 0, 0, 0, 0, 0, 0};
static const uint8_t CMD_CTR_HEADER[16] = {0x82};  // remaining bytes zero

static uint8_t s_scratch[0x2000];

// ---------------------------------------------------------------- USB link

static void link_put(const void *data, size_t len) {
    const uint8_t *p = data;
    for (size_t i = 0; i < len; i++) putchar_raw(p[i]);  // no CRLF translation
}

static void put_le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put_le32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static uint32_t get_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void send_frame(uint8_t type, const void *payload, uint16_t len) {
    uint8_t hdr[LINK_MAGIC_LEN + 3];
    memcpy(hdr, LINK_MAGIC, LINK_MAGIC_LEN);
    hdr[4] = type;
    put_le16(&hdr[5], len);
    uint8_t trailer[4];
    put_le32(trailer, crc32_ieee(payload, len));

    link_put(hdr, sizeof hdr);
    link_put(payload, len);
    link_put(trailer, sizeof trailer);
    stdio_flush();
}

static void send_text(uint8_t type, const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n >= (int)sizeof buf) n = sizeof buf - 1;
    send_frame(type, buf, (uint16_t)n);
}

// ---------------------------------------------------------------- reader

static void read_cartridge(void) {
    uint8_t reply[4];

    cart_bus_set_clock_hz(NTR_CLOCK_HZ);
    cart_power_on();

    // Unencrypted NTR detection sequence, as the 3DS sends it.
    ntr_command(CMD_NTR_DUMMY, s_scratch, sizeof s_scratch);
    ntr_command(CMD_NTR_71, NULL, 0);
    ntr_command(CMD_NTR_CHIPID, reply, 4);
    ntr_command(CMD_NTR_CHIPID, reply, 4);
    const uint32_t chip_id = get_le32(reply);
    ntr_command(CMD_NTR_TYPE, reply, 4);
    const uint32_t chip_type = get_le32(reply);

    uint8_t info[8];
    put_le32(&info[0], chip_id);
    put_le32(&info[4], chip_type);
    send_frame(FRAME_CART_INFO, info, sizeof info);

    if (chip_id == 0xFFFFFFFFu || chip_id == 0) {
        send_text(FRAME_ERROR, "no response to chip ID (0x%08lX): check wiring, power, gap timing",
                  (unsigned long)chip_id);
        cart_power_off();
        return;
    }
    if (!(chip_id & CHIPID_IS_3DS)) {
        send_text(FRAME_ERROR, "chip ID 0x%08lX has bit28 clear: NTR/TWL (DS) card, not 3DS",
                  (unsigned long)chip_id);
        cart_power_off();
        return;
    }

    // Switch to 16-byte CTR commands.
    ntr_command(CMD_NTR_TO_CTR, NULL, 0);
    cart_bus_set_clock_hz(CTR_CLOCK_HZ);

    // Command 0x82: the only unencrypted CTR reply. 0x200 bytes of
    // NCSD[0x1000..0x11FF] (card seed + copy of the first NCCH header),
    // followed by a 4-byte CRC.
    uint8_t status = 0;
    static uint8_t block[0x200 + 4];
    if (!ctr_command(CMD_CTR_HEADER, block, sizeof block, &status)) {
        send_text(FRAME_ERROR, "CTR 0x82: no ready status byte (last 0x%02X)", status);
        cart_power_off();
        return;
    }

    static uint8_t seed_frame[0x200 + 8];
    memcpy(seed_frame, block, 0x200);
    put_le32(&seed_frame[0x200], get_le32(&block[0x200]));    // CRC as sent by card
    put_le32(&seed_frame[0x204], crc32_ieee(block, 0x200));   // CRC computed here
    send_frame(FRAME_SEED_HEADER, seed_frame, sizeof seed_frame);

    send_text(FRAME_STOPPED,
              "stopped before CTR cmd 0x83: card-bus encryption (SNOW 2.0/RC4) "
              "constants are not public; NCSD, unique ID and CARD2 save need it");
    cart_power_off();
}

int main(void) {
    stdio_init_all();
    cart_bus_init();

    bool present = false;
    while (true) {
        const bool inserted = cart_inserted();
        if (inserted && !present) {
            sleep_ms(100);  // debounce the insert switch
            if (cart_inserted()) {
                present = true;
                read_cartridge();
            }
        } else if (!inserted && present) {
            present = false;
            cart_power_off();
            send_frame(FRAME_CART_REMOVED, NULL, 0);
        }
        sleep_ms(20);
    }
}
