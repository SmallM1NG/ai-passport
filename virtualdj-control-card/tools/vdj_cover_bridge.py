#!/usr/bin/env python3
"""Lightweight PC cover-art bridge for VirtualDJ + FoloToy AI Passport.

Runs on the same computer as VirtualDJ (with the Network Control plugin enabled).
When AI Passport requests:
    GET /cover?deck=master&w=80&h=80&fmt=rgb565
this bridge:
1. Queries VirtualDJ Network Control for `deck <deck> get_loaded_song "filepath"`.
2. Extracts embedded album artwork from the local audio file (MP3 ID3v2 APIC,
   FLAC METADATA_BLOCK_PICTURE, MP4/M4A covr; uses mutagen if available, with
   a zero-dependency binary parser fallback + sidecar cover.jpg/folder.jpg).
3. Center-crops and resizes the cover with Pillow to w x h, converts it to
   little-endian RGB565 (LVGL 9 native LV_COLOR_FORMAT_RGB565) or L8 grayscale,
   caches the result by (filepath, mtime, w, h, fmt), and returns raw bytes.

Usage:
    python tools/vdj_cover_bridge.py --vdj-port 80 --port 8081
    python tools/vdj_cover_bridge.py --vdj-port 80 --token mypass --port 8081
"""

from __future__ import annotations

import argparse
import base64
import io
import os
import struct
import sys
import urllib.error
import urllib.parse
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from PIL import Image, ImageOps

SIDECAR_NAMES = (
    "cover.jpg", "cover.jpeg", "cover.png", "cover.webp",
    "folder.jpg", "folder.jpeg", "folder.png",
    "front.jpg", "front.jpeg", "front.png",
    "album.jpg", "album.png",
)


def _syncsafe_u32(b: bytes) -> int:
    return ((b[0] & 0x7F) << 21) | ((b[1] & 0x7F) << 14) | ((b[2] & 0x7F) << 7) | (b[3] & 0x7F)


def extract_id3v2_cover(data: bytes) -> bytes | None:
    """Extract first APIC/PIC image payload from an ID3v2 header."""
    if len(data) < 10 or data[:3] != b"ID3":
        return None
    ver_major = data[3]
    flags = data[5]
    tag_size = _syncsafe_u32(data[6:10])
    pos = 10
    end = min(len(data), 10 + tag_size)

    if flags & 0x40:  # Extended header
        if pos + 4 > end:
            return None
        ext_size = _syncsafe_u32(data[pos : pos + 4]) if ver_major == 4 else struct.unpack(">I", data[pos : pos + 4])[0]
        pos += ext_size if ver_major == 4 else (4 + ext_size)

    while pos + (6 if ver_major == 2 else 10) <= end:
        if ver_major == 2:
            fid = data[pos : pos + 3]
            if fid == b"\x00\x00\x00":
                break
            fsize = (data[pos + 3] << 16) | (data[pos + 4] << 8) | data[pos + 5]
            fstart = pos + 6
        else:
            fid = data[pos : pos + 4]
            if fid == b"\x00\x00\x00\x00":
                break
            fsize = _syncsafe_u32(data[pos + 4 : pos + 8]) if ver_major == 4 else struct.unpack(">I", data[pos + 4 : pos + 8])[0]
            fstart = pos + 10

        fend = fstart + fsize
        if fsize <= 0 or fend > end:
            break

        if fid == b"APIC" and fsize > 4:
            payload = data[fstart:fend]
            enc = payload[0]
            mime_end = payload.find(b"\x00", 1)
            if mime_end == -1 or mime_end + 2 >= len(payload):
                pos = fend
                continue
            # Skip picture type byte (1 byte), then description terminated by 0x00 (or 0x00 0x00 for UTF-16)
            desc_pos = mime_end + 2
            if enc in (1, 2):
                idx = desc_pos
                while idx + 1 < len(payload) and not (payload[idx] == 0 and payload[idx + 1] == 0):
                    idx += 2
                img_start = idx + 2
            else:
                idx = payload.find(b"\x00", desc_pos)
                img_start = (idx + 1) if idx != -1 else len(payload)
            if img_start < len(payload):
                return payload[img_start:]
        elif fid == b"PIC" and fsize > 6:
            payload = data[fstart:fend]
            enc = payload[0]
            desc_pos = 5  # 1 enc + 3 format + 1 pic type
            if enc in (1, 2):
                idx = desc_pos
                while idx + 1 < len(payload) and not (payload[idx] == 0 and payload[idx + 1] == 0):
                    idx += 2
                img_start = idx + 2
            else:
                idx = payload.find(b"\x00", desc_pos)
                img_start = (idx + 1) if idx != -1 else len(payload)
            if img_start < len(payload):
                return payload[img_start:]

        pos = fend
    return None


