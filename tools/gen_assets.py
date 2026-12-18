# -*- coding: utf-8 -*-
"""Generate on-target UI assets (run on the PC, output is pure ASCII C):

  1. APP/ui_strings.h      UTF-8 byte-escaped UI strings for LVGL labels
  2. APP/ui_font_cn.c/.h   LVGL callback fonts (16 px / 24 px) with the exact
                           CJK glyph subset used by the LCD UI
  3. HARDWARE/OLED/oled_cn.c/.h  24 px page-column glyph bitmaps for the OLED
                           door-state text ("已关门" / "已开门")

The C files are ASCII only so they stay valid in the GBK Keil project.
Usage:  python tools/gen_assets.py
"""
import os
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONT_PATH = r"C:\Windows\Fonts\simhei.ttf"

STRINGS = {
    "UI_STR_TITLE":        "智能门锁",
    "UI_STR_LOCKED":       "已关门",
    "UI_STR_OPEN":         "已开门",
    "UI_STR_ENV_TITLE":    "室内环境",
    "UI_STR_TEMP":         "温度",
    "UI_STR_HUM":          "湿度",
    "UI_STR_BTN_OPEN":     "一键开门",
    "UI_STR_BTN_CLOSE":    "立即关门",
    "UI_STR_LAST_PREFIX":  "上次开锁 ",
    "UI_STR_LAST_NONE":    "尚未开锁",
    "UI_STR_SRC_KEYPAD":   "密码",
    "UI_STR_SRC_RFID":     "刷卡",
    "UI_STR_SRC_FP":       "指纹",
    "UI_STR_SRC_LCD":      "屏幕",
    "UI_STR_SRC_TERMINAL": "终端",
    "UI_STR_ERR_RECOG":    "识别错误",
    "UI_STR_WELCOME":      "欢迎回家",
}

# 24 px glyph subset for the OLED big text area: door states + error alert
OLED_CHARS = "已关门开识别错误"

