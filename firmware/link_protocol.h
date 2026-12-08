#pragma once
// Framing between the RP2040 and the host over USB CDC.
//
//   "C3DS" | type:u8 | length:u16 LE | payload[length] | crc32(payload):u32 LE
//
// The host re-synchronises on the magic, so a dropped byte only costs one
// frame. Keep host/cart_reader.py in step with this file.

#define LINK_MAGIC "C3DS"
#define LINK_MAGIC_LEN 4

enum link_frame_type {
    FRAME_LOG          = 0x01,  // ASCII text
    FRAME_CART_INFO    = 0x02,  // u32 chip_id (cmd 0x90), u32 chip_type (cmd 0xA0), LE
    FRAME_SEED_HEADER  = 0x03,  // 0x200 bytes of CTR cmd 0x82 (= NCSD[0x1000..0x11FF]),
                                // u32 crc as sent by the card, u32 crc computed here
    FRAME_ERROR        = 0x04,  // ASCII text
    FRAME_CART_REMOVED = 0x05,  // empty
    FRAME_STOPPED      = 0x06,  // ASCII text: where and why the read sequence ended
};
