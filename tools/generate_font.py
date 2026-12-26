#!/usr/bin/env python3
"""Generate crisp 1-bit oversized clock glyph bitmaps with fixed tabular positions
(fixed ':', fixed 'm', fixed digit slots) and symmetric top/bottom night progress bar geometry."""

import os
from PIL import Image, ImageDraw, ImageFont

SCREEN_W = 800
SCREEN_H = 480

FONT_DIGITS_PATH = "/usr/share/fonts/truetype/noto/NotoSansDisplay-SemiCondensedBold.ttf"
FONT_SUFFIX_PATH = "/usr/share/fonts/truetype/noto/NotoSansDisplay-SemiCondensedBold.ttf"

DIGIT_SIZE = 266
SUFFIX_SIZE = 104

DIGIT_GAP = 10
COLON_GAP = 16
SUFFIX_GAP = 22
AP_M_GAP = 6

# Night progress bar geometry (10:00 pm -> 8:00 am = 600 minutes)
# Gutter between clock vertical bounds and top/bottom progress bars
BAR_GUTTER = 28

THRESHOLD = 128


def render_glyph(font, text):
    """Render text to tight 1-bit bitmap and return (width, height, y_offset_from_baseline, bytes_list, img_1bit)."""
    pad_x = 60
    baseline_y = 380
    w_canv, h_canv = 500, 500
    img = Image.new("L", (w_canv, h_canv), 0)
    draw = ImageDraw.Draw(img)
    draw.text((pad_x, baseline_y), text, fill=255, font=font, anchor="ls")

    bw = img.point(lambda p: 255 if p >= THRESHOLD else 0, mode="1")
    bbox = bw.getbbox()
    if bbox is None:
        return 0, 0, 0, [], Image.new("1", (1, 1), 0)

    x0, y0, x1, y1 = bbox
    cropped = bw.crop(bbox)
    gw, gh = cropped.size
    y_rel = y0 - baseline_y

    row_bytes = (gw + 7) // 8
    data = []
    pixels = cropped.load()
    for y in range(gh):
        for bx in range(row_bytes):
            byte = 0
            for bit in range(8):
                x = bx * 8 + bit
                if x < gw and pixels[x, y]:
                    byte |= (0x80 >> bit)
            data.append(byte)

    return gw, gh, y_rel, data, cropped


def compute_layout(glyphs):
    """Compute fixed horizontal slots and symmetric vertical layout."""
    # Vertical bounds of the whole clock (top of tallest digit to bottom of 'p' descender)
    top_rel = min(glyphs[str(d)]["y_rel"] for d in range(10))
    bot_rel = max(
        max(glyphs[str(d)]["y_rel"] + glyphs[str(d)]["h"] for d in range(10)),
        glyphs["p"]["y_rel"] + glyphs["p"]["h"],
    )
    clock_h = bot_rel - top_rel

    # Center [top_rel .. bot_rel] vertically so top and bottom margins are equal
    margin_v = (SCREEN_H - clock_h) // 2
    baseline_y = margin_v - top_rel

    # Progress bars fill top & bottom margins minus a crisp gutter
    bar_h = margin_v - BAR_GUTTER
    bar_bottom_y = SCREEN_H - bar_h

    # Center colon vertically against the digit cap height (0..9)
    digit_top_y = baseline_y + top_rel
    digit_bot_y = baseline_y + max(glyphs[str(d)]["y_rel"] + glyphs[str(d)]["h"] for d in range(10))
    colon_y = int(round((digit_top_y + digit_bot_y) / 2.0 - glyphs[":"]["h"] / 2.0))

    # Fixed horizontal tabular slots:
    # [H1 ('1' only)] [DIGIT_GAP] [H2 (cell)] [COLON_GAP] [:] [COLON_GAP] [M1 (cell)] [DIGIT_GAP] [M2 (cell)] [SUFFIX_GAP] [a/p (cell)] [AP_M_GAP] [m]
    h1_w = glyphs["1"]["w"]
    digit_cell_w = max(glyphs[str(d)]["w"] for d in range(10))
    colon_w = glyphs[":"]["w"]
    ap_cell_w = max(glyphs["a"]["w"], glyphs["p"]["w"])
    m_w = glyphs["m"]["w"]

    total_w = (
        h1_w + DIGIT_GAP
        + digit_cell_w + COLON_GAP
        + colon_w + COLON_GAP
        + digit_cell_w + DIGIT_GAP
        + digit_cell_w + SUFFIX_GAP
        + ap_cell_w + AP_M_GAP
        + m_w
    )
    start_x = (SCREEN_W - total_w) // 2

    x = start_x
    x_h1 = x
    x += h1_w + DIGIT_GAP
    x_h2_box = x
    x += digit_cell_w + COLON_GAP
    x_colon = x
    x += colon_w + COLON_GAP
    x_m1_box = x
    x += digit_cell_w + DIGIT_GAP
    x_m2_box = x
    x += digit_cell_w + SUFFIX_GAP
    x_ap_right = x + ap_cell_w
    x += ap_cell_w + AP_M_GAP
    x_m = x

    return {
        "baseline_y": baseline_y,
        "colon_y": colon_y,
        "bar_h": bar_h,
        "bar_bottom_y": bar_bottom_y,
        "margin_v": margin_v,
        "digit_cell_w": digit_cell_w,
        "total_w": total_w,
        "start_x": start_x,
        "x_h1": x_h1,
        "x_h2_box": x_h2_box,
        "x_colon": x_colon,
        "x_m1_box": x_m1_box,
        "x_m2_box": x_m2_box,
        "x_ap_right": x_ap_right,
        "x_m": x_m,
    }


