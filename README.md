# 3DS cartridge reader (RP2040)

A USB reader that talks to 3DS gamecards through a Slot-1 connector, with an
RP2040 driving the parallel bus from PIO and a Python tool on the PC.

**Current status: stage 1.** The reader detects the card, enters 16-byte CTR
mode and reads the unencrypted `0x82` header. That header identifies the game
(title ID and product code). Dumping saves is **not possible yet**: every card
command after `0x82` is encrypted with a SNOW 2.0/RC4 scheme whose constants
are not public. See [docs/protocol-notes.md](docs/protocol-notes.md) for the
details, sources, and the corrections made to the original design.

| Stage | Status |
|---|---|
| PIO bus driver, power/reset sequencing, insert detection | Done; PIO verified in a cycle-level emulator, not yet on hardware |
| NTR detection (`9F`, `71…`, `90`, `A0`), CTR switch (`3E`), CTR `82` with status polling | Done; untested on hardware |
| Framed USB link and host decoder (game identification) | Done; unit-tested |
| CTR secure channel (`83` onward): NCSD, unique ID, CARD2 save | **Blocked**: cipher constants not public |
| Save decryption (keyslot 0x37/0x33 via `boot9.bin`), DISA → `main` | Depends on the stage above |
| Write-back | Blocked: GBATEK lists the writable-NAND card commands as unknown |

To get PKHeX-ready `main` files today, use a homebrew 3DS with a save manager
such as Checkpoint. It reads saves through the console's own cartridge
hardware.

## Wiring (Slot-1 → RP2040, 3.3 V logic)

| Slot pin | Signal | RP2040 |
|---|---|---|
| 1, 17 | GND | GND |
| 2 | CLK | GPIO 8 (PIO side-set) |
| 3 | — | NC |
| 4 | /ROMCS | GPIO 9 |
| 5 | /RESET | GPIO 10 |
| 6 | /SaveCS (SPI save, DS carts) | 10 kΩ pull-up to 3.3 V |
| 7 | IRQ | NC |
| 8 | VCC 3.3 V | High-side P-MOSFET, gate on GPIO 13 (low = on), gate pull-up so the slot is off at boot |
| 9–16 | D0–D7 | GPIO 0–7 |
| 18 / 19 | Insert switch | GPIO 11 (internal pull-up) / GND |

## Build and run

Firmware (needs the [Pico SDK](https://github.com/raspberrypi/pico-sdk) and `arm-none-eabi-gcc`):

```sh
export PICO_SDK_PATH=/path/to/pico-sdk
cmake -S firmware -B build && cmake --build build
# copy build/cart_reader.uf2 to the RP2040 in BOOTSEL mode
```

Host:

```sh
pip install -r host/requirements.txt
python host/cart_reader.py --port /dev/ttyACM0   # COM4 on Windows
```

When a card is inserted the tool prints the chip ID, game and product code. It
saves the `0x82` block to `extracted/<Game>_<TitleID>/ctr_cmd82_seed_header.bin`.

Tests (no hardware needed):

```sh
tests/run_host_tests.sh
```

## Layout

```
firmware/cart_bus.pio     PIO programs (TX / RX, one CLK per byte, CLK idles high)
firmware/cart_bus.[ch]    power sequencing, NTR and CTR command transport
firmware/main.c           insert detection and read sequence, USB framing
firmware/link_protocol.h  frame format shared with the host
host/cart_reader.py       frame decoder, header parser, game identification
docs/protocol-notes.md    protocol references, blocker, spec corrections
```
