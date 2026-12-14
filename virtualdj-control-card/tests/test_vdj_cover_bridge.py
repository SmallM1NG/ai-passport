#!/usr/bin/env python3
"""Host tests for tools/vdj_cover_bridge.py (embedded cover parsers & RGB565 encoder)."""

from __future__ import annotations

import io
import struct
import sys
import tempfile
import unittest
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import vdj_cover_bridge as bridge  # noqa: E402


def make_png(color: tuple[int, int, int], size: tuple[int, int] = (32, 32)) -> bytes:
    buf = io.BytesIO()
    Image.new("RGB", size, color).save(buf, format="PNG")
    return buf.getvalue()


class CoverBridgeTests(unittest.TestCase):
    def test_rgb565_little_endian_encoding(self) -> None:
        red = bridge.image_bytes_to_pixels(make_png((255, 0, 0)), 80, 80, "rgb565")
        self.assertEqual(len(red), 80 * 80 * 2)
        # RGB565 pure red = 0xF800 -> little-endian bytes 0x00, 0xF8
        self.assertEqual(red[0:2], b"\x00\xf8")

        green = bridge.image_bytes_to_pixels(make_png((0, 255, 0)), 16, 16, "rgb565")
        # RGB565 pure green = 0x07E0 -> little-endian bytes 0xE0, 0x07
        self.assertEqual(green[0:2], b"\xe0\x07")

        blue = bridge.image_bytes_to_pixels(make_png((0, 0, 255)), 16, 16, "rgb565")
        # RGB565 pure blue = 0x001F -> little-endian bytes 0x1F, 0x00
        self.assertEqual(blue[0:2], b"\x1f\x00")

        gray = bridge.image_bytes_to_pixels(make_png((255, 255, 255)), 80, 80, "l8")
        self.assertEqual(len(gray), 80 * 80)
        self.assertEqual(gray[0], 255)

    def test_extract_id3v2_apic(self) -> None:
        png = make_png((255, 0, 0))
        apic_payload = b"\x00image/png\x00\x03\x00" + png
        frame = b"APIC" + struct.pack(">I", len(apic_payload)) + b"\x00\x00" + apic_payload
        size = len(frame)
        syncsafe = bytes([
            (size >> 21) & 0x7F,
            (size >> 14) & 0x7F,
            (size >> 7) & 0x7F,
            size & 0x7F,
        ])
        mp3_blob = b"ID3\x03\x00\x00" + syncsafe + frame + b"\xff\xfb\x90\x00"
        extracted = bridge.extract_id3v2_cover(mp3_blob)
        self.assertEqual(extracted, png)

    def test_extract_flac_picture(self) -> None:
        png = make_png((0, 255, 0))
        mime = b"image/png"
        block = (
            struct.pack(">I", 3)
            + struct.pack(">I", len(mime)) + mime
            + struct.pack(">I", 0)
            + struct.pack(">IIII", 32, 32, 24, 0)
            + struct.pack(">I", len(png)) + png
        )
        hdr = bytes([0x80 | 6, (len(block) >> 16) & 0xFF, (len(block) >> 8) & 0xFF, len(block) & 0xFF])
        flac_blob = b"fLaC" + hdr + block
        self.assertEqual(bridge.extract_flac_cover(flac_blob), png)

    def test_extract_mp4_covr(self) -> None:
        png = make_png((0, 0, 255))
        data_box = struct.pack(">I4sII", 16 + len(png), b"data", 14, 0) + png
        covr_box = struct.pack(">I4s", 8 + len(data_box), b"covr") + data_box
        ilst_box = struct.pack(">I4s", 8 + len(covr_box), b"ilst") + covr_box
        meta_box = struct.pack(">I4sI", 12 + len(ilst_box), b"meta", 0) + ilst_box
        udta_box = struct.pack(">I4s", 8 + len(meta_box), b"udta") + meta_box
        moov_box = struct.pack(">I4s", 8 + len(udta_box), b"moov") + udta_box
        self.assertEqual(bridge.extract_mp4_cover(moov_box), png)

    def test_sidecar_fallback(self) -> None:
        png = make_png((200, 100, 50))
        with tempfile.TemporaryDirectory() as td:
            p = Path(td)
            audio = p / "track.wav"
            audio.write_bytes(b"RIFF\x00\x00\x00\x00WAVE")
            (p / "cover.png").write_bytes(png)
            self.assertEqual(bridge.extract_cover_bytes(audio), png)


if __name__ == "__main__":
    unittest.main()