# ---------------------------------------------------------------------------
# USART1 terminal texts, emitted as GBK byte escapes in an ASCII-only header.
# Characters: ASCII printable + \r \n \t, everything else is encoded to GBK.
# Format specifiers (%s/%u/%d/%02u/%02X) are kept for printf.
# ---------------------------------------------------------------------------
GBK_STRINGS = {
    # ---- boot log (USER/main.c, LVGL/lv_port_indev.c) ----
    "TXT_BOOT_TITLE":    "智能门锁 · 家庭终端  固件版本 %s 启动中...",
    "TXT_BOOT_TOUCH":    "触摸屏输入设备已注册",
    "TXT_BOOT_LVGL":     "图形界面库 LVGL 8.3.11 已就绪（屏幕 320x240，RGB565）",
    "TXT_BOOT_EE_OK":    "存储芯片 AT24C02 正常，已保存卡片 %u 张",
    "TXT_BOOT_EE_BAD":   "未检测到存储芯片 AT24C02，使用默认设置（重启后不保存），卡片 %u 张",
    "TXT_BOOT_RFID_OK":  "刷卡模块 MFRC522 自检通过（版本 0x%02X）",
    "TXT_BOOT_RFID_BAD": "刷卡模块 MFRC522 自检异常（版本 0x%02X），请检查模块接线",
    "TXT_BOOT_FP_OK":    "指纹模块 ZW101 握手成功，指纹开锁可用",
    "TXT_BOOT_FP_BAD":   "指纹模块 ZW101 握手失败，指纹开锁暂不可用（请检查 PA2/PA3 接线）",
    "TXT_BOOT_OLED":     "OLED 门状态屏已就绪",
    "TXT_BOOT_UI":       "液晶主界面（方案 C 家庭中控分栏）创建完成",

    # ---- source names (APP/app_events.c) ----
    "TXT_SRC_KEYPAD":    "键盘密码",
    "TXT_SRC_RFID":      "刷卡",
    "TXT_SRC_FP":        "指纹",
    "TXT_SRC_LCD":       "屏幕按钮",
    "TXT_SRC_TERMINAL":  "串口终端",
    "TXT_SRC_AUTO":      "自动回锁",
    "TXT_SRC_NONE":      "无",

    # ---- door state machine (APP/door_fsm.c) ----
    "TXT_DOOR_OPEN":     "[门锁] 已开门，来源：%s，保持 %u 秒后自动回锁",
    "TXT_DOOR_CLOSE":    "[门锁] 已关门，来源：%s（本次共保持 %u.%u 秒）",

    # ---- authentication hub (APP/app_auth.c) ----
    "TXT_AUTH_PWD_OK":             "[键盘] 密码正确，正在开门",
    "TXT_AUTH_PWD_WRONG":          "[键盘] 密码错误（已错 %u 次，共允许 %u 次）",
    "TXT_AUTH_PWD_LOCK":           "[键盘] 连续输错 %u 次，键盘已锁定 %u 秒",
    "TXT_CARD_LEARN_START":        "[刷卡] 学卡模式：请在 15 秒内刷一次 S50 卡（输入 16 可取消）",
    "TXT_CARD_LEARN_DUP":          "[刷卡] 这张卡已在白名单中，未重复添加",
    "TXT_CARD_LEARN_ADDED":        "[刷卡] 录入成功：第 %u 张卡，卡号 %02X %02X %02X %02X（共 %u 张）",
    "TXT_CARD_LEARN_FULL":         "[刷卡] 白名单已满，最多只能保存 %u 张卡",
    "TXT_CARD_LEARN_TIMEOUT":      "[刷卡] 15 秒内没有刷卡，已退出学卡模式",
    "TXT_CARD_LEARN_CANCEL":       "[刷卡] 已取消学卡模式",
    "TXT_CARD_LEARN_ALREADY":      "[刷卡] 已处于学卡模式，请直接刷卡（输入 16 可取消）",
    "TXT_CARD_OK":                 "[刷卡] 卡片验证通过（卡号 %02X %02X %02X %02X），正在开门",
    "TXT_CARD_DENY":               "[刷卡] 未授权卡（卡号 %02X %02X %02X %02X），请先在终端菜单中录入",
    "TXT_FP_NOT_READY":            "[指纹] 模块未就绪，请检查 PA2/PA3 接线后重启",
    "TXT_FP_ENROLL_START":         "[指纹] 开始录入指纹，共需按 5 次手指（输入 16 可取消）",
    "TXT_FP_ENROLL_STAGE":         "[指纹] 请将第 %u 次手指（共 5 次）平稳按在传感器上...",
    "TXT_FP_ENROLL_MERGE":         "[指纹] 正在合成模板，请稍候...",
    "TXT_FP_ENROLL_OK":            "[指纹] 录入成功，已保存为第 %u 号模板",
    "TXT_FP_ENROLL_FAIL":          "[指纹] 录入失败（错误码 %d），请重新录入",
    "TXT_FP_ENROLL_ABORT":         "[指纹] 录入已中止",
    "TXT_FP_OK":                   "[指纹] 指纹验证通过（模板 %u，匹配分 %u），正在开门",
    "TXT_FP_FAIL":                 "[指纹] 指纹不匹配，验证未通过",
    "TXT_FP_TIMEOUT":              "[指纹] 识别超时，已自动重试",
    "TXT_FP_ERROR":                "[指纹] 识别出错（通信或数据异常），已自动重试",
    "TXT_FP_ENROLL_CANCEL":        "[指纹] 已取消指纹录入",

    # ---- environment (APP/app_env.c) ----
    "TXT_ENV_OK":        "[环境] 温湿度传感器 DHT11 已就绪：温度 %d.%d 摄氏度，湿度 %d.%d%%",
    "TXT_ENV_FAIL":      "[环境] 温湿度传感器 DHT11 读取失败（错误码 %d），温湿度暂时显示 --",

    # ---- serial terminal (APP/app_terminal.c) ----
    "TXT_TERM_BANNER":   "============================================================\r\n 智能门锁 · 家庭终端   串口调试终端（固件版本 %s）\r\n============================================================",
    "TXT_TERM_MENU": (
        "------------------------------------------------------------\r\n"
        "  智能门锁 · 家庭终端   功能菜单\r\n"
        "------------------------------------------------------------\r\n"
        "   1. 查看门锁状态\r\n"
        "   2. 开门\r\n"
        "   3. 关门\r\n"
        "   4. 查看卡片白名单\r\n"
        "   5. 录入新卡（刷 S50 卡）\r\n"
        "   6. 删除白名单卡片\r\n"
        "   7. 清空全部卡片\r\n"
        "   8. 录入指纹（按 5 次手指）\r\n"
        "   9. 查询指纹模板数量\r\n"
        "  10. 清空全部指纹\r\n"
        "  11. 修改开门密码\r\n"
        "  12. 查看当前时间\r\n"
        "  13. 设置时间\r\n"
        "  14. 查看室内温湿度\r\n"
        "  15. 查看固件版本\r\n"
        "  16. 取消学卡 / 取消指纹录入\r\n"
        "  17. 重启设备\r\n"
        "   0. 重新显示本菜单\r\n"
        "------------------------------------------------------------\r\n"
        "  输入菜单编号后按回车执行\r\n"
    ),
    "TXT_TERM_PROMPT":   "门锁终端> ",
    "TXT_INV_INPUT":     "[提示] 无效输入：请输入菜单编号 0 到 17（输入 0 显示菜单）",
    "TXT_ST_OPEN":       "[门锁] 已开门（来源：%s，还有 %u.%u 秒自动回锁，已运行 %u 秒）",
    "TXT_ST_LOCKED":     "[门锁] 已关门（上次开锁来源：%s，已运行 %u 秒）",
    "TXT_ST_INFO":       "[状态] 白名单 %u/%u 张；指纹录入：%s；存储芯片：%s",
    "TXT_ST_FP_ENROLL":  "进行中",
    "TXT_ST_IDLE":       "空闲",
    "TXT_ST_EE_OK":      "正常",
    "TXT_ST_EE_BAD":     "未检测到",
    "TXT_ST_TEMP":       "[环境] 温度 %d.%d 摄氏度",
    "TXT_ST_TEMP_NA":    "[环境] 温度 --（传感器无效）",
    "TXT_ST_HUM":        "[环境] 湿度 %d.%d%%",
    "TXT_ST_HUM_NA":     "[环境] 湿度 --（传感器无效）",
    "TXT_ST_TIME":       "[时间] %02u:%02u:%02u",
    "TXT_CMD_OPEN_REQ":  "[操作] 已发送开门指令",
    "TXT_CMD_CLOSE_REQ": "[操作] 已发送关门指令",
    "TXT_CARD_LIST_HEAD": "卡片白名单共 %u 张：",
    "TXT_CARD_LIST_ITEM": "  第 %u 张：%02X %02X %02X %02X\r\n",
    "TXT_CARD_EMPTY":    "[卡片] 白名单为空，可通过菜单 5 录入新卡",
    "TXT_CARD_DEL_PROMPT": "请输入要删除的卡片序号（1-%u，输入 0 取消）：",
    "TXT_CARD_DEL_CANCEL": "[卡片] 已取消删除",
    "TXT_CARD_DEL_OK":   "[卡片] 已删除第 %d 张卡片，白名单剩余 %u 张",
    "TXT_CARD_DEL_BAD":  "[卡片] 删除失败：序号无效或列表为空",
    "TXT_CARD_CLEAR_OK": "[卡片] 已清空白名单",
    "TXT_FP_COUNT":      "[指纹] 模块内已保存模板 %u 个",
    "TXT_FP_COUNT_FAIL": "[指纹] 读取模板数量失败（错误码 %d）",
    "TXT_FP_ENROLL_BUSY": "[指纹] 正在录入指纹中，请先完成或输入 16 取消",
    "TXT_FP_HELPER_BUSY": "[指纹] 正在录入指纹，请先输入 16 取消后再执行该操作",
    "TXT_FP_DEL_CONFIRM": "[指纹] 该操作将清空模块内全部模板；再输入一次 10 确认，输入其他内容取消",
    "TXT_FP_DEL_OK":     "[指纹] 已清空全部指纹模板",
    "TXT_FP_DEL_FAIL":   "[指纹] 清空指纹失败（错误码 %d）",
    "TXT_FP_DEL_CANCEL": "[指纹] 已取消清空指纹",
    "TXT_PWD_PROMPT":    "请输入新的 6 位数字开门密码（输入 0 取消）：",
    "TXT_PWD_OK":        "[密码] 开门密码修改成功",
    "TXT_PWD_BAD":       "[密码] 修改失败：密码必须是 6 位数字",
    "TXT_PWD_CANCEL":    "[密码] 已取消修改",
    "TXT_TIME_PROMPT":   "请输入时间，格式为 时:分:秒（例如 09:30:00，输入 0 取消）：",
    "TXT_TIME_SET_OK":   "[时间] 时间已设置为 %02u:%02u:%02u",
    "TXT_TIME_SET_BAD":  "[时间] 设置失败：格式或数值不正确（小时 0-23，分秒 0-59）",
    "TXT_TIME_CANCEL":   "[时间] 已取消设置",
    "TXT_TIME_NOW":      "[时间] 当前时间 %02u:%02u:%02u（内部低速时钟，断电后需重新校准）",
    "TXT_TIME_FAIL":     "[时间] 读取失败",
    "TXT_VER":           "[版本] 智能门锁 · 家庭终端，固件版本 %s，液晶界面方案 C",
    "TXT_RESET":         "[操作] 设备即将重启...",
    "TXT_CANCEL_NONE":   "[操作] 当前没有正在进行的录入或学卡",
}


