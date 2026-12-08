// Host-side check that firmware/crc32.c matches standard CRC-32 (zlib).
#include <stdio.h>
#include <string.h>

#include "../firmware/crc32.h"

int main(void) {
    int fails = 0;
    const char *check = "123456789";
    uint32_t got = crc32_ieee((const uint8_t *)check, strlen(check));
    if (got != 0xCBF43926u) { printf("check value: got %08X\n", got); fails++; }

    if (crc32_ieee(NULL, 0) != 0) { printf("empty input not 0\n"); fails++; }

    // Chunked update must equal one-shot.
    uint32_t c = crc32_ieee_update(0, (const uint8_t *)check, 4);
    c = crc32_ieee_update(c, (const uint8_t *)check + 4, 5);
    if (c != got) { printf("chunked: got %08X\n", c); fails++; }

    // Print a 0x200 pattern's CRC so the runner can compare with zlib.
    uint8_t blk[0x200];
    for (int i = 0; i < 0x200; i++) blk[i] = (uint8_t)(i * 7 + 3);
    printf("%08X\n", crc32_ieee(blk, sizeof blk));
    return fails;
}
