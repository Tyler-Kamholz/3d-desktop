#!/usr/bin/env python3
"""Host side of the RP2040 3DS cartridge reader.

Listens on the reader's USB CDC port, decodes the framed messages defined in
firmware/link_protocol.h, identifies the inserted game from the unencrypted
CTR command 0x82 reply (NCSD[0x1000..0x11FF]), and stores that block on disk.

The firmware stops before the encrypted part of the card protocol, so no save
data reaches this script yet (see docs/protocol-notes.md).
"""

from __future__ import annotations

import argparse
import struct
import sys
import zlib
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Iterator

MAGIC = b"C3DS"
HEADER = struct.Struct("<4sBH")  # magic, type, payload length
MAX_PAYLOAD = 0x1000

FRAME_LOG = 0x01
FRAME_CART_INFO = 0x02
FRAME_SEED_HEADER = 0x03
FRAME_ERROR = 0x04
FRAME_CART_REMOVED = 0x05
FRAME_STOPPED = 0x06

CHIPID_IS_3DS = 1 << 28

POKEMON_TITLES = {
    0x0004000000055D00: "Pokemon_X",
    0x0004000000055E00: "Pokemon_Y",
    0x000400000011C400: "Pokemon_Omega_Ruby",
    0x000400000011C500: "Pokemon_Alpha_Sapphire",
    0x0004000000164800: "Pokemon_Sun",
    0x0004000000175E00: "Pokemon_Moon",
    0x00040000001B5000: "Pokemon_Ultra_Sun",
    0x00040000001B5100: "Pokemon_Ultra_Moon",
}


@dataclass(frozen=True)
class Frame:
    type: int
    payload: bytes


class FrameReader:
    """Pulls frames out of a byte stream, re-synchronising on the magic.

    `read(n)` must return up to n bytes, or b"" on timeout.
    """

    def __init__(self, read: Callable[[int], bytes]):
        self._read = read
        self.bad_frames = 0

    def _read_exact(self, n: int) -> bytes | None:
        buf = bytearray()
        while len(buf) < n:
            chunk = self._read(n - len(buf))
            if not chunk:
                return None
            buf += chunk
        return bytes(buf)

    def _sync(self) -> bool:
        window = b""
        while window != MAGIC:
            byte = self._read(1)
            if not byte:
                return False
            window = (window + byte)[-len(MAGIC):]
        return True

    def next_frame(self) -> Frame | None:
        """Next valid frame, or None when the stream times out."""
        while True:
            if not self._sync():
                return None
            rest = self._read_exact(HEADER.size - len(MAGIC))
            if rest is None:
                return None
            _, ftype, length = HEADER.unpack(MAGIC + rest)
            if length > MAX_PAYLOAD:
                self.bad_frames += 1
                continue
            body = self._read_exact(length + 4)
            if body is None:
                return None
            payload, (crc,) = body[:length], struct.unpack("<I", body[length:])
            if zlib.crc32(payload) != crc:
                self.bad_frames += 1
                continue
            return Frame(ftype, payload)

    def __iter__(self) -> Iterator[Frame]:
        while True:
            frame = self.next_frame()
            if frame is not None:
                yield frame


@dataclass(frozen=True)
class SeedHeader:
    """CTR command 0x82 reply = NCSD[0x1000..0x11FF] (GBATEK 'Card Info Header').

    0x000  16  card seed KeyY (first u64 = Media ID = first NCCH partition ID)
    0x010  16  encrypted card seed (AES-CCM, keyslot 0x3B)
    0x020  16  card seed MAC
    0x030  12  card seed nonce
    0x100 256  copy of the first NCCH header without its RSA signature, so
               block offsets equal NCCH header offsets from 0x100 on.
    """

    raw: bytes
    media_id: int
    ncch_magic_ok: bool
    partition_id: int
    program_id: int
    maker_code: str
    product_code: str

    @property
    def title_id(self) -> int:
        return self.program_id if self.ncch_magic_ok else self.media_id

    @property
    def game_name(self) -> str:
        return POKEMON_TITLES.get(self.title_id, f"Unknown_{self.title_id:016X}")


