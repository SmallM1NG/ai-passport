#!/usr/bin/env python3
"""Generate and self-verify an LVGL 9 PLAIN 4bpp CJK + Latin bitmap font.

Uses FORMAT0_TINY for contiguous ASCII (0x20..0x7E) and SPARSE_TINY for all
remaining code points (GB2312 Level-1 Hanzi, common Traditional Hanzi,
Hiragana/Katakana, Latin-1 accents, CJK punctuation, and U+3000 space).

Performs a strict per-pixel readback verification by re-parsing the emitted C
file and comparing every decoded glyph bitmap against the FreeType raster.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_FONT_CANDIDATES = (
    Path(r"C:\Windows\Fonts\NotoSansSC-VF.ttf"),
    Path("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"),
    Path("/usr/share/fonts/truetype/noto/NotoSansSC-Regular.ttf"),
)

# Common Traditional Hanzi frequently seen in Cantopop / J-pop / Mandopop tags
EXTRA_TRADITIONAL_HANZI = (
    "愛夢戀淚聲聽說風雲電飛與為無萬華國東亞車長開關門問間時會過還這個來從後發動點線經給"
    "紅藍綠黑銀鐵響樂歌曲轉輕遠邊選離難靜頭顏願飄餘魚鳥黃龍書買賣寫畫語詞詩話記認設試"
    "請讀誰讓變讓豐貓寶實對專導將當錄錄錯鏡長際隨雙雲靈青面頁順須題風飛館馬體高髮魚鳥"
    "點黨齊龍龜體藝藥蘇蘭處號虧蝕術衛裝見觀覺解言計訊記訪設許訴診評詞詢試詩話該詳認語"
    "誤說請諸諾讀變讓買費貼貴貿賀資賈賞質賴賺賽贈贊贏趕趙趣跡躍身車軌轉輪軟輕載較輔輩"
    "輝輸辦辭農這進遠違連週運過道達違遙遞遠適選遺還邊那郵鄭鄰釋里重野量金銀銅銘錄鋼錢"
    "錦錯鍵鎮鏡鐵長門閃閉開閒間閣閱關防阻阿附降限院陣除陰陳陸陽隊階際障礙隨險隱隻雙雜"
    "雞離難雨雪雲零雷電需震霜霞霧露霸靈青靜非面音頁頂項順須頌預領頭頻題額顏願類顧顯風"
    "飄飛食飯飲飾飽養餐餘館首香馬驅駐駕驗驚體高髮鬧鬱鬼魂魅魔魚鮮鳥鳴鳳麗麥麻黃點默鼓"
    "齊齒龍龜櫻澤邊廣國學實對將專師廣應戰戶戰據擬攜斷無時書會望來極構樂機權歡歲歸氣決"
    "沒沒淺溫滿漢演潔澤點燒熱燈營燦無為爭爾牆獨獸王現理琴瑤環畫當發白百盡監盤目眾睡知"
    "確禮神福離種積稱穩究空窗立章童端競竹笑筆第等簡節範築篇米精紅約純紙級細終組結絕統"
    "絲經綠維網緊緒線緣編練縛縣縫縮縱總績繁織繞繪繼續罪置羅美群義羽習翻老考者聯聰聲職"
    "聽肅肉腳臉臨臺與興舉舊舞艦節花芽芳若苦英茂范茶草荒荷莊莫華菲葉著萬落葉蒙蒼蓋蓮藍"
    "藝藥蘇蘭虎處虛號蟲蝶融衛表袋裝裏補製複襲西要見規視親覺覽觀角解觸言計討訓記設許訴"
    "詞試詩話該詳認語誤說請諾讀變讓谷豆豐象豪貌貝貞負財貢貧貨貪貫責貴買貸費貼貿賀資賞"
    "賢賣質賴賺賽贈贊贏赤走赴起超越趕趙趣足跌跑距跟跡路跳踏踐躍身車軌軍軒軟較輔輕載輩"
    "輝輪輸轉轟辛辭辨辯農迎近返這進遠連遲遊運過道達違遙適選遺還邊邁郵鄉鄰配酒醉醒醜醫"
    "采釋里重野量金針釣鈴銀銅銘銜銷錄錢錦錯鍋鍵鍾鎮鏡鐘鐵鑄鑑長門閃閉開閒間悶閘閣閱闊"
    "關闡防阻阿附降限院陣除陰陳陸陽隊階隔際障礙隨險隱隸隻雄雅集雇雙雜雞離難雨雪雲零雷"
    "電需震霜霞霧露霸霹靈青靜非靠面革鞋音韻響頁頂項順須頑頓頒頌預領頭頻顆題額顏願顛類"
    "顧顯風颯颱飄飛食飢飯飲飽飾養餐餘館首香馬馳駁駐駕駝駭駿騎騙騷驅驗驚驛驟體高髮鬆鬍"
    "鬥鬧鬱鬼魂魄魅魔魚魯鮮鯉鯨鳥鳴鴉鴨鴻鵝鶴鷹鷺鹼鹽麗麥麵麻黃黎黑默點黨鼓鼠齊齒齡龍"
    "楽桜駅気広黒実写真図声静戦続対沢聴伝読売発変歩宝満夢夜恋涙"
)


def build_codepoints() -> list[int]:
    cps: set[int] = set()
    # Printable ASCII
    for cp in range(0x20, 0x7F):
        cps.add(cp)
    # Latin-1 Supplement (accented letters, degree, multiply, etc.)
    for cp in range(0x00A0, 0x0100):
        cps.add(cp)
    # Common typographic & music symbols
    for ch in "–—‘’“”•…‰′″‹›€™♪♫♯♭★☆♥♡→←↑↓·×÷±°":
        cps.add(ord(ch))
    # Full-width space + CJK punctuation
    cps.add(0x3000)
    for cp in range(0x3001, 0x301F):
        cps.add(cp)
    # Full-width ASCII variants (common in Chinese/Japanese track titles)
    for cp in range(0xFF01, 0xFF5F):
        cps.add(cp)
    # Japanese Hiragana & Katakana
    for cp in range(0x3041, 0x3097):
        cps.add(cp)
    for cp in range(0x30A1, 0x30FD):
        cps.add(cp)
    # All 3,755 GB2312 Level-1 Simplified Chinese characters (rows 16..55 -> 0xB0..0xD7)
    for b1 in range(0xB0, 0xD8):
        for b2 in range(0xA1, 0xFF):
            if b1 == 0xD7 and b2 >= 0xFA:
                continue
            try:
                ch = bytes([b1, b2]).decode("gb2312")
            except UnicodeDecodeError:
                continue
            if len(ch) == 1:
                cps.add(ord(ch))
    # Common Traditional Hanzi
    for ch in EXTRA_TRADITIONAL_HANZI:
        cps.add(ord(ch))
    return sorted(cps)


def find_font_path(explicit: str | None) -> Path:
    if explicit:
        p = Path(explicit)
        if not p.is_file():
            raise FileNotFoundError(f"Font not found: {p}")
        return p
    for cand in DEFAULT_FONT_CANDIDATES:
        if cand.is_file():
            return cand
    raise FileNotFoundError("No supported CJK TTF/OTF font found on host")


def rasterize_glyph(
    font: ImageFont.FreeTypeFont,
    cp: int,
    px_size: int,
    ascent: int,
    descent: int,
) -> tuple[bytes, int, int, int, int, int]:
    """Return (packed_4bpp_bytes, box_w, box_h, ofs_x, ofs_y, adv_w_fp4)."""
    ch = chr(cp)
    adv_px = font.getlength(ch)
    if cp == 0x3000:
        # Full-width ideographic space: blank glyph with full em advance
        return b"", 0, 0, 0, 0, int(round(px_size * 16))
    if ch.isspace():
        adv = adv_px if adv_px > 0 else px_size * 0.35
        return b"", 0, 0, 0, 0, max(1, int(round(adv * 16)))

    # Render onto a padded canvas at known baseline so bbox coordinates are exact
    pad = px_size
    canvas_w = px_size * 3
    canvas_h = px_size * 3
    origin_x = pad
    baseline_y = pad + ascent
    img = Image.new("L", (canvas_w, canvas_h), 0)
    draw = ImageDraw.Draw(img)
    draw.text((origin_x, baseline_y), ch, fill=255, font=font, anchor="ls")

    # Quantize to 4bpp (0..15) before tight bounding box
    raw = img.tobytes()
    q = bytes((v + 8) // 17 for v in raw)
    q_img = Image.frombytes("L", (canvas_w, canvas_h), q)
    bbox = q_img.getbbox()
    if bbox is None:
        adv = adv_px if adv_px > 0 else px_size * 0.5
        return b"", 0, 0, 0, 0, max(1, int(round(adv * 16)))

    x0, y0, x1, y1 = bbox
    box_w = x1 - x0
    box_h = y1 - y0
    # Clamp to LVGL int8/uint8 descriptor limits safely
    if box_w > 255 or box_h > 255:
        raise ValueError(f"Glyph U+{cp:04X} box {box_w}x{box_h} exceeds uint8")

    # LVGL ofs_x: left offset from pen x; ofs_y: bottom offset above baseline
    # In image coords (y down): bottom pixel row is (y1 - 1), baseline is baseline_y.
    # LVGL places glyph bottom at (baseline - ofs_y), so ofs_y = baseline_y - y1.
    ofs_x = x0 - origin_x
    ofs_y = baseline_y - y1
    if not (-128 <= ofs_x <= 127 and -128 <= ofs_y <= 127):
        ofs_x = max(-128, min(127, ofs_x))
        ofs_y = max(-128, min(127, ofs_y))

    # Pack 4bpp high-nibble-first, contiguous across rows, padded to byte at glyph end
    nibbles: list[int] = []
    for yy in range(y0, y1):
        row_start = yy * canvas_w
        for xx in range(x0, x1):
            nibbles.append(q[row_start + xx] & 0x0F)
    if len(nibbles) & 1:
        nibbles.append(0)
    packed = bytes((nibbles[i] << 4) | nibbles[i + 1] for i in range(0, len(nibbles), 2))

    adv_fp4 = max(1, int(round(adv_px * 16)))
    if adv_fp4 > 4095:
        adv_fp4 = 4095
    return packed, box_w, box_h, ofs_x, ofs_y, adv_fp4


def verify_emitted_c(
    c_path: Path,
    expected_bitmaps: list[bytes],
    expected_dscs: list[tuple[int, int, int, int, int, int]],
    expected_cps: list[int],
) -> None:
    """Re-parse the generated C file and verify bitmaps, descriptors, and cmaps."""
    src = c_path.read_text(encoding="utf-8")

    bm_match = re.search(
        r"static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap\[\]\s*=\s*\{(.*?)\};",
        src,
        re.S,
    )
    if not bm_match:
        raise RuntimeError("Failed to parse glyph_bitmap from emitted C")
    parsed_bitmap = bytes(int(tok, 16) for tok in re.findall(r"0x[0-9a-fA-F]{2}", bm_match.group(1)))

    joined_expected = b"".join(expected_bitmaps)
    if parsed_bitmap != joined_expected:
        raise RuntimeError(
            f"Bitmap byte mismatch: parsed {len(parsed_bitmap)} != expected {len(joined_expected)}"
        )

    dsc_match = re.search(
        r"static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc\[\]\s*=\s*\{(.*?)\};",
        src,
        re.S,
    )
    if not dsc_match:
        raise RuntimeError("Failed to parse glyph_dsc from emitted C")
    rows = re.findall(
        r"\{\.bitmap_index\s*=\s*(\d+),\s*\.adv_w\s*=\s*(\d+),\s*\.box_w\s*=\s*(\d+),\s*\.box_h\s*=\s*(\d+),\s*\.ofs_x\s*=\s*(-?\d+),\s*\.ofs_y\s*=\s*(-?\d+)\}",
        dsc_match.group(1),
    )
    # Row 0 is LVGL's reserved id 0
    if len(rows) != len(expected_dscs) + 1:
        raise RuntimeError(f"glyph_dsc count mismatch: {len(rows)} != {len(expected_dscs) + 1}")

    for idx, (row, exp) in enumerate(zip(rows[1:], expected_dscs)):
        parsed_tuple = tuple(int(x) for x in row)
        if parsed_tuple != exp:
            raise RuntimeError(f"Descriptor mismatch at glyph {idx + 1}: {parsed_tuple} != {exp}")
        bi, _adv, bw, bh, _ox, _oy = parsed_tuple
        n_bytes = (bw * bh + 1) // 2
        if parsed_bitmap[bi : bi + n_bytes] != expected_bitmaps[idx]:
            raise RuntimeError(f"Per-pixel readback mismatch at U+{expected_cps[idx]:04X}")

    # Verify cmap lookup semantics match LVGL 9
    ul_match = re.search(
        r"static const uint16_t unicode_list_1\[\]\s*=\s*\{(.*?)\};",
        src,
        re.S,
    )
    if not ul_match:
        raise RuntimeError("Failed to parse unicode_list_1")
    offsets = [int(tok, 16) for tok in re.findall(r"0x[0-9a-fA-F]+", ul_match.group(1))]
    non_ascii = [cp for cp in expected_cps if cp >= 0x80]
    base_cp = non_ascii[0]
    reconstructed_non_ascii = [base_cp + ofs for ofs in offsets]
    if reconstructed_non_ascii != non_ascii:
        raise RuntimeError("SPARSE_TINY unicode_list_1 does not match expected code points")
    if any(a >= b for a, b in zip(offsets, offsets[1:])):
        raise RuntimeError("SPARSE_TINY unicode_list_1 is not strictly sorted")


def emit_font(
    font_path: Path,
    px_size: int,
    font_name: str,
    out_c: Path,
    out_inv: Path,
) -> None:
    font = ImageFont.truetype(str(font_path), px_size)
    # Select Regular weight (400) if variable font supports axes
    try:
        axes = font.get_variation_axes()
        if axes:
            font.set_variation_by_axes([400 if ax["name"] == b"Weight" else ax["default"] for ax in axes])
    except Exception:
        pass

    ascent, descent = font.getmetrics()
    # Keep compact line height suited for 240x320 screen (per repo CJK font guide)
    line_height = px_size + 4
    base_line = max(2, descent)

    all_cps = build_codepoints()
    ascii_cps = [cp for cp in all_cps if 0x20 <= cp <= 0x7E]
    assert ascii_cps == list(range(0x20, 0x7F)), "ASCII range must be contiguous"
    sparse_cps = [cp for cp in all_cps if cp >= 0x80]
    # Keep all sparse code points within 16-bit offset from first sparse code point
    sparse_base = sparse_cps[0]
    assert sparse_cps[-1] - sparse_base <= 0xFFFF, "Sparse span exceeds uint16 offset"

    ordered_cps = ascii_cps + sparse_cps
    bitmaps: list[bytes] = []
    dscs: list[tuple[int, int, int, int, int, int]] = []
    bitmap_index = 0
    for cp in ordered_cps:
        packed, bw, bh, ox, oy, adv_fp4 = rasterize_glyph(font, cp, px_size, ascent, descent)
        bitmaps.append(packed)
        dscs.append((bitmap_index, adv_fp4, bw, bh, ox, oy))
        bitmap_index += len(packed)

    out_c.parent.mkdir(parents=True, exist_ok=True)
    out_inv.parent.mkdir(parents=True, exist_ok=True)

    # Write inventory file (one U+XXXX per line with character comment)
    inv_lines = [f"U+{cp:04X}\n" for cp in ordered_cps]
    out_inv.write_text("".join(inv_lines), encoding="utf-8")

    # Emit LVGL 9 C source
    lines: list[str] = []
    lines.append("/* Auto-generated by tools/gen_cjk_font.py. Do not edit by hand. */\n")
    lines.append(f"/* Source face: {font_path.name}, size={px_size}px, bpp=4, glyphs={len(ordered_cps)} */\n")
    lines.append('#include "lvgl.h"\n\n')
    lines.append("#ifndef LV_ATTRIBUTE_LARGE_CONST\n#define LV_ATTRIBUTE_LARGE_CONST\n#endif\n\n")

    lines.append("static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {\n")
    all_bytes = b"".join(bitmaps)
    for i in range(0, len(all_bytes), 16):
        chunk = all_bytes[i : i + 16]
        lines.append("    " + ", ".join(f"0x{b:02x}" for b in chunk) + ",\n")
    lines.append("};\n\n")

    lines.append("static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {\n")
    lines.append("    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0},\n")
    for bi, adv, bw, bh, ox, oy in dscs:
        lines.append(
            f"    {{.bitmap_index = {bi}, .adv_w = {adv}, .box_w = {bw}, "
            f".box_h = {bh}, .ofs_x = {ox}, .ofs_y = {oy}}},\n"
        )
    lines.append("};\n\n")

    sparse_offsets = [cp - sparse_base for cp in sparse_cps]
    lines.append("static const uint16_t unicode_list_1[] = {\n")
    for i in range(0, len(sparse_offsets), 12):
        chunk = sparse_offsets[i : i + 12]
        lines.append("    " + ", ".join(f"0x{v:04x}" for v in chunk) + ",\n")
    lines.append("};\n\n")

    lines.append("static const lv_font_fmt_txt_cmap_t cmaps[] = {\n")
    lines.append(
        f"    {{\n"
        f"        .range_start = 0x{ascii_cps[0]:04x},\n"
        f"        .range_length = {len(ascii_cps)},\n"
        f"        .glyph_id_start = 1,\n"
        f"        .unicode_list = NULL,\n"
        f"        .glyph_id_ofs_list = NULL,\n"
        f"        .list_length = 0,\n"
        f"        .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY,\n"
        f"    }},\n"
    )
    lines.append(
        f"    {{\n"
        f"        .range_start = 0x{sparse_base:04x},\n"
        f"        .range_length = {sparse_cps[-1] - sparse_base + 1},\n"
        f"        .glyph_id_start = {1 + len(ascii_cps)},\n"
        f"        .unicode_list = unicode_list_1,\n"
        f"        .glyph_id_ofs_list = NULL,\n"
        f"        .list_length = {len(sparse_offsets)},\n"
        f"        .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY,\n"
        f"    }},\n"
    )
    lines.append("};\n\n")

    lines.append("static const lv_font_fmt_txt_dsc_t font_dsc = {\n")
    lines.append("    .glyph_bitmap = glyph_bitmap,\n")
    lines.append("    .glyph_dsc = glyph_dsc,\n")
    lines.append("    .cmaps = cmaps,\n")
    lines.append("    .kern_dsc = NULL,\n")
    lines.append("    .kern_scale = 0,\n")
    lines.append("    .cmap_num = 2,\n")
    lines.append("    .bpp = 4,\n")
    lines.append("    .kern_classes = 0,\n")
    lines.append("    .bitmap_format = 0,\n")
    lines.append("};\n\n")

    lines.append(f"const lv_font_t {font_name} = {{\n")
    lines.append("    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,\n")
    lines.append("    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,\n")
    lines.append("    .release_glyph = NULL,\n")
    lines.append(f"    .line_height = {line_height},\n")
    lines.append(f"    .base_line = {base_line},\n")
    lines.append("    .subpx = LV_FONT_SUBPX_NONE,\n")
    lines.append("    .underline_position = -2,\n")
    lines.append("    .underline_thickness = 1,\n")
    lines.append("    .dsc = &font_dsc,\n")
    lines.append("    .fallback = NULL,\n")
    lines.append("    .user_data = NULL,\n")
    lines.append("};\n")

    out_c.write_text("".join(lines), encoding="utf-8")

    # Mandatory self-verification
    verify_emitted_c(out_c, bitmaps, dscs, ordered_cps)
    print(
        f"Generated & verified {out_c.relative_to(ROOT)}: "
        f"{len(ordered_cps)} glyphs, bitmap={len(all_bytes)} bytes "
        f"({len(all_bytes)/1024:.1f} KiB), line_height={line_height}, base_line={base_line}"
    )


def check_inventory_file(inv_path: Path, c_path: Path) -> int:
    """Verify inventory file matches emitted C font and covers core GB2312/ASCII."""
    if not inv_path.is_file() or not c_path.is_file():
        print(f"ERROR: missing font files: {inv_path} or {c_path}", file=sys.stderr)
        return 1
    inv_cps = [
        int(line.strip()[2:], 16)
        for line in inv_path.read_text(encoding="utf-8").splitlines()
        if line.strip().startswith("U+")
    ]
    if inv_cps != sorted(set(inv_cps)):
        print("ERROR: inventory is not strictly sorted/unique", file=sys.stderr)
        return 1
    required_sample = "中文歌曲专辑测试愛夢音楽♪—–…　ABC123éö"
    inv_set = set(inv_cps)
    missing = [f"U+{ord(ch):04X}({ch})" for ch in required_sample if ord(ch) not in inv_set]
    if missing:
        print(f"ERROR: inventory missing required sample glyphs: {missing}", file=sys.stderr)
        return 1
    # Verify negative sentinel (rare CJK U+9F98) is NOT accidentally claimed
    if 0x9F98 in inv_set:
        print("ERROR: negative sentinel U+9F98 unexpectedly present", file=sys.stderr)
        return 1
    # Verify C file uses FORMAT0_TINY + SPARSE_TINY and NOT FORMAT0_FULL
    c_text = c_path.read_text(encoding="utf-8")
    if "LV_FONT_FMT_TXT_CMAP_FORMAT0_FULL" in c_text:
        print("ERROR: emitted C font must not use FORMAT0_FULL", file=sys.stderr)
        return 1
    if (
        "LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY" not in c_text
        or "LV_FONT_FMT_TXT_CMAP_SPARSE_TINY" not in c_text
    ):
        print("ERROR: emitted C font missing FORMAT0_TINY / SPARSE_TINY cmaps", file=sys.stderr)
        return 1
    print(f"Font inventory & format check: PASS ({len(inv_cps)} glyphs)")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--font", help="Path to source TTF/OTF font")
    parser.add_argument("--size", type=int, default=16)
    parser.add_argument("--name", default="vdj_font_cjk_16")
    parser.add_argument(
        "--output",
        default=str(ROOT / "assets" / "fonts" / "vdj_font_cjk_16.c"),
    )
    parser.add_argument(
        "--inventory",
        default=str(ROOT / "assets" / "fonts" / "vdj_font_cjk_16_inventory.txt"),
    )
    parser.add_argument("--check", action="store_true", help="Verify inventory & emitted C without regenerating")
    args = parser.parse_args(argv)

    out_c = Path(args.output)
    out_inv = Path(args.inventory)
    if args.check:
        return check_inventory_file(out_inv, out_c)

    font_path = find_font_path(args.font)
    emit_font(font_path, args.size, args.name, out_c, out_inv)
    return check_inventory_file(out_inv, out_c)


if __name__ == "__main__":
    sys.exit(main())
