# Protocol notes and spec corrections

Primary source: **GBATEK** (problemkaputt.de/gbatek.htm), sections
*3DS Cartridge Registers* ("3DS Cartridge Protocol", "3DS Cartridge
Encryption", "CTRCARD Registers"), *3DS Files - NCSD Format*, *NCCH Format*,
*Savedata Gamecard FLASH Encryption and Wear Leveling*, and the AES keyslot
table. 3dbrew refused automated fetches while this was written, so nothing
below is quoted from it.

## 1. Blocker: the CTR card bus is encrypted after command 0x82

GBATEK's sequence, as the console sends it:

```
NTR  9F00000000000000                  2000h  dummy
NTR  71C93FE9BB0A3B18                  0      unknown/dummy constant
NTR  9000000000000000  (x2)            4      chip ID (e.g. 9000FEC2, bit28=1 -> 3DS)
NTR  A000000000000000                  4      chip type (bits 0-1 = card key index)
NTR  3E00000000000000                  0      enter 16-byte (CTR) mode
CTR  82 00..00                         200h   header/seed = NCSD[1000h..11FFh]  <- last unencrypted reply
CTR  83 00000000000000 rrrrrrrrrrrrrrrr 0     change seed (encrypted from here on)
CTR  A2 / A3 / C5 ...                         chip ID, chip type, "watchdog"
CTR  BF aaaaaaaaaaaaaa 0000000000000000 200h  read address (NCSD at 0, NCCH at 4000h, ...)
CTR  C6 00..00                         40h    unique ID (on-chip PROM)
```

How the console sets up the encryption:

1. It decrypts the card seed at NCSD[1010h] with AES-CCM, using keyslot 3Bh
   (KeyX set by the bootrom; KeyY, MAC and nonce are at NCSD[1000h/1020h/1030h]).
2. It loads the seed into the CTRCARD crypto hardware, which "reportedly use[s]
   SNOW 2.0 and RC4". GBATEK prints the algorithm with two constants,
   `cardrc4keyhalf` and `cardsnowiv`, redacted as unknown.

Without those constants an RP2040 cannot form any command after 0x82 or decrypt
any reply. That covers NCSD sector 0, the CARD2 writable-address field, the
unique ID, and the save area. The firmware therefore stops after 0x82.

The constants are not public. This project does not guess them and will not
include them.

## 2. Corrections to the original spec and code

| Original | Per GBATEK | Effect |
|---|---|---|
| NTR `00` returns the NCSD header (check "NCSD" at 0x100) | `00` is not in the 3DS sequence. NCSD[0..1FFh] is read with encrypted `BF` at address 0 | Use the unencrypted `82` block instead: its NCCH copy at 0x100 gives the program ID |
| Card2 save offset at NCSD+0x200 | Correct field ("Card Info Header", CARD2 writable address in media units), but it sits at CCI offset 0x200, which can only be read through encrypted `BF` | Not reachable yet |
| `C6` / `82` = Card2 save read | `C6` = Get Unique ID (40h bytes); `82` = header/seed | Command was wrong |
| `C7` = Card2 write/commit | GBATEK: writable-NAND card commands "are still unknown" | Write-back has no documented command |
| Ready byte 0x00 → 0x01 | Correct ("status byte instead of gaps") | Implemented |
| CRC32 poly 0x82608EDB checked on every block | 0x82608EDB is plain CRC-32 in Koopman notation. GBATEK: the card sends a CRC only for `82`/`BF`, and the value "doesn't actually look like a standard CRC32" | Reported, never treated as fatal |
| Clock ~4.2 → ~16.6 MHz | Correct (67 MHz ÷ 4..16) | Both phases start at 4 MHz for bring-up |
| Save KeyY = SHA-256(unique ID + NCCH header), keyslots 0x37/0x33 | Keyslots are right (New 3DS may use 0x1A/0x19). For carts mastered after firmware 6.0.0-11, KeyY = AES-CMAC (keyslot 2Fh, "v6.0 save key", whose KeyY is made by the RSA engine at boot) over SHA-256 of: exheader accessdesc signature[0..7], chip ID, chip type, 40h-byte unique ID, program ID, ExeFS `.code` hash | Also needs the exheader and the decrypted ExeFS header. A "header stub" holding only NCSD+NCCH headers cannot supply them |
| No CARD2 wear-leveling | Correct: wear leveling is CARD1 only | — |

## 3. Bugs fixed in the firmware

- **Command bytes all sent as 0x00:** `sm_config_set_out_shift(&c, false, …)`
  shifts left, so `out pins, 8` emitted bits 31..24 of a word holding the
  byte in bits 7..0.
- **Two CLK pulses per byte:** `write_byte` fell through into `read_byte`,
  and the program wrapped back. Reads were free-running, so RX bytes were
  misaligned.
- **CLK parked low while idle:** with `side_set opt`, the stalled `out … side 0`
  held CLK low while waiting for data. The console idles CLK high.
- **Binary frames corrupted:** stdio translates `\n` to `\r\n` by default.
  Fixed with `putchar_raw` plus `PICO_STDIO_DEFAULT_CRLF=0`.
- **No command/data gap on NTR commands.** Fixed: CLK is held high for
  `NTR_GAP_US`.
- **Card back-powered while off:** /RCS and /RST were driven high with VCC off.
  All lines now go low before VCC is cut.
- `card2_offset_units` was never filled in, and the 0x200-byte read could not
  reach offset 0x200 anyway.

## 4. Open questions for bring-up (needs a logic analyser)

- Which CLK edge the card uses to drive DAT. The RX program samples late in
  the low phase, which works for either edge, but NTR replies may then be
  offset by one byte. CTR status polling re-aligns on its own.
- Gap length for raw NTR commands (`NTR_GAP_US`, default 1 ms).
- Whether a status byte precedes each 200h block of a multi-block `82` read.
