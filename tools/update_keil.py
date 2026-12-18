# -*- coding: utf-8 -*-
"""Patch USER/TOUCH.uvprojx for the smart-lock integration (idempotent)."""
import os
import re
import shutil

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROJ = os.path.join(ROOT, "USER", "TOUCH.uvprojx")
BAK = PROJ + ".bak_pre_smartlock"


def file_block(name, path):
    return (
        "            <File>\n"
        "              <FileName>%s</FileName>\n"
        "              <FileType>1</FileType>\n"
        "              <FilePath>%s</FilePath>\n"
        "            </File>\n" % (name, path)
    )


def group_block(name, files):
    s = "        <Group>\n          <GroupName>%s</GroupName>\n          <Files>\n" % name
    for n, p in files:
        s += file_block(n, p)
    s += "          </Files>\n        </Group>\n"
    return s


def add_files_to_group(s, gname, files):
    m = re.search(r"(<Group>\s*<GroupName>%s</GroupName>.*?</Group>)" % re.escape(gname), s, re.S)
    if not m:
        raise RuntimeError("group not found: " + gname)
    blk = m.group(1)
    for n, p in files:
        if ("<FileName>%s</FileName>" % n) in blk:
            continue
        idx = blk.rfind("          </Files>")
        blk = blk[:idx] + file_block(n, p) + blk[idx:]
    return s[:m.start(1)] + blk + s[m.end(1):]


