#pragma once
#include <stddef.h>
#include <stdint.h>

// Standard CRC-32 (IEEE 802.3, reflected poly 0xEDB88320, init/xorout
// 0xFFFFFFFF); identical to zlib.crc32(). Note that 0x82608EDB, the value in
// the original spec, is the same polynomial written in Koopman notation.
uint32_t crc32_ieee(const uint8_t *data, size_t len);
uint32_t crc32_ieee_update(uint32_t crc, const uint8_t *data, size_t len);
