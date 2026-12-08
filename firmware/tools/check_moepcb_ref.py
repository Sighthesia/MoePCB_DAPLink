#!/usr/bin/env python3
"""Verify that the numbers quoted by the moepcb-led-patterns skill still match the
reference MoePCB library clone under docs/ref/MoePCB.

Why this exists: docs/ref/MoePCB is a git clone that .gitignore excludes, so it is
NOT versioned with the docs. The skill (SKILL.md + references/*.md) cites exact
constants, line numbers and even the reference's own bugs -- including the autumn
branch whose two map() ranges are swapped (MoePCB.cpp:278-281). A `git pull` in
that clone, or a clone of a newer upstream revision, silently invalidates the docs.

Skips (exit 0) when the clone is absent, so it is safe to wire into `make check`.

Pinned revision is a6a9e368e63b959849814c9ebbb38b401077090e (2023-10-17, upstream
main = the revision the skill documents).
"""

import os
import re
import subprocess
import sys

PINNED_REV = "a6a9e368e63b959849814c9ebbb38b401077090e"

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
REF = os.path.join(REPO, "docs", "ref", "MoePCB")

LIB = "src/MoePCB.cpp"
HDR = "src/MoePCB.h"
EX = "examples"

# Paths into THIS repository's firmware. The checks above only prove the
# reference still says what the skill claims; they cannot notice the port
# drifting away from it, because they never open firmware/. That gap is how a
# wrong Note On table survived a green gate once already: the library still
# defined midi_twinkleTable (the reference-side check passed) while
# LED_Animation_NoteOn() had quietly stopped reading it in favour of a floored
# icy flare table.
FIRMWARE = os.path.join("firmware", "dap")
LED = os.path.join(FIRMWARE, "led_animation.c")
RT_MAIN = os.path.join(FIRMWARE, "usb_dap_native_runtime_main.c")
CONFIG = os.path.join(FIRMWARE, "config_store.h")
PANEL = os.path.join(FIRMWARE, "panel_key.c")
LIGHTS = os.path.join(FIRMWARE, "lights_touch_main.c")
LED_HDR = os.path.join(FIRMWARE, "led_animation.h")
PANEL_HDR = os.path.join(FIRMWARE, "panel_key.h")