def extract_flac_cover(data: bytes) -> bytes | None:
    """Extract first PICTURE metadata block from a FLAC stream."""
    if len(data) < 8 or data[:4] != b"fLaC":
        return None
    pos = 4
    while pos + 4 <= len(data):
        hdr = data[pos]
        is_last = bool(hdr & 0x80)
        btype = hdr & 0x7F
        blen = (data[pos + 1] << 16) | (data[pos + 2] << 8) | data[pos + 3]
        bstart = pos + 4
        bend = bstart + blen
        if bend > len(data):
            break
        if btype == 6 and blen >= 32:
            block = data[bstart:bend]
            o = 4  # picture type
            mime_len = struct.unpack(">I", block[o : o + 4])[0]
            o += 4 + mime_len
            if o + 4 > len(block):
                break
            desc_len = struct.unpack(">I", block[o : o + 4])[0]
            o += 4 + desc_len + 16  # width, height, depth, colors
            if o + 4 > len(block):
                break
            pic_len = struct.unpack(">I", block[o : o + 4])[0]
            o += 4
            if o + pic_len <= len(block) and pic_len > 0:
                return block[o : o + pic_len]
        pos = bend
        if is_last:
            break
    return None


def extract_mp4_cover(data: bytes) -> bytes | None:
    """Walk MP4/M4A box hierarchy to locate moov/udta/meta/ilst/covr/data."""
    containers = {b"moov", b"udta", b"meta", b"ilst", b"covr"}

    def walk(start: int, end: int) -> bytes | None:
        p = start
        while p + 8 <= end:
            size, btype = struct.unpack(">I4s", data[p : p + 8])
            hdr_len = 8
            if size == 1:
                if p + 16 > end:
                    return None
                size = struct.unpack(">Q", data[p + 8 : p + 16])[0]
                hdr_len = 16
            elif size == 0:
                size = end - p
            if size < hdr_len or p + size > end:
                return None
            c_start = p + hdr_len
            c_end = p + size
            if btype == b"data" and c_end - c_start > 8:
                # 4 bytes type indicator (13=JPEG, 14=PNG) + 4 bytes locale
                return data[c_start + 8 : c_end]
            if btype in containers:
                inner_start = c_start + 4 if btype == b"meta" else c_start
                found = walk(inner_start, c_end)
                if found:
                    return found
            p = c_end
        return None

    return walk(0, len(data))


def extract_cover_bytes(audio_path: Path) -> bytes | None:
    """Extract embedded cover art (or sidecar image) for an audio file path."""
    if not audio_path.is_file():
        return None

    # Optional mutagen support if installed in user's Python environment
    try:
        import mutagen  # type: ignore

        mf = mutagen.File(str(audio_path))
        if mf is not None:
            # FLAC / OGG pictures
            pics = getattr(mf, "pictures", None)
            if pics:
                return bytes(pics[0].data)
            tags = getattr(mf, "tags", None)
            if tags is not None:
                for k in tags.keys():
                    if str(k).startswith("APIC"):
                        return bytes(tags[k].data)
                if "covr" in tags and tags["covr"]:
                    return bytes(tags["covr"][0])
                if "metadata_block_picture" in tags and tags["metadata_block_picture"]:
                    raw_pic = base64.b64decode(tags["metadata_block_picture"][0])
                    if len(raw_pic) > 32:
                        o = 4
                        ml = struct.unpack(">I", raw_pic[o : o + 4])[0]
                        o += 4 + ml
                        dl = struct.unpack(">I", raw_pic[o : o + 4])[0]
                        o += 4 + dl + 16
                        pl = struct.unpack(">I", raw_pic[o : o + 4])[0]
                        return raw_pic[o + 4 : o + 4 + pl]
    except Exception:
        pass

    # Zero-dependency binary parser (reads up to first 6 MiB for headers/metadata)
    try:
        with audio_path.open("rb") as f:
            head = f.read(6 * 1024 * 1024)
        ext = audio_path.suffix.lower()
        img = None
        if head[:3] == b"ID3":
            img = extract_id3v2_cover(head)
        elif head[:4] == b"fLaC":
            img = extract_flac_cover(head)
        elif ext in (".m4a", ".mp4", ".aac", ".alac") or head[4:8] == b"ftyp":
            img = extract_mp4_cover(head)
            if img is None and audio_path.stat().st_size > len(head):
                # Some M4A files place moov atom at the end of the file
                img = extract_mp4_cover(audio_path.read_bytes())
        if img:
            return img
    except OSError:
        return None

    # Fallback: sidecar cover image in same directory
    folder = audio_path.parent
    for name in SIDECAR_NAMES:
        cand = folder / name
        if cand.is_file():
            try:
                return cand.read_bytes()
            except OSError:
                continue
    return None