def night_progress_px(hour24, minute):
    """Linear progress 10:00 pm (0px) -> 8:00 am (800px), 0px during daytime (8:00 am - 9:59 pm)."""
    if hour24 >= 22:
        elapsed = (hour24 - 22) * 60 + minute
    elif hour24 < 8:
        elapsed = (hour24 + 2) * 60 + minute
    else:
        return 0
    return int((elapsed * SCREEN_W + 300) // 600)


def preview(glyphs, layout, hour24, minute, out_path):
    is_pm = hour24 >= 12
    hour12 = hour24 % 12
    if hour12 == 0:
        hour12 = 12

    img = Image.new("RGB", (SCREEN_W, SCREEN_H), (0, 0, 0))
    draw = ImageDraw.Draw(img)

    # Progress bars
    bar_w = night_progress_px(hour24, minute)
    if bar_w > 0:
        draw.rectangle([0, 0, bar_w - 1, layout["bar_h"] - 1], fill=(255, 255, 255))
        draw.rectangle([0, layout["bar_bottom_y"], bar_w - 1, SCREEN_H - 1], fill=(255, 255, 255))

    def paste_glyph(key, x, y):
        g = glyphs[key]
        white = Image.new("RGB", (g["w"], g["h"]), (255, 255, 255))
        img.paste(white, (x, y), g["img"])

    def paste_digit_in_box(d_char, box_x):
        g = glyphs[d_char]
        dx = box_x + (layout["digit_cell_w"] - g["w"]) // 2
        dy = layout["baseline_y"] + g["y_rel"]
        paste_glyph(d_char, dx, dy)

    if hour12 >= 10:
        g1 = glyphs["1"]
        paste_glyph("1", layout["x_h1"], layout["baseline_y"] + g1["y_rel"])

    paste_digit_in_box(str(hour12 % 10), layout["x_h2_box"])
    paste_glyph(":", layout["x_colon"], layout["colon_y"])
    paste_digit_in_box(str(minute // 10), layout["x_m1_box"])
    paste_digit_in_box(str(minute % 10), layout["x_m2_box"])

    ap_key = "p" if is_pm else "a"
    gap = glyphs[ap_key]
    paste_glyph(ap_key, layout["x_ap_right"] - gap["w"], layout["baseline_y"] + gap["y_rel"])

    gm = glyphs["m"]
    paste_glyph("m", layout["x_m"], layout["baseline_y"] + gm["y_rel"])

    img.save(out_path)
    label = f"{hour12}:{minute:02d} {'pm' if is_pm else 'am'}"
    print(f"Preview '{label}': bar_w={bar_w}/{SCREEN_W}px -> {out_path}")


def write_header(glyphs, layout, header_path):
    os.makedirs(os.path.dirname(header_path), exist_ok=True)
    order = [str(d) for d in range(10)] + [":", "a", "p", "m"]
    cname_map = {str(d): f"glyph_{d}" for d in range(10)}
    cname_map[":"] = "glyph_colon"
    cname_map["a"] = "glyph_a"
    cname_map["p"] = "glyph_p"
    cname_map["m"] = "glyph_m"

    total_bytes = sum(len(glyphs[k]["data"]) for k in order)

    lines = [
        "#pragma once",
        "#include <Arduino.h>",
        "",
        f"// Auto-generated 1-bit fixed-slot clock glyphs ({total_bytes} bytes total)",
        f"static constexpr int CLOCK_SCREEN_W = {SCREEN_W};",
        f"static constexpr int CLOCK_SCREEN_H = {SCREEN_H};",
        f"static constexpr int CLOCK_BASELINE_Y = {layout['baseline_y']};",
        f"static constexpr int CLOCK_COLON_Y = {layout['colon_y']};",
        f"static constexpr int CLOCK_DIGIT_CELL_W = {layout['digit_cell_w']};",
        f"static constexpr int CLOCK_X_H1 = {layout['x_h1']};",
        f"static constexpr int CLOCK_X_H2_BOX = {layout['x_h2_box']};",
        f"static constexpr int CLOCK_X_COLON = {layout['x_colon']};",
        f"static constexpr int CLOCK_X_M1_BOX = {layout['x_m1_box']};",
        f"static constexpr int CLOCK_X_M2_BOX = {layout['x_m2_box']};",
        f"static constexpr int CLOCK_X_AP_RIGHT = {layout['x_ap_right']};",
        f"static constexpr int CLOCK_X_M = {layout['x_m']};",
        f"static constexpr int CLOCK_BAR_H = {layout['bar_h']};",
        f"static constexpr int CLOCK_BAR_BOTTOM_Y = {layout['bar_bottom_y']};",
        "",
        "struct ClockGlyph {",
        "  uint16_t width;",
        "  uint16_t height;",
        "  int16_t yRel;",
        "  const uint8_t* bitmap;",
        "};",
        "",
    ]

    for k in order:
        g = glyphs[k]
        cname = cname_map[k]
        lines.append(f"static const uint8_t {cname}_bits[] PROGMEM = {{")
        data = g["data"]
        for i in range(0, len(data), 16):
            chunk = ", ".join(f"0x{b:02X}" for b in data[i:i+16])
            lines.append(f"  {chunk},")
        lines.append("};")
        lines.append("")

    lines.append("static const ClockGlyph CLOCK_DIGITS[10] = {")
    for d in range(10):
        g = glyphs[str(d)]
        lines.append(f"  {{ {g['w']}, {g['h']}, {g['y_rel']}, glyph_{d}_bits }},")
    lines.append("};")
    lines.append("")

    for k, sym in [(":", "CLOCK_COLON"), ("a", "CLOCK_A"), ("p", "CLOCK_P"), ("m", "CLOCK_M")]:
        g = glyphs[k]
        cname = cname_map[k]
        lines.append(f"static const ClockGlyph {sym} = {{ {g['w']}, {g['h']}, {g['y_rel']}, {cname}_bits }};")

    lines.append("")

    with open(header_path, "w") as f:
        f.write("\n".join(lines))
    print(f"Wrote {header_path} ({total_bytes} bytes of glyph bitmaps)")


def main():
    font_digits = ImageFont.truetype(FONT_DIGITS_PATH, DIGIT_SIZE)
    font_suffix = ImageFont.truetype(FONT_SUFFIX_PATH, SUFFIX_SIZE)

    glyphs = {}
    for ch in [str(d) for d in range(10)] + [":"]:
        w, h, y_rel, data, img = render_glyph(font_digits, ch)
        glyphs[ch] = {"w": w, "h": h, "y_rel": y_rel, "data": data, "img": img}
        print(f"Glyph '{ch}': {w}x{h}, y_rel={y_rel}, bytes={len(data)}")

    for ch in ["a", "p", "m"]:
        w, h, y_rel, data, img = render_glyph(font_suffix, ch)
        glyphs[ch] = {"w": w, "h": h, "y_rel": y_rel, "data": data, "img": img}
        print(f"Glyph '{ch}': {w}x{h}, y_rel={y_rel}, bytes={len(data)}")

    layout = compute_layout(glyphs)
    print(f"Layout: total_w={layout['total_w']}/{SCREEN_W}, start_x={layout['start_x']}, "
          f"margin_v={layout['margin_v']}, bar_h={layout['bar_h']}, gutter={BAR_GUTTER}")
    assert layout["start_x"] >= 10, f"Too wide! total_w={layout['total_w']}"

    scratch = "/home/mike/.gemini/antigravity/brain/0226c8f5-2138-4f32-9b45-e1f58bb9dac2/scratch"
    preview(glyphs, layout, 20, 57, f"{scratch}/preview_v2_857pm.png")
    preview(glyphs, layout, 22, 57, f"{scratch}/preview_v2_1057pm.png")
    preview(glyphs, layout, 3, 0, f"{scratch}/preview_v2_300am.png")
    preview(glyphs, layout, 7, 30, f"{scratch}/preview_v2_730am.png")
    preview(glyphs, layout, 12, 44, f"{scratch}/preview_v2_1244pm.png")

    write_header(glyphs, layout, "/home/mike/eink/clock_firmware/clock_font.h")


if __name__ == "__main__":
    main()