def c_utf8_literal(s):
    out = []
    for b in s.encode("utf-8"):
        if b == 0x5C:
            out.append("\\\\")
        elif b == 0x22:
            out.append('\\"')
        elif 0x20 <= b < 0x7F:
            out.append(chr(b))
        else:
            out.append("\\x%02X" % b)
    return '"' + "".join(out) + '"'


def render_glyph(ch, size):
    """Return list of rows (size strings of '0'/'1'), MSB = left pixel."""
    font = ImageFont.truetype(FONT_PATH, size)
    big = size * 3
    img = Image.new("L", (big, big), 0)
    d = ImageDraw.Draw(img)
    d.text((size, size), ch, font=font, fill=255)
    bbox = img.getbbox()
    if bbox is None:
        raise RuntimeError("empty glyph for %r" % ch)
    glyph = img.crop(bbox)
    w, h = glyph.size
    if w > size or h > size:
        raise RuntimeError("glyph %r too large: %dx%d at %d px" % (ch, w, h, size))
    cell = Image.new("L", (size, size), 0)
    # center horizontally, align bottom with 1 px descent margin
    ox = (size - w) // 2
    oy = size - h - max(0, (size - h) // 4)
    cell.paste(glyph, (ox, oy))
    px = cell.load()
    rows = []
    for y in range(size):
        rows.append("".join("1" if px[x, y] >= 96 else "0" for x in range(size)))
    return rows


def rows_to_lvgl_bytes(rows, size):
    """LVGL 1bpp glyph bitmap: rows packed continuously, MSB = left."""
    data = []
    for r in rows:
        bits = r + "0" * ((8 - len(r) % 8) % 8)
        for i in range(0, len(bits), 8):
            data.append(int(bits[i:i + 8], 2))
    return data


def rows_to_oled_page_bytes(rows, size):
    """SSD1306 page-column format: for each page p (8 rows) and each column x:
    bit b = pixel(row=p*8+b, col=x), LSB = top."""
    data = []
    for p in range(size // 8):
        for x in range(size):
            v = 0
            for b in range(8):
                if rows[p * 8 + b][x] == "1":
                    v |= (1 << b)
            data.append(v)
    return data


def fmt_bytes(data, per_line=16):
    lines = []
    for i in range(0, len(data), per_line):
        lines.append("    " + ", ".join("0x%02X" % b for b in data[i:i + per_line]) + ",")
    return "\n".join(lines)


def gen_strings():
    chars = []
    for s in STRINGS.values():
        for ch in s:
            if ord(ch) > 0x7F and ch not in chars:
                chars.append(ch)
    path = os.path.join(ROOT, "APP", "ui_strings.h")
    with open(path, "w", encoding="ascii", newline="\n") as f:
        f.write("/* Auto-generated by tools/gen_assets.py - UTF-8 escaped UI text. */\n")
        f.write("#ifndef __UI_STRINGS_H\n#define __UI_STRINGS_H\n\n")
        for k, v in STRINGS.items():
            f.write("#define %-22s %s\n" % (k, c_utf8_literal(v)))
        f.write("\n#endif\n")
    return chars


def gen_lvgl_font(size, glyph_chars, chars):
    tag = "cn%d" % size
    lines = []
    lines.append("/* Auto-generated by tools/gen_assets.py - LVGL 1bpp CJK font, %d px. */" % size)
    lines.append('#include "ui_font_cn.h"')
    lines.append('#include "lvgl.h"')
    lines.append("")
    pool = []
    table = []
    for ch in glyph_chars:
        rows = render_glyph(ch, size)
        off = len(pool)
        pool.extend(rows_to_lvgl_bytes(rows, size))
        table.append((ord(ch), ch, off))
        assert off <= 0xFFFF
    lines.append("static const uint8_t %s_bitmap[] = {" % tag)
    lines.append(fmt_bytes(pool))
    lines.append("};")
    lines.append("")
    lines.append("static const cn_glyph_t %s_table[] = {" % tag)
    for u, ch, off in table:
        lines.append("    {0x%04X, %d},   /* %s */" % (u, off, ch.encode("unicode_escape").decode("ascii")))
    lines.append("};")
    lines.append("#define %s_GLYPH_NUM  ((uint16_t)(sizeof(%s_table) / sizeof(%s_table[0])))" % (tag.upper(), tag, tag))
    lines.append("")
    lines.append("static bool %s_get_glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *dsc," % tag)
    lines.append("                              uint32_t letter, uint32_t letter_next)")
    lines.append("{")
    lines.append("    uint32_t i;")
    lines.append("    (void)letter_next;")
    lines.append("    for(i = 0; i < %s_GLYPH_NUM; i++) {" % tag.upper())
    lines.append("        if(%s_table[i].unicode == letter) {" % tag)
    lines.append("            dsc->resolved_font  = font;")
    lines.append("            dsc->adv_w         = %du;   /* pixels (lv_font_fmt_txt shifts its own 1/16 px value) */" % size)
    lines.append("            dsc->box_w         = %du;" % size)
    lines.append("            dsc->box_h         = %du;" % size)
    lines.append("            dsc->ofs_x         = 0;")
    lines.append("            dsc->ofs_y         = 0;")
    lines.append("            dsc->bpp           = 1;")
    lines.append("            dsc->is_placeholder = 0;")
    lines.append("            return true;")
    lines.append("        }")
    lines.append("    }")
    lines.append("    return false;")
    lines.append("}")
    lines.append("")
    lines.append("static const uint8_t * %s_get_glyph_bitmap(const lv_font_t *font, uint32_t letter)" % tag)
    lines.append("{")
    lines.append("    uint32_t i;")
    lines.append("    (void)font;")
    lines.append("    for(i = 0; i < %s_GLYPH_NUM; i++) {" % tag.upper())
    lines.append("        if(%s_table[i].unicode == letter) {" % tag)
    lines.append("            return &%s_bitmap[%s_table[i].offset];" % (tag, tag))
    lines.append("        }")
    lines.append("    }")
    lines.append("    return NULL;")
    lines.append("}")
    lines.append("")
    return lines


def gen_lvgl_font_file(chars):
    out = []
    out.append("/* Auto-generated by tools/gen_assets.py - do not edit by hand. */")
    out.append('#include "ui_font_cn.h"')
    out.append('#include "lvgl.h"')
    out.append("")
    out.append("typedef struct {")
    out.append("    uint16_t unicode;")
    out.append("    uint16_t offset;")
    out.append("} cn_glyph_t;")
    out.append("")
    for size in (16, 24):
        out.extend(gen_lvgl_font(size, chars, chars))
    out.append("const lv_font_t ui_font_cn_16 = {")
    out.append("    .get_glyph_dsc    = cn16_get_glyph_dsc,")
    out.append("    .get_glyph_bitmap = cn16_get_glyph_bitmap,")
    out.append("    .line_height      = 19,")
    out.append("    .base_line        = 3,")
    out.append("    .subpx            = LV_FONT_SUBPX_NONE,")
    out.append("    .underline_position  = -1,")
    out.append("    .underline_thickness = 1,")
    out.append("    .dsc              = NULL,")
    out.append("    .fallback         = &lv_font_montserrat_14,")
    out.append("#if LV_USE_USER_DATA")
    out.append("    .user_data        = NULL,")
    out.append("#endif")
    out.append("};")
    out.append("")
    out.append("const lv_font_t ui_font_cn_24 = {")
    out.append("    .get_glyph_dsc    = cn24_get_glyph_dsc,")
    out.append("    .get_glyph_bitmap = cn24_get_glyph_bitmap,")
    out.append("    .line_height      = 28,")
    out.append("    .base_line        = 4,")
    out.append("    .subpx            = LV_FONT_SUBPX_NONE,")
    out.append("    .underline_position  = -2,")
    out.append("    .underline_thickness = 1,")
    out.append("    .dsc              = NULL,")
    out.append("    .fallback         = &lv_font_montserrat_14,")
    out.append("#if LV_USE_USER_DATA")
    out.append("    .user_data        = NULL,")
    out.append("#endif")
    out.append("};")
    out.append("")
    path = os.path.join(ROOT, "APP", "ui_font_cn.c")
    with open(path, "w", encoding="ascii", newline="\n") as f:
        f.write("\n".join(out))
    hpath = os.path.join(ROOT, "APP", "ui_font_cn.h")
    with open(hpath, "w", encoding="ascii", newline="\n") as f:
        f.write("/* Auto-generated by tools/gen_assets.py - do not edit by hand. */\n")
        f.write("#ifndef __UI_FONT_CN_H\n#define __UI_FONT_CN_H\n\n")
        f.write('#include "lvgl.h"\n\n')
        f.write("extern const lv_font_t ui_font_cn_16;   /* 16 px CJK subset, fallback montserrat_14 */\n")
        f.write("extern const lv_font_t ui_font_cn_24;   /* 24 px CJK subset, fallback montserrat_14 */\n\n")
        f.write("#endif\n")


def gen_oled_font():
    size = 24
    pool = []
    table = []
    for ch in OLED_CHARS:
        rows = render_glyph(ch, size)
        off = len(pool)
        pool.extend(rows_to_oled_page_bytes(rows, size))
        table.append((ord(ch), off))
        assert len(pool) - off == 72
    c = []
    c.append("/* Auto-generated by tools/gen_assets.py - SSD1306 page-column glyphs, 24 px. */")
    c.append('#include "oled_cn.h"')
    c.append("")
    c.append("static const uint8_t oled_cn24_pool[] = {")
    c.append(fmt_bytes(pool))
    c.append("};")
    c.append("")
    c.append("typedef struct { uint16_t unicode; uint16_t offset; } oled_cn_item_t;")
    c.append("static const oled_cn_item_t oled_cn24_table[] = {")
    for u, off in table:
        c.append("    {0x%04X, %d}," % (u, off))
    c.append("};")
    c.append("")
    c.append("const uint8_t *oled_cn_bitmap24(uint16_t unicode)")
    c.append("{")
    c.append("    uint16_t i;")
    c.append("    for(i = 0; i < (uint16_t)(sizeof(oled_cn24_table) / sizeof(oled_cn24_table[0])); i++) {")
    c.append("        if(oled_cn24_table[i].unicode == unicode) {")
    c.append("            return &oled_cn24_pool[oled_cn24_table[i].offset];")
    c.append("        }")
    c.append("    }")
    c.append("    return 0;")
    c.append("}")
    c.append("")
    path = os.path.join(ROOT, "HARDWARE", "OLED", "oled_cn.c")
    with open(path, "w", encoding="ascii", newline="\n") as f:
        f.write("\n".join(c))
    hpath = os.path.join(ROOT, "HARDWARE", "OLED", "oled_cn.h")
    with open(hpath, "w", encoding="ascii", newline="\n") as f:
        f.write("/* Auto-generated by tools/gen_assets.py - do not edit by hand. */\n")
        f.write("#ifndef __OLED_CN_H\n#define __OLED_CN_H\n\n")
        f.write("#include \"stm32f4xx.h\"\n\n")
        f.write("/* 24x24 glyph as 3 pages x 24 columns, one byte per column, LSB = top.\n")
        f.write(" * Returns NULL when the glyph is not in the subset. */\n")
        f.write("const uint8_t *oled_cn_bitmap24(uint16_t unicode);\n\n")
        f.write("#endif\n")


def gen_preview(chars):
    """Small PNG contact sheet for a quick visual check of the glyphs."""
    try:
        sheet = Image.new("RGB", (24 * len(chars), 64), (250, 250, 248))
        d = ImageDraw.Draw(sheet)
        for i, ch in enumerate(chars):
            for row, size in enumerate((16, 24)):
                rows = render_glyph(ch, size)
                ox = i * 24 + (24 - size) // 2
                oy = 4 + row * 30
                for y, r in enumerate(rows):
                    for x, b in enumerate(r):
                        if b == "1":
                            sheet.putpixel((ox + x, oy + y), (30, 60, 55))
        sheet.save(os.path.join(ROOT, "tools", "glyph_preview.png"))
    except Exception as e:
        print("preview skipped:", e)


def c_gbk_literal(s):
    """ASCII-only C literal holding GBK bytes. Adjacent literal pieces are
    used whenever a \\xHH escape is followed by an ASCII hex digit (a C hex
    escape would otherwise swallow the digit). \\r \\n \\t are kept as escapes."""
    pieces = []
    cur = []
    prev_hex = False
    hexdigits = "0123456789abcdefABCDEF"

    for ch in s:
        if ch == "\r":
            cur.append("\\r")
            prev_hex = False
            continue
        if ch == "\n":
            cur.append("\\n")
            prev_hex = False
            continue
        if ch == "\t":
            cur.append("\\t")
            prev_hex = False
            continue
        b = ch.encode("gbk")
        if len(b) == 1 and 0x20 <= b[0] < 0x7F:
            c = chr(b[0])
            if prev_hex and c in hexdigits:
                pieces.append('"' + "".join(cur) + '"')
                cur = []
            if c == '"':
                cur.append('\\"')
            elif c == "\\":
                cur.append("\\\\")
            else:
                cur.append(c)
            prev_hex = False
        else:
            for byte in b:
                cur.append("\\x%02X" % byte)
            prev_hex = True
    pieces.append('"' + "".join(cur) + '"')
    return " ".join(pieces)


def gen_gbk_strings():
    path = os.path.join(ROOT, "APP", "app_strings_gbk.h")
    with open(path, "w", encoding="ascii", newline="\n") as f:
        f.write("/* Auto-generated by tools/gen_assets.py - GBK terminal texts (ASCII C). */\n")
        f.write("#ifndef __APP_STRINGS_GBK_H\n#define __APP_STRINGS_GBK_H\n\n")
        for k, v in GBK_STRINGS.items():
            f.write("#define %-24s %s\n" % (k, c_gbk_literal(v)))
        f.write("\n#endif\n")


def main():
    chars = gen_strings()
    all_chars = list(chars)
    for ch in OLED_CHARS:
        if ch not in all_chars:
            all_chars.append(ch)
    gen_lvgl_font_file(all_chars)
    gen_oled_font()
    gen_gbk_strings()
    gen_preview(all_chars)
    print("glyph count:", len(all_chars), "".join(all_chars), "| gbk strings:", len(GBK_STRINGS))


if __name__ == "__main__":
    main()