def image_bytes_to_pixels(raw_img: bytes, width: int, height: int, fmt: str) -> bytes:
    """Center-crop, resize, and encode raw image bytes into RGB565 LE or L8."""
    with Image.open(io.BytesIO(raw_img)) as im:
        im = ImageOps.exif_transpose(im)
        im = ImageOps.fit(im.convert("RGB"), (width, height), method=Image.Resampling.LANCZOS)
        if fmt == "l8":
            return im.convert("L").tobytes()
        # Standard little-endian RGB565 matching LVGL 9 LV_COLOR_FORMAT_RGB565
        rgb = im.tobytes()
        out = bytearray(width * height * 2)
        j = 0
        for i in range(0, len(rgb), 3):
            r = rgb[i]
            g = rgb[i + 1]
            b = rgb[i + 2]
            px = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
            out[j] = px & 0xFF
            out[j + 1] = (px >> 8) & 0xFF
            j += 2
        return bytes(out)


def query_vdj_filepath(vdj_url: str, deck: str, token: str, timeout: float = 1.5) -> str:
    deck_expr = f"deck {deck}" if deck in ("1", "2", "3", "4") else "deck master"
    script = f"{deck_expr} loaded ? {deck_expr} get_filepath : get_text ''"
    req = urllib.request.Request(
        f"{vdj_url.rstrip('/')}/query",
        data=script.encode("utf-8"),
        method="POST",
        headers={"Content-Type": "text/plain"},
    )
    if token:
        req.add_header("Authorization", f"Bearer {token}")
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.read().decode("utf-8", errors="replace").strip()


class CoverBridgeServer(ThreadingHTTPServer):
    def __init__(self, server_address: tuple[str, int], vdj_url: str, token: str):
        super().__init__(server_address, CoverBridgeHandler)
        self.vdj_url = vdj_url
        self.token = token
        self.cache: dict[tuple[str, int, int, int, str], bytes | None] = {}


class CoverBridgeHandler(BaseHTTPRequestHandler):
    server: CoverBridgeServer

    def log_message(self, fmt: str, *args: object) -> None:
        sys.stdout.write(f"[cover-bridge] {self.address_string()} - {fmt % args}\n")

    def do_GET(self) -> None:  # noqa: N802
        parsed = urllib.parse.urlsplit(self.path)
        if parsed.path == "/health":
            self.send_response(200)
            self.send_header("Content-Type", "text/plain")
            self.end_headers()
            self.wfile.write(b"ok\n")
            return

        if parsed.path != "/cover":
            self.send_response(404)
            self.end_headers()
            return

        qs = urllib.parse.parse_qs(parsed.query)
        deck = qs.get("deck", ["master"])[0]
        fmt = qs.get("fmt", ["rgb565"])[0].lower()
        if fmt not in ("rgb565", "l8"):
            fmt = "rgb565"
        try:
            w = max(16, min(160, int(qs.get("w", ["80"])[0])))
            h = max(16, min(160, int(qs.get("h", ["80"])[0])))
        except ValueError:
            w, h = 80, 80

        try:
            filepath = query_vdj_filepath(self.server.vdj_url, deck, self.server.token)
        except Exception as exc:
            self.send_response(502)
            self.send_header("Content-Type", "text/plain")
            self.end_headers()
            self.wfile.write(f"VDJ query failed: {exc}\n".encode("utf-8"))
            return

        if not filepath:
            self.send_response(204)
            self.end_headers()
            return

        path = Path(filepath)
        try:
            mtime = int(os.path.getmtime(path))
        except OSError:
            self.send_response(204)
            self.end_headers()
            return

        cache_key = (filepath, mtime, w, h, fmt)
        if cache_key in self.server.cache:
            payload = self.server.cache[cache_key]
        else:
            raw_img = extract_cover_bytes(path)
            payload = None
            if raw_img:
                try:
                    payload = image_bytes_to_pixels(raw_img, w, h, fmt)
                except Exception:
                    payload = None
            if len(self.server.cache) > 64:
                self.server.cache.clear()
            self.server.cache[cache_key] = payload

        if not payload:
            self.send_response(204)
            self.end_headers()
            return

        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(payload)))
        self.send_header("X-Cover-Width", str(w))
        self.send_header("X-Cover-Height", str(h))
        self.send_header("X-Cover-Format", fmt)
        self.end_headers()
        self.wfile.write(payload)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bind", default="0.0.0.0", help="Listen address (default: 0.0.0.0)")
    parser.add_argument("--port", type=int, default=8081, help="Cover bridge HTTP port (default: 8081)")
    parser.add_argument("--vdj-host", default="127.0.0.1", help="VirtualDJ Network Control host (default: 127.0.0.1)")
    parser.add_argument("--vdj-port", type=int, default=80, help="VirtualDJ Network Control port (default: 80)")
    parser.add_argument("--token", default="", help="Optional VirtualDJ Bearer password")
    args = parser.parse_args(argv)

    vdj_url = f"http://{args.vdj_host}:{args.vdj_port}"
    srv = CoverBridgeServer((args.bind, args.port), vdj_url, args.token)
    print(f"VDJ Cover Bridge listening on http://{args.bind}:{args.port} -> {vdj_url}")
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        srv.server_close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