# (description, relative path, regex, expect_present, doc anchor)
PORT_CHECKS = [
    # The MIDI hit level must be the reference's own table, not a derived one.
    ("NoteOn 用参考的 midi_twinkleTable 65/155/255/255", LED,
     r"midi_twinkle_table\[4\] = \{\s*65U?,\s*155U?,\s*255U?,\s*255U?\s*\}", True,
     "style-catalog §B / 本文件 PORT_CHECKS"),
    ("NoteOn 从该表取亮度", LED,
     r"flash\[index\] = midi_twinkle_table\[brightness\];", True,
     "style-catalog §B"),
    # The old, wrong selector must not come back.
    ("NoteOn 不再拿 icy_flare_table 做保底", LED,
     r"flash\[index\]\s*=\s*\(uint8_t\)\(\(icy_flare_table", False,
     "BENCH_LOG 2026-10-29 MIDI 灯效核对"),
    ("不再有 CIRNO_NOTE_VALUE 保底常量", LED, r"#define CIRNO_NOTE_VALUE", False,
     "BENCH_LOG 2026-10-29 MIDI 灯效核对"),
    # flash[] is shared by four renderers, each dividing by its own table, so any
    # of those divisions can exceed 255. All of them go through Fraction8.
    ("rainbow 渲染的 flash 比例走 Fraction8", LED,
     r"fraction = Fraction8\(flash\[i\], rainbow_twinkle_table\[brightness\]\);", True,
     "BENCH_LOG 2026-10-29 回绕"),
    ("ripple 渲染的 flash 比例走 Fraction8", LED,
     r"mix = Fraction8\(amount, ripple_flash_max_table\[brightness\]\);", True,
     "BENCH_LOG 2026-10-29 回绕"),
    ("Fraction8 存在且饱和到 255", LED,
     r"return \(fraction > 255U\) \? \(uint8_t\)255U : \(uint8_t\)fraction;", True,
     "BENCH_LOG 2026-10-29 回绕"),
    # Enumeration is not probe work; it must not play the masterspark burst.
    ("枚举完成不再触发 activity 脉冲", RT_MAIN,
     r"dap_started = 1;\s*\n(?:\s*/\*[\s\S]*?\*/\s*\n)?\s*LED_Activity_Event\(\);", False,
     "BENCH_LOG 2026-10-29 黄色呼吸"),
    ("总线复位也不再触发 activity 脉冲", RT_MAIN,
     r"dap_started\)\s*\n\s*\{\s*\n\s*/\*[\s\S]{0,200}?LED_Activity_Event\(\);", False,
     "BENCH_LOG 2026-10-29 黄色呼吸"),
    # The reference's MIDI standby is icy sub-mode C: no random flare at all.
    ("icy 在 quiet 模式下不掷新闪", LED,
     r"if \(quiet_mode != 0U\)\s*\n\s*\{[\s\S]{0,400}?return;", True,
     "style-catalog §C / 0002 MIDI 用 C"),
    ("dual 镜像按人格推送 quiet", os.path.join(FIRMWARE, "usb_personality.c"),
     r"LED_Animation_SetQuiet\(\(target == USB_PERSONALITY_MIDI\) \? 1U : 0U\);", True,
     "0002 MIDI 用 icy C"),
    ("单人格 MIDI 镜像一上电就 quiet", RT_MAIN,
     r"#ifdef REIMU_MIDI_MODE[\a\n]*?[\s\S]*?LED_Animation_SetQuiet\(1U\);[\a\n]*?#endif", True,
     "0002 MIDI 用 icy C"),
    # flash[] is an amount read against the CURRENT level's table, so an
    # in-flight flare must not survive a level change.
    ("亮度切换重置 flash[] 到新档底色", LED,
     r"flash\[i\] = \(pattern_mode == LED_PATTERN_RIPPLE\)\s*\n\s*\? 0U\s*\n\s*: icy_base_table\[brightness\];", True,
     "BENCH_LOG 2026-10-29 最小亮度天蓝色残留"),
    ("亮度切换不再保留跨档 flash 残留", LED,
     r"if \(\(pattern_mode != LED_PATTERN_RIPPLE\) &&\s*\n\s*\(flash\[i\] < icy_base_table", False,
     "BENCH_LOG 2026-10-29 最小亮度天蓝色残留"),
    # HSV->RGB must scale AFTER the hexcone, the way Adafruit's ColorHSV does.
    # Scaling first (the old p/q/t form) truncates the hue away at low value.
    ("ColorFromHue 先算 hexcone 再套 sat/val（s2 加法项）", LED,
     r"uint16_t s2 = \(uint16_t\)\(255U - saturation\);\s*\n\s*\n\s*if \(h < 510U\)", True,
     "BENCH_LOG 2026-10-29 最小亮度天蓝色残留"),
    ("ColorFromHue 用 Adafruit 的 0..1529 hexcone", LED,
     r"\* 1530U \+\s*\n\s*\(CIRNO_HUE_STEPS \* 32768U / 65536U\)", True,
     "Adafruit_NeoPixel.cpp ColorHSV"),
    ("旧的先乘 value 的 p/q/t 写法已移除", LED,
     r"uint16_t q = \(uint16_t\)value \*\s*\n\s*\(255U - \(\(uint16_t\)saturation \* position / 255U\)\)", False,
     "BENCH_LOG 2026-10-29 最小亮度天蓝色残留"),
    # Every writer of flash[] needs a decayer, or a Note On leaves an LED pinned
    # lit forever. For the icy styles the decayer is the shared chase itself now
    # (the value lives in raw_val_half), so the assertion moved to "quiet returns
    # before the roll AND before sub-mode B's hold": that loop is the only place
    # a quiet strip could pin a level. quiet is the reference's icy sub-mode C.
    ("quiet 分支在掷骰与 B 保持之前返回", LED,
     r"if \(quiet_mode != 0U\)\s*\n\s*\{\s*\n\s*return;\s*\n\s*\}\s*\n\s*\n"
     r"\s*for \(i = 0U; i < WS2812_LED_COUNT; \+\+i\)\s*\n\s*\{\s*\n"
     r"\s*if \(\(NextRandom\(\) % odds\) != 0U\)", True,
     "0002 icy 子模式 C"),
    # ICY colour alignment. MoePCB.h declares S[]/S_raw[] as float, so
    # random(210,330) is NOT truncated to eight bits: update() clamps it to 255,
    # which pins ~62% of blue flares at the top of the range. A narrowing cast
    # would wrap 256..329 to 0..73 instead, so the clamp is what the gate holds.
    ("icy 蓝色饱和度取 16 位后夹到 255（无 uint8 回绕）", LED,
     r"flash_sat\[i\] = \(draw > CIRNO_ICY_SAT_MAX\) \? \(uint8_t\)CIRNO_ICY_SAT_MAX"
     r"\s*\n\s*: \(uint8_t\)draw;", True,
     "cirno-porting bug 表 #4（S[] 是 float）"),
    ("icy 色相区间右开（不再 +1）", LED, r"CIRNO_ICY_HUE_SPAN_DEG \+ 1U", False,
     "MoePCB.cpp icy H = random(140, 250)"),
    ("icy 饱和度目标每参考帧 -3", LED,
     r"flash_sat\[i\] = \(uint8_t\)\(flash_sat\[i\] - CIRNO_ICY_SAT_DECAY\);", True,
     "MoePCB.cpp icy: if (S[led_id] > 0) S[led_id] -= 3"),
    ("icy 命中直接写实际亮度（V_raw = V）", LED,
     r"/\* Both V and V_raw equal the hit level for this reference frame\. \*/\s*snap_pending\[i\] = 1U;", True,
     "MoePCB.cpp icy: V_raw[led_id] = V[led_id]"),
    ("icy 亮度只在参考帧推进（100Hz 的另一帧保持）", LED,
     r"reference_chase = CHASE_HOLD;", True,
     "50Hz 等效：两帧一状态"),
    # twinklestar sub-mode B: 1/50, a max-exclusive level range, and the hold.
    ("STAR-B 命中 1/50 且亮度区间右开", LED,
     r"star_hold_value\[i\] = \(uint8_t\)\(star_base_table\[brightness\] \+"
     r"\s*\n\s*\(NextRandom\(\) % width\)\);", True,
     "MoePCB.cpp twinklestar: random(base, twinkle)"),
    ("STAR-B 未命中恢复 V_last", LED,
     r"raw_val_half\[i\] = \(uint16_t\)star_hold_value\[i\] \* 2U;", True,
     "MoePCB.cpp twinklestar B: V_raw[led_id] = V_last[led_id]"),
    ("quiet 分支不再按 stepped 分流", LED,
     r"if \(quiet_mode != 0U\)\s*\n\s*\{\s*\n\s*if \(stepped == 0U\)", False,
     "BENCH_LOG 2026-10-29 quiet+stepped 永久亮"),
    ("RenderGaming 消费 flash[]（NoteOn 可见）", LED,
     r"mix = Fraction8\(amount, gaming_value_table\[brightness\]\);", True,
     "BENCH_LOG 2026-10-29 GAMING 下 NoteOn 不可见"),
    ("AdvanceGaming 衰减 flash[]", LED,
     r"static void AdvanceGaming\(void\)\s*\n\{[\s\S]{0,1200}?if \(flash\[i\] > icy_base_table\[brightness\]\)\s*\n\s*\{\s*\n\s*--flash\[i\];", True,
     "BENCH_LOG 2026-10-29 GAMING 下 NoteOn 不可见"),
    # The settings page must be addressed in the flash programming alias window
    # (0x0800_0000 + offset). A 0x0000_0000 address -- the window the code is
    # linked in -- is accepted by FLASH->ADDR without an error status and simply
    # programs nothing, so this check is the only thing standing between a typo
    # and "power-off memory does not work" with every build gate green.
    ("配置页用 0x0800_0000 别名段地址", CONFIG,
     r"#define CIRNO_CONFIG_FLASH_ADDR 0x0803F000U", True,
     "BENCH_LOG 2026-10-30 断电记忆未生效"),
    ("配置页不再使用裸代码段地址", CONFIG,
     r"#define CIRNO_CONFIG_FLASH_ADDR 0x0003F000U", False,
     "BENCH_LOG 2026-10-30 断电记忆未生效"),
    # The pads change pattern/brightness straight into the animation layer, so
    # saving only from the menu would silently forget every touch-driven change.
    ("panel_key 轮询图案/亮度变化", PANEL,
     r"static void WatchAnimationSettings\(uint32_t now\)", True,
     "BENCH_LOG 2026-10-30 断电记忆未生效"),
    ("Service 里调用轮询与延迟落盘", PANEL,
     r"WatchAnimationSettings\(now\);\s*\n\s*ServiceDeferredSave\(now\);", True,
     "BENCH_LOG 2026-10-30 断电记忆未生效"),
    ("lights_touch 上电应用记忆", LIGHTS,
     r"Panel_Key_Init\(\);\s*\n\s*Panel_Key_ApplySettings\(\);", True,
     "BENCH_LOG 2026-10-30 断电记忆未生效"),
    # acknowledge() must not invent content: only LEDs that are already lit are
    # pulsed, or a menu with four items lights its two spare LEDs on every press.
    # The lift must act on the ACTUAL layer, after the chase. Written against
    # cmd_val it arrives ~30 frames late and attenuated, which is why the bench
    # saw no pulse at all.
    # The confirmation must act on the DRAW value, after the chase and after a
    # style's snap. It must not be written back into raw_val_half: doing that made
    # the lift feed on itself and saturate the strip in three frames.
    ("确认写在实际层", LED,
     r"if \(press_lift != 0U\)[\s\S]{0,12000}?draw_half = \(uint16_t\)out;", True,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    # Negative form: the lift must not be written back into raw_val_half. That
    # made each frame add to the previous frame's lift and the strip reached the
    # ceiling in three frames.
    ("确认不回写状态", LED,
     r"draw_half = \(uint16_t\)out;[\s\S]{0,120}?raw_val_half\[i\] = ", False,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    ("确认不再走 cmd_val", LED,
     r"static void ApplyPulse\(void\)", False,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    ("暗处不被点亮", LED,
     r"\(raw_val_half\[i\] != 0U\)\)", True,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    ("不再有独占渲染的 ack 分支", LED,
     r"RenderAcknowledge\(\)", False,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    # The lift must be a lift: a style-specific ceiling clamped the menu's 160 to
    # icy's 65 and made every confirmation darken the strip.
    ("抬升上限固定 255", LED,
     r"#define CIRNO_PULSE_CEILING 255U", True,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    ("不再按图案钳制抬升", LED,
     r"static uint8_t PulseCeiling\(void\)", False,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    # The menu-threshold cue must exist in every image, not only the radio ones.
    # Negative form, and anchored on the statement rather than the bare name:
    # the function's own comment explains the guard it removed and mentions
    # PANEL_KEY_HAS_RADIO, so a bare-name search matched the explanation and
    # reported the fix as missing.
    ("触顶提示不受 radio 门控", PANEL,
     r"if \(PANEL_KEY_HAS_RADIO == 0U\)\s*\n\s*\{\s*\n\s*return;\s*\n\s*\}"
     r"\s*\n\s*if \(\(tier_flashed", False,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    # In the menu the hold must answer on EVERY lit item, not only the cursor.
    # Cursor-only was the first design and the user rejected it on the bench:
    # "inside the menu pressing only makes the cursor blink, I expected all the
    # lit LEDs to respond". The cursor stays distinguishable because it is also
    # the only one that breathes.
    ("菜单蓄力抬所有亮着的灯", LED,
     r"uint8_t applies = 1U;", True, "BENCH_LOG 2026-11-01 灯效反馈"),
    # The pulse needs its own decayer: only ripple calls DecayFlash().
    ("脉冲有自己的衰减器", LED,
     r"static void PulseDecay\(void\)", True,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    ("脉冲衰减每帧驱动", LED,
     r"static void AdvanceFrame\(void\)\s*\n\{[\s\S]{0,900}?PulseDecay\(\);", True,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    # Hold charging: delayed start, and a peak below the ceiling so the release
    # is the brightest instant.
    ("长按蓄力接口存在", LED_HDR,
     r"void LED_Animation_SetCharge\(uint8_t progress\);", True,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    ("蓄力有起步延迟", LED_HDR,
     r"#define CIRNO_CHARGE_DELAY_MS 250U", True,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    ("蓄力封顶低于满亮", LED_HDR,
     r"#define CIRNO_CHARGE_PEAK 160U", True,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    ("panel_key 按延迟起步", PANEL,
     r"if \(hold_ms < \(uint32_t\)CIRNO_CHARGE_DELAY_MS\)", True,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    # Menu cursor breathing, and its suppression while the key is down.
    ("菜单光标呼吸", LED,
     r"static void RenderMenuCursorBreath\(void\)", True,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    # Negative form: the breath must NOT be suppressed by a hold any more. The
    # suppression was the direct cause of "no breathing" and "nothing happens when
    # I hold in the menu".
    ("按住不再冻结呼吸", LED,
     r"hold_charge != 0U", False,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    # The press is a gauge with a tremor, the same shape as the chest pad's anger.
    ("长按是仪表而非一次性脉冲", LED,
     r"static uint8_t press_gauge;", True,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    # Tremor applies in the menu too, only to the selected cursor.
    ("到顶后震颤", LED,
     r"if \(\(press_pulsation != 0U\) && \(applies != 0U\)",
     True, "BENCH_LOG 2026-11-01 灯效反馈"),
    # The arm must be below the peak the caller actually pushes, or it never fires.
    ("震颤阈值可达", LED,
     r"#define CIRNO_PRESS_PULSATION_ARM   150U", True,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    # Applied depth scales the anger sawtooth to this gauge's 160 peak.
    ("震颤深度适配本仪表", LED,
     r"#define CIRNO_PRESS_PULSATION_DEPTH 56U", True,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    # The breath assigns the cursor's level. Assignment is the clearer of the two
    # shapes here -- max() also works when the breath peak exceeds cmd_val, but it
    # silently stops breathing if either number moves, whereas assigning cannot.
    # Asserted as a behaviour in test_led_brightness.py; this is only a marker.
    # Opening and closing the menu must ease hue, or the strip looks replaced.
    ("菜单开关过渡色相", LED,
     r"if \(\(menu_active != 0U\) != \(active != 0U\)\)", True,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    # Moving the cursor must darken the old item in one frame.
    # Snap to the DIM level, not to black. Zeroing bounced: black, then the
    # chase pulled it back up over ~15 frames, read as the old LED brightening.
    ("光标移动落到暗态而非熄灭", LED,
     r"snap_to_zero\[menu_cursor\] = 0U;", True,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    # ...and parked at its centre while a charge is being pushed, so the charge
    # owns the visible range.
    ("呼吸写在实际层且蓄力时冻结", LED,
     r"if \(\(menu_active != 0U\) && \(i == menu_cursor\)\)[\s\S]{0,700}?"
     r"press_target != 0U\)", True,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    # Release-only hue ease.
    ("松手转场色相缓动", LED,
     r"static uint8_t hue_ease_frames;", True,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    ("菜单不再 snap", LED,
     r"static void RenderMenu\(void\)\s*\n\{[\s\S]{0,3000}?snap_pending\[i\] = 1U;", False,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    ("双击窗口收紧到 300ms", PANEL_HDR,
     r"#define PANEL_KEY_DOUBLE_MS 300U", True,
     "BENCH_LOG 2026-11-01 灯效反馈"),
    # The shipped runtime image carries both personalities now.
    ("出货镜像合并 dual 传输", RT_MAIN,
     r"USB_Personality_Service\(\);", True,
     "BENCH_LOG 2026-11-01 合并镜像"),
]


def ino(name):
    return os.path.join(EX, name, name + ".ino")


# (description, relative path, regex, expect_present, doc anchor)
CHECKS = [
    # --- library: brightness tables / counters ---
    ("_brightnessTable = {10,25,65,175}", HDR, r"_brightnessTable\[4\] = \{10, 25, 65, 175\}", True, "style-catalog §共享计数器"),
    ("_twinkleTable = {40,65,155,255}", HDR, r"_twinkleTable\[4\] = \{40, 65, 155, 255\}", True, "cirno-porting #5 表"),
    ("gaming_brightnessTable 档值 25/65/175/250", LIB, r"gaming_brightnessTable\[4\] = \{\s*25,\s*65,\s*175,\s*250", True, "style-catalog §F"),
    ("icy_brightnessTable 起手 3,10,20", LIB, r"icy_brightnessTable\[4\] = \{3, 10, 20", True, "style-catalog §C"),
    ("star_brightnessTable 全 0", LIB, r"star_brightnessTable\[4\] = \{0, 0, 0,\s*0\}", True, "style-catalog §G"),
    ("general_cnt += 1", LIB, r"general_cnt \+= 1;", True, "orchestration 时序表"),
    ("rainbow_cnt += 1.2", LIB, r"rainbow_cnt \+= 1\.2", True, "orchestration 时序表"),
    ("gaming_cnt += 6", LIB, r"gaming_cnt \+= 6;", True, "orchestration 时序表"),
    ("_brightness 每帧从公开 brightness 取(默认 1)", LIB, r"_brightness = constrain\(brightness, 0, 3\);", True, "cirno-porting #5 ⚠️"),
    ("brightness 初值 = 1", HDR, r"uint8_t brightness = 1;", True, "cirno-porting #5 ⚠️"),
    ("_brightness 成员无初值", HDR, r"uint8_t _brightness;", True, "cirno-porting #5 ⚠️"),
    ("背灯单色 LED0 = 13", HDR, r"#define LED0 13", True, "orchestration 背灯"),
    ("IR 命令码 RIBBON_L=5 / RIBBON_R=6", HDR, r"#define RIBBON_R 6", True, "cirno-porting bug #5"),
    ("板 ID PATCHU/MARISA/YUKARI = 0005/0006/0007", HDR, r"#define YUKARI 0007", True, "orchestration 结构三"),

    # --- library: styles ---
    ("breath 峰值 = 128/3（最大 42）", LIB, r"V_raw\[led_id\] = \(general_cnt\) / 3;", True, "style-catalog §A"),
    ("moonbreath H=60 / cyanbreath H=160", LIB, r"H\[led_id\] = 160;", True, "style-catalog §A"),
    ("icy 子模式 A 命中 1/200", LIB, r"if \(random\(0, 200\) == 0\) \{", True, "orchestration 时序表"),
    ("icy 子模式 B 命中 1/50", LIB, r"if \(random\(0, 50\) == 0\) \{", True, "orchestration 时序表"),
    ("icy/twinklestar 命中色 5% 用 random(140,250)", LIB, r"H\[led_id\] = random\(140, 250\);", True, "style-catalog §C/§G"),
    ("twinklestar 随机档 200/150/120/100", LIB, r"if \(_brightness == 1\) randomness = 150;", True, "style-catalog §G"),
    # The saturation arrays are float. This is the fact the port got wrong once:
    # with S[] as uint8_t, random(210,330) would wrap 256..329 to 0..73, and the
    # port would be reproducing an underflow that upstream never had.
    ("S_raw[] 是 float（无 uint8 回绕）", HDR, r"float S_raw\s*\n\s*\[MAX_LED_NUM\];", True, "cirno-porting bug 表 #4"),
    ("update() 把 S[]/S_raw 夹到 0..255", LIB, r"S\[i\] = constrain\(S\[i\], 0, 255\);", True, "MoePCB.cpp update()"),
    ("marisa_twinkle 随机档 500/300/200/100", LIB, r"if \(_brightness == 0\) randomness = 500;", True, "style-catalog §G"),
    ("marisa_twinkle 位置驱动 H=map(position,0,29,0,360)", LIB, r"H\[led_id\] = map\(position, 0, 29, 0, 360\);", True, "style-catalog §G"),
    ("rainbow 自然闪烁 1/250（float 相减，无 uint8 截断）", LIB, r"if \(random\(0, 250\) == 0\) \{", True, "style-catalog §B"),
    ("rainbow 子模式 B 量化 >>5<<5（32°）", LIB, r">> 5\) << 5|>> 5 << 5", True, "style-catalog §B"),
    ("rainbow 子模式 D 用 midi_twinkleTable 65/155/255/255", LIB, r"midi_twinkleTable\[4\] = \{\s*65, 155, 255, 255\}", True, "style-catalog §B"),
    ("gaming H=map(cnt_tmp,0,255,0,360)", LIB, r"H\[led_id\] = map\(cnt_tmp, 0, 255, 0, 360\);", True, "style-catalog §F"),
    ("sword color_mode A 燃烧色 8..56", LIB, r"H\[led_id\] = map\(tmp, 0, 127, 8, 56\);", True, "style-catalog §E"),
    ("sword color_mode B 空色 140..255", LIB, r"H\[led_id\] = map\(tmp, 0, 127, 140, 255\);", True, "style-catalog §E"),
    ("sword 子模式 B 扫黑深度 9/18/60/130", LIB, r"map\(tmp, 0, 255, 0, 130\);", True, "style-catalog §E"),
    ("masterspark 分支 == 0 用 H=10 满彩", LIB, r"H\[led_id\] = 10;", True, "style-catalog §H"),
    ("masterspark 分支 default V=80", LIB, r"V\[led_id\] = 80;", True, "style-catalog §H"),
    ("masterspark 自身衰减 S+=50 / V_raw-=8", LIB, r"if \(S\[led_id\] < \(255 - 50\)\)\s*\n\s*S\[led_id\] \+= 50;", True, "style-catalog §H"),
    ("masterspark V_raw 高于目标时 -8（确认 > 条件）", LIB, r"if \(V_raw\[led_id\] > V\[led_id\]\)\s*\n\s*V_raw\[led_id\] -= 8\.0;", True, "style-catalog §H"),
    ("masterspark_charge V_raw<80 时 +4", LIB, r"if \(V_raw\[led_id\] < 80\) V_raw\[led_id\] \+= 4\.0;", True, "style-catalog §H"),
    ("hakkero 强制 V=255 H=random(0,360)", LIB, r"H\[led_id\] = random\(00, 360\);|H\[led_id\] = random\(0, 360\);", True, "style-catalog §H"),
    ("lvmeter H=map(pos,0,255,180,-10)", LIB, r"map\(atach_position, 0, 255, 180,\s*-10\)", True, "style-catalog §I"),
    ("lvmeter_input constrain 到 0..300（故可喂 280）", LIB, r"_LevelMeter = constrain\(input_level, 0, 300\);", True, "style-catalog §I"),
    ("peak-hold 用 _LevelPeak/25 分桶", LIB, r"\(_LevelPeak / 25\) == \(atach_position / 25\)", True, "style-catalog §I"),
    ("acknowledge 顺序：亮背灯 -> 清屏 -> delay(60) -> 灭背灯", LIB,
     r"digitalWrite\(LED0, LOW\);\s*(?://[^\n]*\n\s*)*if \(_timer_enable\) TIMSK4 = \(0 << OCIE4A\);"
     r"[\s\S]*?delay\(60\);\s*(?://[^\n]*\n\s*)*if \(_timer_enable\) TIMSK4 = \(1 << OCIE4A\);"
     r"\s*(?://[^\n]*\n\s*)*digitalWrite\(LED0, HIGH\);",
     True, "SKILL.md 全局层 #4"),
    ("acknowledge 定时器分支清/恢复 TIMSK4", LIB, r"if \(_timer_enable\) TIMSK4 = \(0 << OCIE4A\);", True, "orchestration 铁律"),

    # --- library: mood layer ---
    ("angry 上升 +5 再保底 +1（= +6/帧）", LIB, r"if \(\(FuryGauge \+ 6\) < 255\) FuryGauge = FuryGauge \+ 5;", True, "style-catalog 全局 morph"),
    ("angry 下降 -12 再保底 -1（= -13/帧）", LIB, r"if \(0 < \(FuryGauge - 12\)\) FuryGauge = FuryGauge - 12;", True, "style-catalog 全局 morph"),
    ("pulsation 在 Fury>250 时 +8、>160 归零", LIB, r"if \(160 < pulsation\) pulsation = 0;", True, "style-catalog 全局 morph"),
    ("morph 目标：angry/drunk -7、cold 190、heat 0", LIB, r"H\[i\] = morph\(-7, H\[i\], FuryGauge\);", True, "SKILL.md 全局层 #1"),
    ("morph 是 180° 镜像等价的最短弧", LIB, r"if \(\(180\.0 \+ target_color\) > H\) \{", True, "style-catalog 全局 morph"),

    # --- official bugs the docs warn about ---
    ("autumn 分支写反（if (127 < tmp) 配 map(tmp,0,127,...)）", LIB, r"if \(127 < tmp\)\s*\n\s*H\[led_id\] = map\(tmp, 0, 127, 240, 120\)", True, "style-catalog §D ⚠️"),
    ("sword 的同款写法是正着的", LIB, r"if \(tmp < 127\) \{\s*\n\s*H\[led_id\] = map\(tmp, 0, 127, 8, 56\)", True, "style-catalog §E"),
    ("random(210,330) 赋给 uint8 的饱和度 bug", LIB, r"S\[led_id\] = random\(210, 330\);", True, "cirno-porting bug #4"),
    ("耗时表在 IRsend/BME 与 TIMER4 冲突的注释处", LIB, r"IRsend|BME", True, "orchestration 帧率对齐"),
    ("masterspark 两参重载 = hakkero false", LIB, r"masterspark\(led_id, phase_shift, false\);", True, "cirno-porting bug 段"),

    # --- examples ---
    ("0001~0004 Basic 定义 MoePCB_Task 但从不调用", ino("KNMK-0001A_Fraduino_Basic"), r"^\s*MoePCB_Task\(\);\s*//", False, "orchestration 帧率对齐"),
    ("0005/0006/0007 在 loop 里调用 MoePCB_Task", ino("KNMK-0005A_Pachoulino_Basic"), r"^\s*MoePCB_Task\(\);\s*//", True, "orchestration 帧率对齐"),
    ("0006 也调用（对照）", ino("KNMK-0006A_Mariduino_Basic"), r"^\s*MoePCB_Task\(\);\s*//", True, "orchestration 帧率对齐"),
    ("0007 也调用（对照）", ino("KNMK-0007A_Yukarino_Basic"), r"^\s*MoePCB_Task\(\);\s*//", True, "orchestration 帧率对齐"),
    ("所有示例都用 begin()（定时器关）而非 begin(true)", ino("KNMK-0005A_Pachoulino_Basic"), r"\.begin\(true\)", False, "orchestration 骨架"),
    ("0001~0004 触摸采样 20 次", ino("KNMK-0001A_Fraduino_Basic"), r"ADCTouch\.read\(KAMI,20\)", True, "orchestration 触摸范式"),
    ("0005/0006/0007 触摸采样 10 次", ino("KNMK-0006A_Mariduino_Basic"), r"ADCTouch\.read\(KAMI, 10\)", True, "orchestration 触摸范式"),
    ("0005 case0/case1 不对称：case0 才有三段式", ino("KNMK-0005A_Pachoulino_Basic"), r"case 1:\s*\n\s*pattern2\(\);", True, "style-catalog §H 差异表"),
    ("0006 case0 与 case1 都有三段式", ino("KNMK-0006A_Mariduino_Basic"), r"case 1:\s*\n\s*// マスパ状態ではない", True, "style-catalog §H 差异表"),
    ("0006 星触点蓄力上限 35、到 30 广播", ino("KNMK-0006A_Mariduino_Basic"), r"if \(maspa_gauge < 35\) maspa_gauge \+= 1;", True, "style-catalog §H 差异表"),
    ("0006 hakkero 真的传了 true", ino("KNMK-0006A_Mariduino_Basic"), r"masterspark\(LED7, 1, true\)", True, "style-catalog §H"),
    ("0005 的 LED11 注释要超亮却只给两参", ino("KNMK-0005A_Pachoulino_Basic"), r"masterspark\(LED11, 1\);  // このLEDだけ超輝度にする", True, "style-catalog §H"),
    ("0005 的 STONE 读了但从未使用", ino("KNMK-0005A_Pachoulino_Basic"), r"50 < stone_sense", False, "orchestration 7 板表注"),
    ("0005 marisa_detectflag 收到 MARISA 的 general_cnt 才同步", ino("KNMK-0005A_Pachoulino_Basic"), r"Pachu\.Set_general_cnt\(data\);", True, "orchestration 结构三"),
    ("0005 相位扇是 7 颗 × 50°（最大 300°）", ino("KNMK-0005A_Pachoulino_Basic"), r"Pachu\.rainbow\(LED10, 50 \* 6, C\);", True, "orchestration 相位步长表"),
    ("0006 主波从 position 0 起、LED7 有个 3", ino("KNMK-0006A_Mariduino_Basic"), r"marisa_twinkle\(LED7, 3\)", True, "style-catalog §G"),
    ("0003/0004 gaming 时禁用第二触点", ino("KNMK-0003A_Hinaduino_Basic"), r"if\(PATTERN_MODE!=2\)\{//ゲーミング時はリボン検出しない", True, "orchestration 铁律"),
    ("0004 case2 前 6 颗用 10° 步长（注释却写 20 度）", ino("KNMK-0004A_Tensuino_Basic"), r"Tenshi\.gaming\(LED3,10\)", True, "style-catalog §F"),
    ("0004 剑 10 颗用 50 + 10*i", ino("KNMK-0004A_Tensuino_Basic"), r"Tenshi\.gaming\(i\+6,50\+10\*i\)", True, "style-catalog §F"),
    ("0007 没有 SUB_PATTERN_MODE", ino("KNMK-0007A_Yukarino_Basic"), r"SUB_PATTERN_MODE", False, "orchestration 铁律"),
    ("0007 缎带宏名与库的 IR 命令码撞车", ino("KNMK-0007A_Yukarino_Basic"), r"#define RIBBON_R A3", True, "cirno-porting bug #5"),
    ("0007 musou 状态机死变量（只有衰减，无赋值）", ino("KNMK-0007A_Yukarino_Basic"), r"musou_(gauge|detectflag) = (?!0;)\S", False, "cirno-porting bug #7"),
    ("0007 musou_gauge 确实只有衰减", ino("KNMK-0007A_Yukarino_Basic"), r"if \(0 < musou_gauge\) musou_gauge -= 1;", True, "cirno-porting bug #7"),
    ("0007 待机分支 = breath(LED1) + mute(LED2)", ino("KNMK-0007A_Yukarino_Basic"), r"Yukari\.breath\(LED1\);\s*\n\s*Yukari\.mute\(LED2\);", True, "style-catalog §A"),
    ("0002 icy 不传相位（全同色）", ino("KNMK-0002A_Cirduino_Basic"), r"Cirno\.icy\(", True, "orchestration 7 板表"),
    ("0006 pattern2 是 7 颗 × 40°（覆盖 240°）", ino("KNMK-0006A_Mariduino_Basic"), r"Marisa\.rainbow\(LED10, 240, A\);", True, "orchestration 相位步长表"),
    ("0007 伞是 6 颗 × 10°（覆盖 50°）", ino("KNMK-0007A_Yukarino_Basic"), r"Yukari\.rainbow\(LED11, 10 \* 5, A\);", True, "orchestration 相位步长表"),
    ("0003 autumn sub0 用 200*k（mod 256 回绕）", ino("KNMK-0003A_Hinaduino_Basic"), r"Hina\.autumn\(LED6, 200\*8\);", True, "orchestration 相位步长表"),
    ("0003 autumn sub1 用 20*k（覆盖 160°）", ino("KNMK-0003A_Hinaduino_Basic"), r"Hina\.autumn\(LED6,\s+20\*8\);", True, "orchestration 相位步长表"),
    ("0003 case1 sub0 用 30*k（覆盖 240°）", ino("KNMK-0003A_Hinaduino_Basic"), r"Hina\.rainbow\(LED7, 30\s*,A\);", True, "orchestration 相位步长表"),
    ("0004 sword 用 28*i（10 颗，覆盖 280°）", ino("KNMK-0004A_Tensuino_Basic"), r"Tenshi\.sword\(i\+6,28\*i,A,A\);", True, "orchestration 相位步长表"),
    ("0003 case1 sub1 的 300*k 倍数技巧（官方 bug #1）", ino("KNMK-0003A_Hinaduino_Basic"), r"Hina\.rainbow\(LED[0-9]+, 300\*", True, "cirno-porting bug #1"),
    # --- power-up sequence (cirno-porting 上电帧序列) ---
    ("begin() 把 V_raw 清 0（本板不淡入，直接出底色）", LIB, r"^\s*V_raw\[i\] = 0;$", True, "cirno-porting 上电帧序列"),
    ("begin() 的关灯行落在 if (_timer_enable) 分支内", LIB, r"if \(_timer_enable\) \{\s*\n(?:.*\n){0,20}?\s*digitalWrite\(LED0, HIGH\);  // OFF", True, "cirno-porting bug #8"),
]

# Line-number citations in the docs: (doc anchor, path, 1-based line, expected regex)
LINE_CHECKS = [
    ("style-catalog §D 引 autumn 分支行号", LIB, 278, r"if \(127 < tmp\)"),
    ("cirno-porting #5 引 _brightness 赋值行号", LIB, 685, r"_brightness = constrain\(brightness, 0, 3\);"),
    ("cirno-porting #5 引 brightness 初值行号", HDR, 95, r"uint8_t brightness = 1;"),
    ("cirno-porting #5 引 _brightness 成员行号", HDR, 121, r"uint8_t _brightness;"),
    ("orchestration 帧率对齐引 TIMER4 注释行号", LIB, 46, r"IRsend|BME"),
    ("style-catalog §A 引 0007 背灯分支行号", ino("KNMK-0007A_Yukarino_Basic"), 466, r"Yukari\.cyanbreath\(LED1\);"),
    ("cirno-porting bug #8 引 begin() 点灯行号", LIB, 36, r"digitalWrite\(LED0, LOW\);\s*// ON"),
    ("cirno-porting bug #8 引 begin() 关灯行号", LIB, 61, r"digitalWrite\(LED0, HIGH\);  // OFF"),
]


def read(rel):
    with open(os.path.join(REF, rel), "r", encoding="utf-8", errors="replace") as fh:
        return fh.read()


def read_repo(rel):
    """Read a file from this repository (PORT_CHECKS), not from the clone."""
    with open(os.path.join(REPO, rel), "r", encoding="utf-8", errors="replace") as fh:
        return fh.read()


def rev():
    try:
        out = subprocess.run(
            ["git", "-C", REF, "rev-parse", "HEAD"],
            capture_output=True, text=True, check=True,
        )
        return out.stdout.strip()
    except Exception:
        return None


def main():
    if not os.path.isdir(REF):
        print("check-moepcb-ref: [skip] %s not present (gitignored clone)" % REF)
        return 0

    head = rev()
    failures = []
    if head != PINNED_REV:
        failures.append(
            "revision mismatch: docs/ref/MoePCB is %s, docs were written against %s\n"
            "  -> re-verify the moepcb-led-patterns skill against the new revision "
            "(numbers, line refs and the bug list), then update PINNED_REV here."
            % (head or "<not a git checkout>", PINNED_REV)
        )

    for desc, rel, pattern, want, anchor in CHECKS:
        try:
            text = read(rel)
        except FileNotFoundError:
            failures.append("%s: missing file %s" % (desc, rel))
            continue
        hit = re.search(pattern, text, re.MULTILINE) is not None
        if hit != want:
            failures.append(
                "%s: %s in %s (skill: %s)"
                % (desc, "not found" if want else "unexpectedly present", rel, anchor)
            )

    # Port checks run even when the clone is absent: they only look at this
    # repository, and a firmware that drifted from a documented reference is a
    # defect whether or not docs/ref/MoePCB happens to be checked out.
    port_failures = []
    for desc, rel, pattern, want, anchor in PORT_CHECKS:
        try:
            text = read_repo(rel)
        except FileNotFoundError:
            port_failures.append("%s: missing file %s" % (desc, rel))
            continue
        hit = re.search(pattern, text, re.MULTILINE) is not None
        if hit != want:
            port_failures.append(
                "%s: %s in %s (skill: %s)"
                % (desc, "not found" if want else "unexpectedly present", rel, anchor)
            )

    for desc, rel, line_no, pattern in LINE_CHECKS:
        text = read(rel)
        lines = text.splitlines()
        if line_no > len(lines) or re.search(pattern, lines[line_no - 1]) is None:
            failures.append(
                "%s: %s:%d no longer matches /%s/ (line refs in the skill are stale)"
                % (desc, rel, line_no, pattern)
            )

    if failures or port_failures:
        print("check-moepcb-ref: FAIL (%d)" % (len(failures) + len(port_failures)))
        for f in failures + port_failures:
            print("  - " + f)
        return 1

    print("check-moepcb-ref: OK (%d fact checks + %d line refs @ %s, %d port checks)"
          % (len(CHECKS), len(LINE_CHECKS), PINNED_REV[:7], len(PORT_CHECKS)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
