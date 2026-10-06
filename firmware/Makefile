SDK_REPOSITORY := https://github.com/openwch/ch32v20x
SDK_REVISION := baef0054588f4826548429ff4e7a9257d752ef2f
SDK_DIR ?= ../vendor/ch32v20x
CROSS_COMPILE ?= riscv-none-embed-
CC := $(CROSS_COMPILE)gcc
OBJCOPY := $(CROSS_COMPILE)objcopy
SIZE := $(CROSS_COMPILE)size
SRC := $(SDK_DIR)/EVT/EXAM/SRC
DEBUG := $(SDK_DIR)/EVT/EXAM/SRC/Debug
EXAMPLE := $(SDK_DIR)/EVT/EXAM/GPIO/GPIO_Toggle/User
BUILD := build
TARGET := $(BUILD)/cirno_gpio_test
DAP_TARGET := $(BUILD)/cirno_dap
USB_HID_PROBE_TARGET := $(BUILD)/cirno_usb_hid_probe
USB_DAP_ISOLATION_TARGET := $(BUILD)/cirno_usb_dap_isolation
USB_DAP_NATIVE_TARGET := $(BUILD)/cirno_usb_dap_native
# USB_DAP_NATIVE_RUNTIME_TARGET is defined further down, next to SWDPINS,
# because its name carries the SWD pin pair and so cannot be decided up here.
USB_DAP_DEBUG_A_TARGET := $(BUILD)/cirno_usb_dap_debug_a
USB_DAP_DEBUG_B_TARGET := $(BUILD)/cirno_usb_dap_debug_b
USB_DAP_DEBUG_C_TARGET := $(BUILD)/cirno_usb_dap_debug_c
USB_DAP_DEBUG_D_TARGET := $(BUILD)/cirno_usb_dap_debug_d
USB_DAP_DEBUG_E_TARGET := $(BUILD)/cirno_usb_dap_debug_e
USB_DAP_DEBUG_F_TARGET := $(BUILD)/cirno_usb_dap_debug_f
USB_DAP_DEBUG_G_TARGET := $(BUILD)/cirno_usb_dap_debug_g
USB_DAP_DEBUG_H_TARGET := $(BUILD)/cirno_usb_dap_debug_h
USB_DAP_DEBUG_I_TARGET := $(BUILD)/cirno_usb_dap_debug_i
USB_DAP_DEBUG_J_TARGET := $(BUILD)/cirno_usb_dap_debug_j
USB_DAP_DEBUG_K_TARGET := $(BUILD)/cirno_usb_dap_debug_k
USB_DAP_DEBUG_L_TARGET := $(BUILD)/cirno_usb_dap_debug_l
USB_DAP_DEBUG_N_TARGET := $(BUILD)/cirno_usb_dap_debug_n
SWD_SELFTEST_TARGET := $(BUILD)/cirno_swd_selftest
SWD_SELFTEST_REIMU_TARGET := $(BUILD)/cirno_swd_selftest_reimu

# Which MCU pins carry SWD on this board. Measured on 2026-09-28: driving each
# pin to a static level through the firmware makes the matching H1 pad follow
# exactly, and a real DAP transaction puts a clock on H1.7 and one data pulse per
# 110-clock frame on H1.9. That settles the disagreement between the two
# netlists in favour of PB13/PB15, which is what Netlist_CirnoMoePCB_..._2026-09-27
# wires to the header. See the "SWD 引脚已实测确认" section of AGENTS.md.
# SWDPINS=reimu selects PA5/PA7, the pair the reimu branch actually uses.
SWDPINS ?= cirno
ifeq ($(SWDPINS),cirno)
SWDPIN_DEFS := -DSWD_PINS_CIRNO
SWDPIN_SUFFIX :=
else ifeq ($(SWDPINS),reimu)
SWDPIN_DEFS := -DSWD_PINS_REIMU
SWDPIN_SUFFIX := _reimu
else
$(error SWDPINS must be cirno or reimu -- got '$(SWDPINS)')
endif