def main():
    if not os.path.exists(BAK):
        shutil.copyfile(PROJ, BAK)
    with open(PROJ, "rb") as f:
        s = f.read().decode("utf-8")

    s = s.replace("<Device>STM32F407ZG</Device>", "<Device>STM32F407ZE</Device>")
    s = s.replace("IROM(0x08000000,0x100000)", "IROM(0x08000000,0x80000)")

    extra_inc = (
        r"..\CORE;..\SYSTEM\delay;..\SYSTEM\sys;..\SYSTEM\usart;..\USER;..\BSP;..\APP;"
        r"..\HARDWARE\LED;..\HARDWARE\LCD;..\HARDWARE\KEY;..\HARDWARE\IIC;..\HARDWARE\24CXX;"
        r"..\FWLIB\inc;..\HARDWARE\TOUCH;..\HARDWARE\SERVO;..\HARDWARE\KEYPAD;"
        r"..\HARDWARE\MFRC522;..\HARDWARE\OLED;..\HARDWARE\BEEP;..\HARDWARE\ZW101;"
        r"..\HARDWARE\DHT11;..\HARDWARE\ESP8266;..\FONT;..\IMAGE;..\LVGL;..\LVGL\src;..\FreeRTOS\include"
    )
    m = re.search(r"<IncludePath>\.\.\\CORE;[^<]*</IncludePath>", s)
    if not m:
        raise RuntimeError("Cads IncludePath not found")
    s = s[:m.start()] + "<IncludePath>" + extra_inc + "</IncludePath>" + s[m.end():]

    # bluetooth module removed: drop any bt36.c entry from the project file
    s = re.sub(r"[ \t]*<File>\s*<FileName>bt36\.c</FileName>.*?</File>", "", s, flags=re.S)

    s = add_files_to_group(s, "FWLIB", [
        ("stm32f4xx_spi.c", r"..\FWLIB\src\stm32f4xx_spi.c"),
        ("stm32f4xx_rtc.c", r"..\FWLIB\src\stm32f4xx_rtc.c"),
        ("stm32f4xx_pwr.c", r"..\FWLIB\src\stm32f4xx_pwr.c"),
        ("stm32f4xx_iwdg.c", r"..\FWLIB\src\stm32f4xx_iwdg.c"),
        ("stm32f4xx_dbgmcu.c", r"..\FWLIB\src\stm32f4xx_dbgmcu.c"),
    ])
    s = add_files_to_group(s, "LVGL_font", [
        ("lv_font_montserrat_16.c", r"..\LVGL\src\font\lv_font_montserrat_16.c"),
        ("lv_font_montserrat_24.c", r"..\LVGL\src\font\lv_font_montserrat_24.c"),
    ])

    new_groups = []
    if "<GroupName>BSP</GroupName>" not in s:
        new_groups.append(group_block("BSP", [
            ("bsp_tick.c", r"..\BSP\bsp_tick.c"),
            ("bsp_wdg.c", r"..\BSP\bsp_wdg.c"),
            ("bsp_rtc.c", r"..\BSP\bsp_rtc.c"),
        ]))
    if "<GroupName>MODULES</GroupName>" not in s:
        new_groups.append(group_block("MODULES", [
            ("servo.c", r"..\HARDWARE\SERVO\servo.c"),
            ("keypad.c", r"..\HARDWARE\KEYPAD\keypad.c"),
            ("mfrc522.c", r"..\HARDWARE\MFRC522\mfrc522.c"),
            ("oled.c", r"..\HARDWARE\OLED\oled.c"),
            ("oled_cn.c", r"..\HARDWARE\OLED\oled_cn.c"),
            ("dht11.c", r"..\HARDWARE\DHT11\dht11.c"),
            ("beep.c", r"..\HARDWARE\BEEP\beep.c"),
            ("zw101.c", r"..\HARDWARE\ZW101\zw101.c"),
            ("esp8266.c", r"..\HARDWARE\ESP8266\esp8266.c"),
        ]))
    else:
        s = add_files_to_group(s, "MODULES", [
            ("beep.c", r"..\HARDWARE\BEEP\beep.c"),
            ("esp8266.c", r"..\HARDWARE\ESP8266\esp8266.c"),
        ])
    if "<GroupName>APP</GroupName>" not in s:
        new_groups.append(group_block("APP", [
            ("app_events.c", r"..\APP\app_events.c"),
            ("app_store.c", r"..\APP\app_store.c"),
            ("app_env.c", r"..\APP\app_env.c"),
            ("door_fsm.c", r"..\APP\door_fsm.c"),
            ("app_auth.c", r"..\APP\app_auth.c"),
            ("app_oled.c", r"..\APP\app_oled.c"),
            ("app_terminal.c", r"..\APP\app_terminal.c"),
            ("ui_lvgl.c", r"..\APP\ui_lvgl.c"),
            ("ui_font_cn.c", r"..\APP\ui_font_cn.c"),
            ("app_log.c", r"..\APP\app_log.c"),
            ("app_cloud.c", r"..\APP\app_cloud.c"),
            ("gbk_utf8.c", r"..\APP\gbk_utf8.c"),
        ]))
    else:
        s = add_files_to_group(s, "APP", [
            ("app_log.c", r"..\APP\app_log.c"),
            ("app_cloud.c", r"..\APP\app_cloud.c"),
            ("gbk_utf8.c", r"..\APP\gbk_utf8.c"),
        ])
    # FreeRTOS kernel (RVDS/ARM_CM4F port). event_groups.c / timers.c /
    # stream_buffer.c are copied to FreeRTOS\ for reference only and are NOT
    # compiled.
    if "<GroupName>FreeRTOS</GroupName>" not in s:
        new_groups.append(group_block("FreeRTOS", [
            ("tasks.c", r"..\FreeRTOS\tasks.c"),
            ("list.c", r"..\FreeRTOS\list.c"),
            ("queue.c", r"..\FreeRTOS\queue.c"),
            ("heap_4.c", r"..\FreeRTOS\heap_4.c"),
            ("port.c", r"..\FreeRTOS\port.c"),
        ]))
    if new_groups:
        idx = s.rfind("      </Groups>")
        if idx < 0:
            raise RuntimeError("</Groups> not found")
        s = s[:idx] + "".join(new_groups) + s[idx:]

    with open(PROJ, "wb") as f:
        f.write(s.encode("utf-8"))
    print("uvprojx patched")

    # lv_conf.h: enable montserrat 16 / 24 in both copies
    for rel in ("LVGL/lv_conf.h", "lv_conf.h"):
        p = os.path.join(ROOT, rel)
        with open(p, "rb") as f:
            c = f.read().decode("utf-8")
        c = c.replace("#define LV_FONT_MONTSERRAT_16 0", "#define LV_FONT_MONTSERRAT_16 1")
        c = c.replace("#define LV_FONT_MONTSERRAT_24 0", "#define LV_FONT_MONTSERRAT_24 1")
        with open(p, "wb") as f:
            f.write(c.encode("utf-8"))
    print("lv_conf.h patched")


if __name__ == "__main__":
    main()