def parse_seed_header(block: bytes) -> SeedHeader:
    if len(block) < 0x200:
        raise ValueError(f"seed header must be 0x200 bytes, got {len(block):#x}")
    ncch_ok = block[0x100:0x104] == b"NCCH"
    return SeedHeader(
        raw=bytes(block[:0x200]),
        media_id=struct.unpack_from("<Q", block, 0x000)[0],
        ncch_magic_ok=ncch_ok,
        partition_id=struct.unpack_from("<Q", block, 0x108)[0],
        program_id=struct.unpack_from("<Q", block, 0x118)[0],
        maker_code=block[0x110:0x112].decode("ascii", "replace"),
        product_code=block[0x150:0x160].split(b"\0", 1)[0].decode("ascii", "replace"),
    )


def handle_frame(frame: Frame, out_dir: Path, log: Callable[[str], None] = print) -> Path | None:
    """Acts on one frame. Returns the path written, if any."""
    p = frame.payload
    if frame.type == FRAME_LOG:
        log(f"[fw] {p.decode('ascii', 'replace')}")
    elif frame.type == FRAME_ERROR:
        log(f"[!] {p.decode('ascii', 'replace')}")
    elif frame.type == FRAME_STOPPED:
        log(f"[*] {p.decode('ascii', 'replace')}")
    elif frame.type == FRAME_CART_REMOVED:
        log("[*] Cartridge removed.")
    elif frame.type == FRAME_CART_INFO and len(p) == 8:
        chip_id, chip_type = struct.unpack("<II", p)
        kind = "3DS" if chip_id & CHIPID_IS_3DS else "DS/DSi"
        log(f"[*] Cartridge detected: chip ID {chip_id:08X} ({kind}), "
            f"chip type {chip_type:08X} (card key index {chip_type & 3})")
    elif frame.type == FRAME_SEED_HEADER and len(p) == 0x208:
        card_crc, calc_crc = struct.unpack_from("<II", p, 0x200)
        hdr = parse_seed_header(p[:0x200])
        crc_note = "match" if card_crc == calc_crc else "differ (expected per GBATEK, not an error)"
        log(f"[+] {hdr.game_name}  title {hdr.title_id:016X}  product '{hdr.product_code}'")
        if not hdr.ncch_magic_ok:
            log("[!] No NCCH magic at 0x100: header bytes look wrong (bus timing or alignment?)")
        log(f"    CRC card={card_crc:08X} calc={calc_crc:08X} ({crc_note})")
        work = out_dir / f"{hdr.game_name}_{hdr.title_id:016X}"
        work.mkdir(parents=True, exist_ok=True)
        path = work / "ctr_cmd82_seed_header.bin"
        path.write_bytes(hdr.raw)
        log(f"    saved {path}")
        return path
    else:
        log(f"[?] Unexpected frame type {frame.type:#04x} ({len(p)} bytes)")
    return None


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--port", required=True,
                    help="reader serial port, e.g. COM4, /dev/ttyACM0, /dev/cu.usbmodem1101")
    ap.add_argument("--out", type=Path, default=Path("extracted"), help="output directory")
    args = ap.parse_args(argv)

    try:
        import serial  # pyserial
    except ImportError:
        print("pyserial is required: pip install -r host/requirements.txt", file=sys.stderr)
        return 1

    args.out.mkdir(parents=True, exist_ok=True)
    print(f"[*] Listening on {args.port}; insert a cartridge.")
    # USB CDC ignores the baud rate.
    with serial.Serial(args.port, 115200, timeout=1) as ser:
        reader = FrameReader(ser.read)
        try:
            for frame in reader:
                handle_frame(frame, args.out)
        except KeyboardInterrupt:
            pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
