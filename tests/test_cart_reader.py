import io
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "host"))

import cart_reader as cr  # noqa: E402


def frame(ftype: int, payload: bytes, corrupt: bool = False) -> bytes:
    crc = zlib.crc32(payload) ^ (1 if corrupt else 0)
    return cr.HEADER.pack(cr.MAGIC, ftype, len(payload)) + payload + struct.pack("<I", crc)


def seed_block(title_id: int, product: bytes = b"CTR-P-EKJA") -> bytes:
    b = bytearray(0x200)
    struct.pack_into("<Q", b, 0x000, title_id)        # Media ID
    b[0x100:0x104] = b"NCCH"
    struct.pack_into("<Q", b, 0x108, title_id)        # partition ID
    b[0x110:0x112] = b"01"                            # maker code
    struct.pack_into("<Q", b, 0x118, title_id)        # program ID
    b[0x150:0x150 + len(product)] = product
    return bytes(b)


class FrameReaderTests(unittest.TestCase):
    def reader(self, data: bytes) -> cr.FrameReader:
        return cr.FrameReader(io.BytesIO(data).read)

    def test_resyncs_past_garbage_and_bad_crc(self):
        data = (b"\x00garbage C3D"
                + frame(cr.FRAME_LOG, b"dropped", corrupt=True)
                + frame(cr.FRAME_LOG, b"hello")
                + frame(cr.FRAME_CART_REMOVED, b""))
        r = self.reader(data)
        self.assertEqual(r.next_frame(), cr.Frame(cr.FRAME_LOG, b"hello"))
        self.assertEqual(r.next_frame(), cr.Frame(cr.FRAME_CART_REMOVED, b""))
        self.assertIsNone(r.next_frame())
        self.assertEqual(r.bad_frames, 1)

    def test_truncated_frame_returns_none(self):
        self.assertIsNone(self.reader(frame(cr.FRAME_LOG, b"hello")[:-2]).next_frame())

    def test_oversized_length_is_skipped(self):
        bogus = cr.HEADER.pack(cr.MAGIC, cr.FRAME_LOG, 0xFFFF)
        r = self.reader(bogus + frame(cr.FRAME_LOG, b"ok"))
        self.assertEqual(r.next_frame().payload, b"ok")


class SeedHeaderTests(unittest.TestCase):
    def test_identifies_pokemon_x(self):
        h = cr.parse_seed_header(seed_block(0x0004000000055D00))
        self.assertTrue(h.ncch_magic_ok)
        self.assertEqual(h.game_name, "Pokemon_X")
        self.assertEqual(h.product_code, "CTR-P-EKJA")
        self.assertEqual(h.maker_code, "01")

    def test_unknown_title(self):
        h = cr.parse_seed_header(seed_block(0x0004000000123400))
        self.assertEqual(h.game_name, "Unknown_0004000000123400")

    def test_falls_back_to_media_id_without_ncch(self):
        b = bytearray(seed_block(0x0004000000164800))
        b[0x100:0x104] = b"\xff" * 4
        b[0x118:0x120] = b"\xff" * 8
        h = cr.parse_seed_header(bytes(b))
        self.assertFalse(h.ncch_magic_ok)
        self.assertEqual(h.game_name, "Pokemon_Sun")

    def test_rejects_short_block(self):
        with self.assertRaises(ValueError):
            cr.parse_seed_header(b"\0" * 0x100)

    def test_handle_frame_writes_block(self):
        block = seed_block(0x00040000001B5100)
        payload = block + struct.pack("<II", 0x12345678, zlib.crc32(block))
        with tempfile.TemporaryDirectory() as d:
            logs = []
            path = cr.handle_frame(cr.Frame(cr.FRAME_SEED_HEADER, payload), Path(d), logs.append)
            self.assertEqual(path.read_bytes(), block)
            self.assertIn("Pokemon_Ultra_Moon_00040000001B5100", str(path))
            self.assertTrue(any("Pokemon_Ultra_Moon" in line for line in logs))

    def test_cart_info_frame(self):
        logs = []
        cr.handle_frame(cr.Frame(cr.FRAME_CART_INFO, struct.pack("<II", 0x9000FEC2, 0)),
                        Path("."), logs.append)
        self.assertIn("9000FEC2 (3DS)", logs[0])


if __name__ == "__main__":
    unittest.main()