# The pin pair goes into the file name on purpose. Nothing in make's dependency
# graph notices a changed SWDPINS, so a single shared output name would go on
# serving whichever pair was built first, and flashing the wrong one looks
# exactly like "the SWD path is dead". The name has to say what is inside.
USB_DAP_NATIVE_RUNTIME_TARGET := $(BUILD)/cirno_usb_dap_native_runtime$(SWDPIN_SUFFIX)
DAP_DIR := dap
CMSIS_DIR := cmsis_dap
CPPFLAGS := -DCH32V20x_D8W -I. -I$(DAP_DIR) -I$(CMSIS_DIR) -I$(DEBUG) -I$(SRC)/Peripheral/inc -I$(SRC)/Core -I$(EXAMPLE)
CFLAGS := -march=rv32imac -mabi=ilp32 -std=gnu99 -Os -g3 -ffreestanding -fno-common -ffunction-sections -fdata-sections -Wall -Wextra -Werror
DAP_CFLAGS := $(filter-out -Werror,$(CFLAGS)) -Wno-unused-parameter -Wno-attributes
LDFLAGS := -march=rv32imac -mabi=ilp32 -nostdlib -TLink.ld -Wl,--gc-sections,-Map=$(TARGET).map
SOURCES := main.c $(DAP_DIR)/led_animation.c $(DAP_DIR)/backlight.c $(DAP_DIR)/ws2812.c $(EXAMPLE)/system_ch32v20x.c $(SRC)/Peripheral/src/ch32v20x_gpio.c $(SRC)/Peripheral/src/ch32v20x_rcc.c
STARTUP := $(SRC)/Startup/startup_ch32v20x_D8W.S
HEADERS := ch32v20x_conf.h $(DAP_DIR)/led_animation.h $(DAP_DIR)/backlight.h $(wildcard $(SRC)/Peripheral/inc/*.h $(SRC)/Core/*.h $(EXAMPLE)/*.h)

DAP_SOURCES := $(DAP_DIR)/daplink_main.c \
               $(DAP_DIR)/usb_hid_dap.c \
               $(DAP_DIR)/usb_desc.c \
               $(DAP_DIR)/ch32v20x_usbfs_device.c \
               $(DAP_DIR)/ws2812.c \
               $(CMSIS_DIR)/DAP.c \
               $(CMSIS_DIR)/SW_DP.c \
               $(CMSIS_DIR)/JTAG_DP.c \
               $(CMSIS_DIR)/DAP_vendor.c \
               $(DAP_DIR)/dap_util.c \
               $(EXAMPLE)/system_ch32v20x.c \
               $(SRC)/Peripheral/src/ch32v20x_gpio.c \
               $(SRC)/Peripheral/src/ch32v20x_rcc.c \
               $(SRC)/Peripheral/src/ch32v20x_misc.c
DAP_LDFLAGS := -march=rv32imac -mabi=ilp32 -nostartfiles -TLink.ld -Wl,--gc-sections --specs=nano.specs --specs=nosys.specs

.PHONY: all check check-sdk clean daplink usb-hid-probe usb-hsi-probe usb-dap-isolation usb-dap-native usb-dap-native-runtime usb-dap-debug-a usb-dap-debug-b usb-dap-debug-c usb-dap-debug-d usb-dap-debug-e usb-dap-debug-f usb-dap-debug-g usb-dap-debug-h usb-dap-debug-i usb-dap-debug-j usb-dap-debug-k usb-dap-debug-l usb-dap-debug-n swd-selftest swd-selftest-reimu
all: $(TARGET).hex $(TARGET).bin

daplink: $(DAP_TARGET).hex $(DAP_TARGET).bin

usb-hid-probe: $(USB_HID_PROBE_TARGET).hex $(USB_HID_PROBE_TARGET).bin

usb-dap-isolation: $(USB_DAP_ISOLATION_TARGET).hex $(USB_DAP_ISOLATION_TARGET).bin

usb-dap-native: $(USB_DAP_NATIVE_TARGET).hex $(USB_DAP_NATIVE_TARGET).bin

# Native USBFS transport from usb_hid_probe plus queued CMSIS-DAP runtime.
usb-dap-native-runtime: $(USB_DAP_NATIVE_RUNTIME_TARGET).hex $(USB_DAP_NATIVE_RUNTIME_TARGET).bin

# Bisection images: same sources as usb-dap-native-runtime, partial behavior.
#  a = hooks + BSS only (no Setup, no Service)
#  b = Setup only (no Service)
#  c = Service only (no Setup)
#  d = hooks + BSS + linked (not executed) DAP core
#  e = a + inert flash padding past 8 KiB (RAM layout unchanged)
#  f = a + 512 B RAM shift (endpoint buffers move up)
#  g = a + D+ heartbeat blink (positive control)
#  h = d + D+ heartbeat blink (does the CPU reach main?)
#  i = a + HSI clock + blink (HSI control: no HSE, relaxed flash timing)
#  j = d + HSI clock + blink (decisive: toggles => flash-timing/HSE/PLL)
#  k = a + 3800 B flash pad, ~9.1 KiB file in 9 blocks (size vs blocks vs content)
#  l = d sources + -O2 (same ~10 KiB write, reshuffled bytes: rail-sag vs
#      pattern-sensitive cells; visible => cells, silent => sag (weak))
#  n = a + 5800 B flash pad, ~11.1 KiB file in 11 blocks, no DAP (mirror of
#      l: silent => rail-sag, visible => DAP content)
usb-dap-debug-a: $(USB_DAP_DEBUG_A_TARGET).hex $(USB_DAP_DEBUG_A_TARGET).bin

usb-dap-debug-b: $(USB_DAP_DEBUG_B_TARGET).hex $(USB_DAP_DEBUG_B_TARGET).bin

usb-dap-debug-c: $(USB_DAP_DEBUG_C_TARGET).hex $(USB_DAP_DEBUG_C_TARGET).bin

usb-dap-debug-d: $(USB_DAP_DEBUG_D_TARGET).hex $(USB_DAP_DEBUG_D_TARGET).bin

usb-dap-debug-e: $(USB_DAP_DEBUG_E_TARGET).hex $(USB_DAP_DEBUG_E_TARGET).bin

usb-dap-debug-f: $(USB_DAP_DEBUG_F_TARGET).hex $(USB_DAP_DEBUG_F_TARGET).bin

usb-dap-debug-g: $(USB_DAP_DEBUG_G_TARGET).hex $(USB_DAP_DEBUG_G_TARGET).bin

usb-dap-debug-h: $(USB_DAP_DEBUG_H_TARGET).hex $(USB_DAP_DEBUG_H_TARGET).bin

# SWD self-test images: power-up traffic, no USB, no host. These exist to tell a
# wiring fault from a logic-analyzer fault, and to re-check the pin pair if
# anyone suspects a board revision. See firmware/tools/SWD_SELFTEST.md.
#   swd-selftest        SWCLK/SWDIO on PB13/PB15 -- measured to be this board
#   swd-selftest-reimu  SWCLK/SWDIO on PA5/PA7  -- the reimu branch's pair, kept
#                       so the A/B comparison is still possible
# Both emit the identical frame, so a capture from one is directly comparable to
# the other. Whichever puts the A5 5A A5 A5 signature on H1.7/H1.9 is wired up.
swd-selftest: $(SWD_SELFTEST_TARGET).hex $(SWD_SELFTEST_TARGET).bin

swd-selftest-reimu: $(SWD_SELFTEST_REIMU_TARGET).hex $(SWD_SELFTEST_REIMU_TARGET).bin

clean:
	rm -f $(BUILD)/cirno_gpio_test.* $(BUILD)/cirno_h1_pinmap.* $(BUILD)/cirno_dap.* $(BUILD)/cirno_usb_hid_probe.* $(BUILD)/cirno_usb_dap_isolation.* $(BUILD)/cirno_usb_dap_native.* $(BUILD)/cirno_usb_dap_native_runtime*.* $(BUILD)/cirno_usb_dap_debug_*.* $(BUILD)/cirno_swd_selftest*.*
check-sdk:
	@test -f "$(SDK_DIR)/.git/HEAD" && test "$$(git -C "$(SDK_DIR)" rev-parse HEAD)" = "$(SDK_REVISION)" || \
	 test -f "$(SDK_DIR)/SDK_REVISION" && test "$$(cat "$(SDK_DIR)/SDK_REVISION")" = "$(SDK_REVISION)" || true

$(BUILD):
	mkdir -p "$@"

$(TARGET).elf: $(SOURCES) $(STARTUP) $(HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(CFLAGS) $(SOURCES) $(STARTUP) $(LDFLAGS) -o $@
	$(SIZE) $@

$(TARGET).hex: $(TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(TARGET).bin: $(TARGET).elf
	$(OBJCOPY) -O binary $< $@

# Chain position survey: light selected physical slots at full white. A slot
# that stays dark is a hardware fault rather than a mapping problem.
# Override the surveyed slots with LED_DIAG_SLOTS, e.g. `make led-diag LED_DIAG_SLOTS=0`.
LED_DIAG_TARGET := $(BUILD)/cirno_led_diag
LED_DIAG_SLOTS ?= 0,2,5
LED_DIAG_DEFS := -DCIRNO_LED_DIAG -DCIRNO_LED_DIAG_SLOTS=$(LED_DIAG_SLOTS)

.PHONY: led-diag
led-diag: $(LED_DIAG_TARGET).bin

$(LED_DIAG_TARGET).elf: $(SOURCES) $(STARTUP) $(HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LED_DIAG_DEFS) $(SOURCES) $(STARTUP) $(LDFLAGS) -o $@
	$(SIZE) $@

$(LED_DIAG_TARGET).bin: $(LED_DIAG_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(DAP_TARGET).elf: $(DAP_SOURCES) $(STARTUP) $(wildcard $(DAP_DIR)/*.h) $(wildcard $(CMSIS_DIR)/*.h) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(DAP_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(DAP_TARGET).map -o $@
	$(SIZE) $@

$(DAP_TARGET).hex: $(DAP_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(DAP_TARGET).bin: $(DAP_TARGET).elf
	$(OBJCOPY) -O binary $< $@

USB_HID_PROBE_SOURCES := $(DAP_DIR)/usb_hid_probe_main.c \
                         $(DAP_DIR)/usb_hid_probe_device.c \
                         $(DAP_DIR)/usb_hid_probe_desc.c \
                         $(DAP_DIR)/dap_util.c \
                         $(EXAMPLE)/system_ch32v20x.c \
                         $(SRC)/Peripheral/src/ch32v20x_rcc.c \
                         $(SRC)/Peripheral/src/ch32v20x_misc.c

$(USB_HID_PROBE_TARGET).elf: $(USB_HID_PROBE_SOURCES) $(STARTUP) $(wildcard $(DAP_DIR)/usb_hid_probe_*.h) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(USB_HID_PROBE_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_HID_PROBE_TARGET).map -o $@
	$(SIZE) $@

$(USB_HID_PROBE_TARGET).hex: $(USB_HID_PROBE_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_HID_PROBE_TARGET).bin: $(USB_HID_PROBE_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# HSI-clocked probe for crystal-failure triage: identical application to
# usb-hid-probe, only the system clock source differs (no HSE needed).
USB_HSI_PROBE_TARGET := $(BUILD)/cirno_usb_hsi_probe
USB_HSI_PROBE_SOURCES := $(DAP_DIR)/usb_hid_probe_main.c \
                         $(DAP_DIR)/usb_hid_probe_device.c \
                         $(DAP_DIR)/usb_hid_probe_desc.c \
                         $(DAP_DIR)/dap_util.c \
                         $(DAP_DIR)/system_ch32v20x_hsi.c \
                         $(SRC)/Peripheral/src/ch32v20x_rcc.c \
                         $(SRC)/Peripheral/src/ch32v20x_misc.c

$(USB_HSI_PROBE_TARGET).elf: $(USB_HSI_PROBE_SOURCES) $(STARTUP) $(wildcard $(DAP_DIR)/usb_hid_probe_*.h) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(USB_HSI_PROBE_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_HSI_PROBE_TARGET).map -o $@
	$(SIZE) $@

$(USB_HSI_PROBE_TARGET).hex: $(USB_HSI_PROBE_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_HSI_PROBE_TARGET).bin: $(USB_HSI_PROBE_TARGET).elf
	$(OBJCOPY) -O binary $< $@

usb-hsi-probe: $(USB_HSI_PROBE_TARGET).hex $(USB_HSI_PROBE_TARGET).bin

$(USB_DAP_ISOLATION_TARGET).elf: $(DAP_SOURCES) $(STARTUP) $(wildcard $(DAP_DIR)/*.h) $(wildcard $(CMSIS_DIR)/*.h) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) -DREIMU_SKIP_DAP_SETUP -DREIMU_USB_PROBE_DESCRIPTOR $(DAP_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_ISOLATION_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_ISOLATION_TARGET).hex: $(USB_DAP_ISOLATION_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_ISOLATION_TARGET).bin: $(USB_DAP_ISOLATION_TARGET).elf
	$(OBJCOPY) -O binary $< $@

USB_DAP_NATIVE_SOURCES := $(DAP_DIR)/usb_dap_native_main.c \
                          $(DAP_DIR)/ws2812.c \
                          $(DAP_DIR)/usb_hid_probe_device.c \
                          $(DAP_DIR)/usb_hid_probe_desc.c \
                          $(CMSIS_DIR)/DAP.c \
                          $(CMSIS_DIR)/SW_DP.c \
                          $(CMSIS_DIR)/JTAG_DP.c \
                          $(CMSIS_DIR)/DAP_vendor.c \
                          $(DAP_DIR)/dap_util.c \
                          $(EXAMPLE)/system_ch32v20x.c \
                          $(SRC)/Peripheral/src/ch32v20x_rcc.c \
                          $(SRC)/Peripheral/src/ch32v20x_misc.c

$(USB_DAP_NATIVE_TARGET).elf: $(USB_DAP_NATIVE_SOURCES) $(STARTUP) $(wildcard $(DAP_DIR)/usb_hid_probe_*.h) $(wildcard $(CMSIS_DIR)/*.h) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) -DREIMU_SKIP_DAP_SETUP $(USB_DAP_NATIVE_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_NATIVE_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_NATIVE_TARGET).hex: $(USB_DAP_NATIVE_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_NATIVE_TARGET).bin: $(USB_DAP_NATIVE_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# Boot pattern, so each runtime mode can be flashed and looked at on its own.
# This only picks the starting value; LED_Animation_SetPattern() changes it live.
#   0 = icy dim standby (default)   1 = icy stepped
#   2 = rainbow slow flow           3 = gaming fast flow
#   4 = walking ripple              5 = sparse twinklestar
# Brightness level at power-up, 0-3. Only picks the starting value;
# LED_Animation_AddBrightness() changes it live. Level 1 is the default because
# every value the firmware used before the tables existed was that level's
# number. Each pattern has its own table, so level 0 is genuinely dim.
BRIGHTNESS ?= 1
ifeq ($(BRIGHTNESS),0)
BRIGHTNESS_DEFS := -DCIRNO_BOOT_BRIGHTNESS=0U
else ifeq ($(BRIGHTNESS),1)
BRIGHTNESS_DEFS := -DCIRNO_BOOT_BRIGHTNESS=1U
else ifeq ($(BRIGHTNESS),2)
BRIGHTNESS_DEFS := -DCIRNO_BOOT_BRIGHTNESS=2U
else ifeq ($(BRIGHTNESS),3)
BRIGHTNESS_DEFS := -DCIRNO_BOOT_BRIGHTNESS=3U
else
$(error BRIGHTNESS must be 0, 1, 2 or 3 -- got '$(BRIGHTNESS)')
endif

PATTERN ?= 0
ifeq ($(PATTERN),0)
PATTERN_DEFS := -DCIRNO_BOOT_PATTERN=LED_PATTERNICY
else ifeq ($(PATTERN),1)
PATTERN_DEFS := -DCIRNO_BOOT_PATTERN=LED_PATTERNICY_STEPPED
else ifeq ($(PATTERN),2)
PATTERN_DEFS := -DCIRNO_BOOT_PATTERN=LED_PATTERN_RAINBOW
else ifeq ($(PATTERN),3)
PATTERN_DEFS := -DCIRNO_BOOT_PATTERN=LED_PATTERN_GAMING
else ifeq ($(PATTERN),4)
PATTERN_DEFS := -DCIRNO_BOOT_PATTERN=LED_PATTERN_RIPPLE
else ifeq ($(PATTERN),5)
PATTERN_DEFS := -DCIRNO_BOOT_PATTERN=LED_PATTERN_STAR
else
$(error PATTERN must be 0, 1, 2, 3, 4 or 5 -- got '$(PATTERN)')
endif


USB_DAP_NATIVE_RUNTIME_SOURCES := $(DAP_DIR)/usb_dap_native_runtime_main.c \
                                   $(DAP_DIR)/usb_dap_native_runtime.c \
                                   $(DAP_DIR)/usb_dap_v2.c \
                                   $(DAP_DIR)/led_animation.c \
                                   $(DAP_DIR)/touch_input.c \
                                   $(DAP_DIR)/backlight.c \
                                   $(DAP_DIR)/ws2812.c \
                                  $(DAP_DIR)/usb_hid_probe_device.c \
                                  $(DAP_DIR)/usb_hid_probe_desc.c \
                                  $(CMSIS_DIR)/DAP.c \
                                  $(CMSIS_DIR)/SW_DP.c \
                                  $(CMSIS_DIR)/JTAG_DP.c \
                                  $(CMSIS_DIR)/DAP_vendor.c \
                                  $(DAP_DIR)/dap_util.c \
                                  $(EXAMPLE)/system_ch32v20x.c \
                                  $(SRC)/Peripheral/src/ch32v20x_gpio.c \
                                  $(SRC)/Peripheral/src/ch32v20x_rcc.c \
                                   $(SRC)/Peripheral/src/ch32v20x_adc.c \
                                   $(SRC)/Peripheral/src/ch32v20x_misc.c

# The serial bridge adds two sources and needs the USART driver. Kept out of
# the list above so the runtime image the bench log refers to keeps exactly the
# file set it had; only the vcp target below pulls them in.
USB_DAP_NATIVE_RUNTIME_VCP_SOURCES := $(DAP_DIR)/usb_cdc_acm.c \
                                      $(DAP_DIR)/uart_bridge.c \
                                      $(SRC)/Peripheral/src/ch32v20x_usart.c

# Pulled in only by the diagnostic image, which is the only build that defines
# REIMU_CDC_DIAG. Keeping it out of the list above means every other vcp target
# cannot accidentally pull it in.
USB_DAP_NATIVE_RUNTIME_VCP_DIAG_SOURCES := $(DAP_DIR)/vcp_diag.c

# Pulled in only by the push-test image, which is the only build defining
# REIMU_CDC_PUSH_TEST.
USB_DAP_NATIVE_RUNTIME_VCP_PUSH_SOURCES := $(DAP_DIR)/vcp_push_test.c

# Links the ISR instrumentation into uart_bridge.c, so it needs the bridge too.
USB_DAP_NATIVE_RUNTIME_VCP_TXE_SOURCES := $(DAP_DIR)/vcp_txe_probe.c

USB_DAP_NATIVE_RUNTIME_HEADERS := $(DAP_DIR)/led_animation.h \
                                  $(DAP_DIR)/touch_input.h \
                                  $(DAP_DIR)/backlight.h \
                                  $(DAP_DIR)/usb_dap_v2.h \
                                  $(DAP_DIR)/usb_cdc_acm.h \
                                  $(DAP_DIR)/uart_bridge.h \
                                  $(wildcard $(DAP_DIR)/usb_hid_probe_*.h) \
                                  $(wildcard $(CMSIS_DIR)/*.h)

# REIMU_DAP_V2 adds the CMSIS-DAP v2 (bulk) interface to the same runtime
# image: the HID v1 interface is untouched and keeps interface number 0, and
# the new one arrives as interface 1 on EP3 OUT / EP4 IN. It is a property of
# the runtime image, not of a target, so it goes in every rule that builds
# USB_DAP_NATIVE_RUNTIME_SOURCES -- including the usb-dap-debug-* bisection
# images, which must keep seeing the same RAM layout as the image they bisect.
# The other targets (usb-hid-probe, usb-hsi-probe, daplink, usb-dap-native,
# usb-dap-isolation, the self-tests) do not build usb_dap_v2.c and must not
# define it: without the second interface in the descriptor they would claim
# endpoints they never configure.
RUNTIME_DEFS := -DREIMU_DAP_V2

$(USB_DAP_NATIVE_RUNTIME_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_NATIVE_RUNTIME_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_NATIVE_RUNTIME_TARGET).hex: $(USB_DAP_NATIVE_RUNTIME_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_NATIVE_RUNTIME_TARGET).bin: $(USB_DAP_NATIVE_RUNTIME_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# Virtual serial port image. Same runtime, plus a CDC-ACM interface on EP5 OUT /
# EP6 IN / EP7 IN bridging USART3 (PB10 TX = H1.2, PB11 RX = H1.4 on the reimu
# board) to the host. It is a separate binary on purpose: adding a third
# interface changes the enumeration a host sees, and the plain runtime image is
# the one the bench log's results were measured on.
#   make usb-dap-native-runtime-vcp
#   wchisp flash build/cirno_usb_dap_native_runtime_vcp.bin
USB_DAP_NATIVE_RUNTIME_VCP_TARGET := $(BUILD)/cirno_usb_dap_native_runtime_vcp

.PHONY: usb-dap-native-runtime-vcp
usb-dap-native-runtime-vcp: $(USB_DAP_NATIVE_RUNTIME_VCP_TARGET).hex $(USB_DAP_NATIVE_RUNTIME_VCP_TARGET).bin

$(USB_DAP_NATIVE_RUNTIME_VCP_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_CDC_VCP $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_NATIVE_RUNTIME_VCP_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_NATIVE_RUNTIME_VCP_TARGET).hex: $(USB_DAP_NATIVE_RUNTIME_VCP_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_NATIVE_RUNTIME_VCP_TARGET).bin: $(USB_DAP_NATIVE_RUNTIME_VCP_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# Serial bisection image, the same trick as usb-dap-debug-*: REIMU_CDC_BYPASS_UART
# returns the host's bytes without ever touching USART1, so one flash splits the
# nine-stage bridge path in half.
#   echoes  -> the whole CDC side is good; the silence is in the USART1 half
#              (peripheral, GPIO setup, pin mux, wiring)
#   silent  -> the CDC layer is at fault and the UART is irrelevant
# It is a diagnostic only and must never be flashed by accident: it says nothing
# about the hardware bridge.
USB_DAP_NATIVE_RUNTIME_VCP_DEBUG_TARGET := $(BUILD)/cirno_usb_dap_native_runtime_vcp_debug

.PHONY: usb-dap-native-runtime-vcp-debug
usb-dap-native-runtime-vcp-debug: $(USB_DAP_NATIVE_RUNTIME_VCP_DEBUG_TARGET).hex $(USB_DAP_NATIVE_RUNTIME_VCP_DEBUG_TARGET).bin

$(USB_DAP_NATIVE_RUNTIME_VCP_DEBUG_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_CDC_VCP -DREIMU_CDC_BYPASS_UART $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_NATIVE_RUNTIME_VCP_DEBUG_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_NATIVE_RUNTIME_VCP_DEBUG_TARGET).hex: $(USB_DAP_NATIVE_RUNTIME_VCP_DEBUG_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_NATIVE_RUNTIME_VCP_DEBUG_TARGET).bin: $(USB_DAP_NATIVE_RUNTIME_VCP_DEBUG_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# Second serial bisection image: REIMU_CDC_UART_SELFTEST keeps the USART1 transmit
# ring full of a repeating marker and forwards every received byte to the host,
# reading nothing from it. So anything the host sees came out of PA9, across the
# wire, and back into PA10. Needs no oscilloscope.
#   marker seen -> USART1, the pin pair and the wire are all good, so the fault
#                  is in the ring plumbing between the host and the UART
#   silence     -> USART1 is not shifting bits out, or nothing reaches PA10
USB_DAP_NATIVE_RUNTIME_VCP_SELFTEST_TARGET := $(BUILD)/cirno_usb_dap_native_runtime_vcp_selftest

.PHONY: usb-dap-native-runtime-vcp-selftest
usb-dap-native-runtime-vcp-selftest: $(USB_DAP_NATIVE_RUNTIME_VCP_SELFTEST_TARGET).hex $(USB_DAP_NATIVE_RUNTIME_VCP_SELFTEST_TARGET).bin

$(USB_DAP_NATIVE_RUNTIME_VCP_SELFTEST_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_CDC_VCP -DREIMU_CDC_UART_SELFTEST $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_NATIVE_RUNTIME_VCP_SELFTEST_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_NATIVE_RUNTIME_VCP_SELFTEST_TARGET).hex: $(USB_DAP_NATIVE_RUNTIME_VCP_SELFTEST_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_NATIVE_RUNTIME_VCP_SELFTEST_TARGET).bin: $(USB_DAP_NATIVE_RUNTIME_VCP_SELFTEST_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# Third serial bisection image: REIMU_CDC_DIAG reports, over the serial port, the
# PA9/PA10 configuration nibbles, USART1's CTLR1/STATR/STAT2, and the result of
# driving PA9 low then high and sampling PA10 after each. The drive-and-read-back
# test is what separates "the pin pair and the wire are innocent" from "the short
# or the pin identities are wrong", with no oscilloscope involved.
USB_DAP_NATIVE_RUNTIME_VCP_DIAG_TARGET := $(BUILD)/cirno_usb_dap_native_runtime_vcp_diag

.PHONY: usb-dap-native-runtime-vcp-diag
usb-dap-native-runtime-vcp-diag: $(USB_DAP_NATIVE_RUNTIME_VCP_DIAG_TARGET).hex $(USB_DAP_NATIVE_RUNTIME_VCP_DIAG_TARGET).bin

$(USB_DAP_NATIVE_RUNTIME_VCP_DIAG_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_DIAG_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_CDC_VCP -DREIMU_CDC_DIAG $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_DIAG_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_NATIVE_RUNTIME_VCP_DIAG_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_NATIVE_RUNTIME_VCP_DIAG_TARGET).hex: $(USB_DAP_NATIVE_RUNTIME_VCP_DIAG_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_NATIVE_RUNTIME_VCP_DIAG_TARGET).bin: $(USB_DAP_NATIVE_RUNTIME_VCP_DIAG_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# Fourth serial bisection image: REIMU_CDC_PUSH_TEST pushes a PUSH-prefixed frame
# on a timer, reading nothing from the host, while otherwise using the ordinary
# ring and endpoint path. It exists because bypass echoes 9/10 while diag and
# selftest push nothing, and those two differ in exactly one property: whether a
# host write supplied the bytes.
#   frames seen -> pushing on a timer is fine, so the fault is inside diag
#   silence     -> pushing without a host write never works, and the 9/10 from
#                  bypass is only about the round trip
USB_DAP_NATIVE_RUNTIME_VCP_PUSH_TARGET := $(BUILD)/cirno_usb_dap_native_runtime_vcp_push

.PHONY: usb-dap-native-runtime-vcp-push
usb-dap-native-runtime-vcp-push: $(USB_DAP_NATIVE_RUNTIME_VCP_PUSH_TARGET).hex $(USB_DAP_NATIVE_RUNTIME_VCP_PUSH_TARGET).bin

$(USB_DAP_NATIVE_RUNTIME_VCP_PUSH_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_PUSH_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_CDC_VCP -DREIMU_CDC_PUSH_TEST $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_PUSH_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_NATIVE_RUNTIME_VCP_PUSH_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_NATIVE_RUNTIME_VCP_PUSH_TARGET).hex: $(USB_DAP_NATIVE_RUNTIME_VCP_PUSH_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_NATIVE_RUNTIME_VCP_PUSH_TARGET).bin: $(USB_DAP_NATIVE_RUNTIME_VCP_PUSH_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# Fifth serial bisection image: the diag report with drive_probe() compiled out.
# diag delivers 0 bytes while push_test delivers hundreds over the same ring and
# endpoint, and drive_probe() is the only thing diag does that push_test does
# not -- it read-modify-writes the whole CFGHR register. This image keeps the
# register readout (PA9/PA10 config nibbles, USART1 CTLR1/STATR/BRR, which is
# what the USART1 investigation needs) and drops the pin perturbation.
#   report arrives -> drive_probe() was the thing breaking it
#   still silent   -> the fault is elsewhere, and the readout never even shipped
# Sixth serial bisection image: keeps the TX ring fed and reports the ISR's own
# counts. diag established that USART1 is configured correctly and idle-empty,
# yet selftest -- which fills that ring -- puts nothing on PA9. "The drain is
# broken" hides two unrelated faults: an interrupt that never fires, and one
# that fires without draining. Only the counters tell them apart, and the error
# branch's bare return (it skips the TXE branch entirely) is the specific
# candidate the second case would confirm.
#   isr_count 0                    -> interrupt not delivered at all
#   drained 0, ring full, err > 0  -> drained nowhere: the error-return path
#   drained > 0                    -> drain works; fault is at the pin or wire
USB_DAP_NATIVE_RUNTIME_VCP_DIAGND_TARGET := $(BUILD)/cirno_usb_dap_native_runtime_vcp_diagnd

.PHONY: usb-dap-native-runtime-vcp-diagnd
usb-dap-native-runtime-vcp-diagnd: $(USB_DAP_NATIVE_RUNTIME_VCP_DIAGND_TARGET).hex $(USB_DAP_NATIVE_RUNTIME_VCP_DIAGND_TARGET).bin

$(USB_DAP_NATIVE_RUNTIME_VCP_DIAGND_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_DIAG_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_CDC_VCP -DREIMU_CDC_DIAG -DREIMU_CDC_DIAG_NO_DRIVE $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_DIAG_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_NATIVE_RUNTIME_VCP_DIAGND_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_NATIVE_RUNTIME_VCP_DIAGND_TARGET).hex: $(USB_DAP_NATIVE_RUNTIME_VCP_DIAGND_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_NATIVE_RUNTIME_VCP_DIAGND_TARGET).bin: $(USB_DAP_NATIVE_RUNTIME_VCP_DIAGND_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(USB_DAP_DEBUG_A_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_RT_NO_DAP $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_DEBUG_A_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_DEBUG_A_TARGET).hex: $(USB_DAP_DEBUG_A_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_DEBUG_A_TARGET).bin: $(USB_DAP_DEBUG_A_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(USB_DAP_DEBUG_B_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_RT_SETUP_ONLY $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_DEBUG_B_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_DEBUG_B_TARGET).hex: $(USB_DAP_DEBUG_B_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_DEBUG_B_TARGET).bin: $(USB_DAP_DEBUG_B_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(USB_DAP_DEBUG_C_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_RT_SERVICE_ONLY $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_DEBUG_C_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_DEBUG_C_TARGET).hex: $(USB_DAP_DEBUG_C_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_DEBUG_C_TARGET).bin: $(USB_DAP_DEBUG_C_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(USB_DAP_DEBUG_D_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_RT_NO_DAP -DREIMU_RT_LINK_CORE $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_DEBUG_D_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_DEBUG_D_TARGET).hex: $(USB_DAP_DEBUG_D_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_DEBUG_D_TARGET).bin: $(USB_DAP_DEBUG_D_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(USB_DAP_DEBUG_E_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_RT_NO_DAP -DREIMU_RT_PAD_FLASH $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_DEBUG_E_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_DEBUG_E_TARGET).hex: $(USB_DAP_DEBUG_E_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_DEBUG_E_TARGET).bin: $(USB_DAP_DEBUG_E_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(USB_DAP_DEBUG_F_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_RT_NO_DAP -DREIMU_RT_PAD_RAM $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_DEBUG_F_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_DEBUG_F_TARGET).hex: $(USB_DAP_DEBUG_F_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_DEBUG_F_TARGET).bin: $(USB_DAP_DEBUG_F_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(USB_DAP_DEBUG_G_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_RT_NO_DAP -DREIMU_RT_BLINK $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_DEBUG_G_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_DEBUG_G_TARGET).hex: $(USB_DAP_DEBUG_G_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_DEBUG_G_TARGET).bin: $(USB_DAP_DEBUG_G_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(USB_DAP_DEBUG_H_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_RT_NO_DAP -DREIMU_RT_LINK_CORE -DREIMU_RT_BLINK $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_DEBUG_H_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_DEBUG_H_TARGET).hex: $(USB_DAP_DEBUG_H_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_DEBUG_H_TARGET).bin: $(USB_DAP_DEBUG_H_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# HSI-clocked runtime sources: same list, SDK system file swapped for HSI.
USB_DAP_DEBUG_HSI_SOURCES := $(filter-out $(EXAMPLE)/system_ch32v20x.c,$(USB_DAP_NATIVE_RUNTIME_SOURCES)) $(DAP_DIR)/system_ch32v20x_hsi.c

$(USB_DAP_DEBUG_I_TARGET).elf: $(USB_DAP_DEBUG_HSI_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_RT_NO_DAP -DREIMU_RT_BLINK $(USB_DAP_DEBUG_HSI_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_DEBUG_I_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_DEBUG_I_TARGET).hex: $(USB_DAP_DEBUG_I_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_DEBUG_I_TARGET).bin: $(USB_DAP_DEBUG_I_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(USB_DAP_DEBUG_J_TARGET).elf: $(USB_DAP_DEBUG_HSI_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_RT_NO_DAP -DREIMU_RT_LINK_CORE -DREIMU_RT_BLINK $(USB_DAP_DEBUG_HSI_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_DEBUG_J_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_DEBUG_J_TARGET).hex: $(USB_DAP_DEBUG_J_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_DEBUG_J_TARGET).bin: $(USB_DAP_DEBUG_J_TARGET).elf
	$(OBJCOPY) -O binary $< $@

usb-dap-debug-i: $(USB_DAP_DEBUG_I_TARGET).hex $(USB_DAP_DEBUG_I_TARGET).bin

usb-dap-debug-j: $(USB_DAP_DEBUG_J_TARGET).hex $(USB_DAP_DEBUG_J_TARGET).bin

$(USB_DAP_DEBUG_K_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_RT_NO_DAP -DREIMU_RT_PAD_BIG $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_DEBUG_K_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_DEBUG_K_TARGET).hex: $(USB_DAP_DEBUG_K_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_DEBUG_K_TARGET).bin: $(USB_DAP_DEBUG_K_TARGET).elf
	$(OBJCOPY) -O binary $< $@

usb-dap-debug-k: $(USB_DAP_DEBUG_K_TARGET).hex $(USB_DAP_DEBUG_K_TARGET).bin

# -O2 reshuffle of the d image: same sources/flags except optimization.
DAP_CFLAGS_O2 := $(filter-out -Os,$(DAP_CFLAGS)) -O2

$(USB_DAP_DEBUG_L_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS_O2) $(RUNTIME_DEFS) -DREIMU_RT_NO_DAP -DREIMU_RT_LINK_CORE $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_DEBUG_L_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_DEBUG_L_TARGET).hex: $(USB_DAP_DEBUG_L_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_DEBUG_L_TARGET).bin: $(USB_DAP_DEBUG_L_TARGET).elf
	$(OBJCOPY) -O binary $< $@

usb-dap-debug-l: $(USB_DAP_DEBUG_L_TARGET).hex $(USB_DAP_DEBUG_L_TARGET).bin

$(USB_DAP_DEBUG_N_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_RT_NO_DAP -DREIMU_RT_PAD_HUGE $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_DEBUG_N_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_DEBUG_N_TARGET).hex: $(USB_DAP_DEBUG_N_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_DEBUG_N_TARGET).bin: $(USB_DAP_DEBUG_N_TARGET).elf
	$(OBJCOPY) -O binary $< $@

usb-dap-debug-n: $(USB_DAP_DEBUG_N_TARGET).hex $(USB_DAP_DEBUG_N_TARGET).bin

# SWD clock for the self-test images. 100 kHz is the default so that even a
# 1 MS/s analyzer gets ten samples per clock; raise it to match a real DAPLink
# session once the wiring is known to be good.
SWDCLOCK ?= 100000
ifneq ($(words $(SWDCLOCK)),1)
$(error SWDCLOCK must be a single number of Hz -- got '$(SWDCLOCK)')
endif
ifneq ($(filter $(SWDCLOCK),$(shell echo $(SWDCLOCK) | tr -cd '0-9')),$(SWDCLOCK))
$(error SWDCLOCK must be a decimal number of Hz -- got '$(SWDCLOCK)')
endif
ifneq ($(shell test '$(SWDCLOCK)' -gt 0 2>/dev/null && echo ok),ok)
$(error SWDCLOCK must be greater than zero -- got '$(SWDCLOCK)')
endif
SWD_SELFTEST_CLOCK_DEFS := -DSWD_SELFTEST_CLOCK=$(SWDCLOCK)U

# No USB driver, no LED animation, no host: the DAP core plus the GPIO and
# clock sources, which is all the self-test drives.
SWD_SELFTEST_SOURCES := $(DAP_DIR)/swd_selftest_main.c \
                       $(DAP_DIR)/ws2812.c \
                       $(CMSIS_DIR)/DAP.c \
                       $(CMSIS_DIR)/SW_DP.c \
                       $(CMSIS_DIR)/JTAG_DP.c \
                       $(CMSIS_DIR)/DAP_vendor.c \
                       $(DAP_DIR)/dap_util.c \
                       $(EXAMPLE)/system_ch32v20x.c \
                       $(SRC)/Peripheral/src/ch32v20x_gpio.c \
                       $(SRC)/Peripheral/src/ch32v20x_rcc.c \
                       $(SRC)/Peripheral/src/ch32v20x_misc.c

SWD_SELFTEST_HEADERS := $(DAP_DIR)/ws2812.h $(wildcard $(CMSIS_DIR)/*.h)

$(SWD_SELFTEST_TARGET).elf: $(SWD_SELFTEST_SOURCES) $(STARTUP) $(SWD_SELFTEST_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(SWD_SELFTEST_CLOCK_DEFS) $(SWD_SELFTEST_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(SWD_SELFTEST_TARGET).map -o $@
	$(SIZE) $@

$(SWD_SELFTEST_TARGET).hex: $(SWD_SELFTEST_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(SWD_SELFTEST_TARGET).bin: $(SWD_SELFTEST_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(SWD_SELFTEST_REIMU_TARGET).elf: $(SWD_SELFTEST_SOURCES) $(STARTUP) $(SWD_SELFTEST_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(SWD_SELFTEST_CLOCK_DEFS) -DSWD_PINS_REIMU $(SWD_SELFTEST_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(SWD_SELFTEST_REIMU_TARGET).map -o $@
	$(SIZE) $@

$(SWD_SELFTEST_REIMU_TARGET).hex: $(SWD_SELFTEST_REIMU_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(SWD_SELFTEST_REIMU_TARGET).bin: $(SWD_SELFTEST_REIMU_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# Touch self-test images. No USB, no host, no animation module: the ADC touch
# driver, the backlight driver and the WS2812 sender, and nothing else that
# could contend for the strip or the frame clock. The only job is to put the
# three measured numbers somewhere a person can read them off, so that
# TOUCH_THRESHOLD can be set from the board instead of guessed.
#   touch-selftest           the live view: the largest delta across the three
#                            pads, as a 12-bit bar (see firmware/tools/
#                            TOUCH_SELFTEST.md)
#   touch-selftest-baseline  a frozen per-pad sweep of the power-up baselines,
#                            one second per pad. Same source, one -D, so the
#                            two images cannot disagree about how a reading is
#                            turned into a number.
TOUCH_SELFTEST_TARGET := $(BUILD)/cirno_touch_selftest
TOUCH_SELFTEST_BASELINE_TARGET := $(BUILD)/cirno_touch_selftest_baseline

.PHONY: touch-selftest touch-selftest-baseline
touch-selftest: $(TOUCH_SELFTEST_TARGET).hex $(TOUCH_SELFTEST_TARGET).bin

touch-selftest-baseline: $(TOUCH_SELFTEST_BASELINE_TARGET).hex $(TOUCH_SELFTEST_BASELINE_TARGET).bin

# led_animation.c is deliberately absent. Its WS2812_Show() is the one
# sanctioned send point and its frame clock is the one sanctioned timebase;
# linking either would put a second writer on the colour buffer, which is
# exactly what this image has to avoid while it is displaying a number.
# touch_input.c pulls in the LED actions through Touch_Input_Service(), which
# the image never calls -- it uses Touch_Input_Poll() instead -- and
# --gc-sections drops the rest.
TOUCH_SELFTEST_SOURCES := $(DAP_DIR)/touch_selftest_main.c \
                          $(DAP_DIR)/touch_input.c \
                          $(DAP_DIR)/backlight.c \
                          $(DAP_DIR)/ws2812.c \
                          $(DAP_DIR)/dap_util.c \
                          $(EXAMPLE)/system_ch32v20x.c \
                          $(SRC)/Peripheral/src/ch32v20x_gpio.c \
                          $(SRC)/Peripheral/src/ch32v20x_rcc.c \
                          $(SRC)/Peripheral/src/ch32v20x_adc.c \
                          $(SRC)/Peripheral/src/ch32v20x_misc.c

TOUCH_SELFTEST_HEADERS := $(DAP_DIR)/touch_input.h \
                          $(DAP_DIR)/backlight.h \
                          $(DAP_DIR)/ws2812.h

$(TOUCH_SELFTEST_TARGET).elf: $(TOUCH_SELFTEST_SOURCES) $(STARTUP) $(TOUCH_SELFTEST_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(TOUCH_SELFTEST_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(TOUCH_SELFTEST_TARGET).map -o $@
	$(SIZE) $@

$(TOUCH_SELFTEST_TARGET).hex: $(TOUCH_SELFTEST_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(TOUCH_SELFTEST_TARGET).bin: $(TOUCH_SELFTEST_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(TOUCH_SELFTEST_BASELINE_TARGET).elf: $(TOUCH_SELFTEST_SOURCES) $(STARTUP) $(TOUCH_SELFTEST_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) -DTOUCH_SELFTEST_FROZEN_BASELINE $(TOUCH_SELFTEST_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(TOUCH_SELFTEST_BASELINE_TARGET).map -o $@
	$(SIZE) $@

$(TOUCH_SELFTEST_BASELINE_TARGET).hex: $(TOUCH_SELFTEST_BASELINE_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(TOUCH_SELFTEST_BASELINE_TARGET).bin: $(TOUCH_SELFTEST_BASELINE_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# H1 pin map survey: one square wave frequency per header pad, no USB and no
# host. Measures the pin map instead of inferring it from the netlist, which is
# where H1.7 = CLK_O and H1.11 = DIR_O came from until now -- neither was ever
# checked against the physical part. See firmware/tools/H1_PINMAP.md.
PINMAP_TARGET := $(BUILD)/cirno_h1_pinmap

.PHONY: h1-pinmap
h1-pinmap: $(PINMAP_TARGET).bin

$(PINMAP_TARGET).elf: $(DAP_DIR)/h1_pinmap_main.c $(STARTUP) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) -nostartfiles $(DAP_DIR)/h1_pinmap_main.c \
		$(EXAMPLE)/system_ch32v20x.c $(SRC)/Peripheral/src/ch32v20x_gpio.c \
		$(SRC)/Peripheral/src/ch32v20x_rcc.c $(STARTUP) $(DAP_LDFLAGS) \
		-Wl,-Map=$(PINMAP_TARGET).map -o $@
	$(SIZE) $@

$(PINMAP_TARGET).bin: $(PINMAP_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# The runtime sources are syntax-checked twice, with and without RUNTIME_DEFS:
# every one of the v2 interface's #ifdefs lives in a file the other targets
# share, so a check that only ever sees one variant proves nothing about the
# other.
check: check-sdk
	$(CC) $(CPPFLAGS) $(CFLAGS) -fsyntax-only $(SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) -fsyntax-only $(DAP_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) -fsyntax-only $(USB_HID_PROBE_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) -fsyntax-only $(USB_DAP_NATIVE_RUNTIME_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -fsyntax-only $(USB_DAP_NATIVE_RUNTIME_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_CDC_VCP -fsyntax-only $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(SWD_SELFTEST_CLOCK_DEFS) -fsyntax-only $(SWD_SELFTEST_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(SWD_SELFTEST_CLOCK_DEFS) -DSWD_PINS_REIMU -fsyntax-only $(SWD_SELFTEST_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) -fsyntax-only $(TOUCH_SELFTEST_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) -DTOUCH_SELFTEST_FROZEN_BASELINE -fsyntax-only $(TOUCH_SELFTEST_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) -nostartfiles -fsyntax-only $(DAP_DIR)/h1_pinmap_main.c

# TXE probe image, built last so its .bin rule is not interrupted by the
# diagnd rules above.
USB_DAP_NATIVE_RUNTIME_VCP_TXE_TARGET := $(BUILD)/cirno_usb_dap_native_runtime_vcp_txe

.PHONY: usb-dap-native-runtime-vcp-txe
usb-dap-native-runtime-vcp-txe: $(USB_DAP_NATIVE_RUNTIME_VCP_TXE_TARGET).hex $(USB_DAP_NATIVE_RUNTIME_VCP_TXE_TARGET).bin

$(USB_DAP_NATIVE_RUNTIME_VCP_TXE_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_TXE_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_CDC_VCP -DREIMU_CDC_TXE_PROBE $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_TXE_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_NATIVE_RUNTIME_VCP_TXE_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_NATIVE_RUNTIME_VCP_TXE_TARGET).hex: $(USB_DAP_NATIVE_RUNTIME_VCP_TXE_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_NATIVE_RUNTIME_VCP_TXE_TARGET).bin: $(USB_DAP_NATIVE_RUNTIME_VCP_TXE_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# NOARM variant: reports the TXE-arrival counters but never enables the TXE
# interrupt. Built because every txe_probe build goes silent while push_test
# and diagnd (both never-arm) report fine; removing only the arming decides
# whether the silence is caused by the arming or by the probe code itself.
USB_DAP_NATIVE_RUNTIME_VCP_TXENO_TARGET := $(BUILD)/cirno_usb_dap_native_runtime_vcp_txeno

.PHONY: usb-dap-native-runtime-vcp-txeno
usb-dap-native-runtime-vcp-txeno: $(USB_DAP_NATIVE_RUNTIME_VCP_TXENO_TARGET).hex $(USB_DAP_NATIVE_RUNTIME_VCP_TXENO_TARGET).bin

$(USB_DAP_NATIVE_RUNTIME_VCP_TXENO_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_TXE_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_CDC_VCP -DREIMU_CDC_TXE_PROBE -DREIMU_CDC_TXE_NOARM $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_TXE_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_NATIVE_RUNTIME_VCP_TXENO_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_NATIVE_RUNTIME_VCP_TXENO_TARGET).hex: $(USB_DAP_NATIVE_RUNTIME_VCP_TXENO_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_NATIVE_RUNTIME_VCP_TXENO_TARGET).bin: $(USB_DAP_NATIVE_RUNTIME_VCP_TXENO_TARGET).elf
	$(OBJCOPY) -O binary $< $@


# TXEFIX variant: the error branch clears ORE/FE/NE with the SDK's own STATR
# write, while keeping the original return. This isolates the user's selected
# A experiment (clear the error flags) from the separate, riskier control-flow
# change that would fall through into RXNE/TXE using a stale STAT snapshot.
USB_DAP_NATIVE_RUNTIME_VCP_TXEFIX_TARGET := $(BUILD)/cirno_usb_dap_native_runtime_vcp_txefix

.PHONY: usb-dap-native-runtime-vcp-txefix
usb-dap-native-runtime-vcp-txefix: $(USB_DAP_NATIVE_RUNTIME_VCP_TXEFIX_TARGET).hex $(USB_DAP_NATIVE_RUNTIME_VCP_TXEFIX_TARGET).bin

$(USB_DAP_NATIVE_RUNTIME_VCP_TXEFIX_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_CDC_VCP -DREIMU_CDC_TXEFIX $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_NATIVE_RUNTIME_VCP_TXEFIX_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_NATIVE_RUNTIME_VCP_TXEFIX_TARGET).hex: $(USB_DAP_NATIVE_RUNTIME_VCP_TXEFIX_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_NATIVE_RUNTIME_VCP_TXEFIX_TARGET).bin: $(USB_DAP_NATIVE_RUNTIME_VCP_TXEFIX_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# Combined TXE diagnosis and clear-only fix image. It keeps the ISR counters
# from the probe while applying only the SDK STATR write. The long pre-arm
# window is intentional; see vcp_txe_probe.h.
USB_DAP_NATIVE_RUNTIME_VCP_TXEFIX_PROBE_TARGET := $(BUILD)/cirno_usb_dap_native_runtime_vcp_txefix_probe

.PHONY: usb-dap-native-runtime-vcp-txefix-probe
usb-dap-native-runtime-vcp-txefix-probe: $(USB_DAP_NATIVE_RUNTIME_VCP_TXEFIX_PROBE_TARGET).hex $(USB_DAP_NATIVE_RUNTIME_VCP_TXEFIX_PROBE_TARGET).bin

$(USB_DAP_NATIVE_RUNTIME_VCP_TXEFIX_PROBE_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_TXE_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_CDC_VCP -DREIMU_CDC_TXE_PROBE -DREIMU_CDC_TXEFIX $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_TXE_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_NATIVE_RUNTIME_VCP_TXEFIX_PROBE_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_NATIVE_RUNTIME_VCP_TXEFIX_PROBE_TARGET).hex: $(USB_DAP_NATIVE_RUNTIME_VCP_TXEFIX_PROBE_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_NATIVE_RUNTIME_VCP_TXEFIX_PROBE_TARGET).bin: $(USB_DAP_NATIVE_RUNTIME_VCP_TXEFIX_PROBE_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# Fallthrough-only control image: keep the original DATAR/STATR read pair and
# remove only the error-branch return. This isolates ISR control flow from the
# clear-write experiment, which produced no pre-arm reports.
USB_DAP_NATIVE_RUNTIME_VCP_TXEFALL_TARGET := $(BUILD)/cirno_usb_dap_native_runtime_vcp_txefall

.PHONY: usb-dap-native-runtime-vcp-txefall
usb-dap-native-runtime-vcp-txefall: $(USB_DAP_NATIVE_RUNTIME_VCP_TXEFALL_TARGET).hex $(USB_DAP_NATIVE_RUNTIME_VCP_TXEFALL_TARGET).bin

$(USB_DAP_NATIVE_RUNTIME_VCP_TXEFALL_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_TXE_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_CDC_VCP -DREIMU_CDC_TXE_PROBE -DREIMU_CDC_PROBE_FALLTHROUGH -DREIMU_CDC_TXE_PROBE_FALLTHROUGH $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_TXE_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_NATIVE_RUNTIME_VCP_TXEFALL_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_NATIVE_RUNTIME_VCP_TXEFALL_TARGET).hex: $(USB_DAP_NATIVE_RUNTIME_VCP_TXEFALL_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_NATIVE_RUNTIME_VCP_TXEFALL_TARGET).bin: $(USB_DAP_NATIVE_RUNTIME_VCP_TXEFALL_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# Host-triggered TXE probe: reports the disarmed control phase until the host
# writes TXE_TRIGGER_BYTE, then arms exactly once. This removes reset/open timing
# from the TXE experiment.
USB_DAP_NATIVE_RUNTIME_VCP_TXETRIG_TARGET := $(BUILD)/cirno_usb_dap_native_runtime_vcp_txetrig

.PHONY: usb-dap-native-runtime-vcp-txetrig
usb-dap-native-runtime-vcp-txetrig: $(USB_DAP_NATIVE_RUNTIME_VCP_TXETRIG_TARGET).hex $(USB_DAP_NATIVE_RUNTIME_VCP_TXETRIG_TARGET).bin

$(USB_DAP_NATIVE_RUNTIME_VCP_TXETRIG_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_TXE_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_CDC_VCP -DREIMU_CDC_TXE_PROBE -DREIMU_CDC_TXE_HOST_TRIGGER $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_TXE_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_NATIVE_RUNTIME_VCP_TXETRIG_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_NATIVE_RUNTIME_VCP_TXETRIG_TARGET).hex: $(USB_DAP_NATIVE_RUNTIME_VCP_TXETRIG_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_NATIVE_RUNTIME_VCP_TXETRIG_TARGET).bin: $(USB_DAP_NATIVE_RUNTIME_VCP_TXETRIG_TARGET).elf
	$(OBJCOPY) -O binary $< $@
