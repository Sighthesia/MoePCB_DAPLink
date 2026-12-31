SDK_REPOSITORY := https://github.com/openwch/ch32v20x
SDK_REVISION := baef0054588f4826548429ff4e7a9257d752ef2f
SDK_DIR ?= ../vendor/ch32v20x
# External WCH BLE stack package (bluetooth-wireless-link Task 1 boundary).
# Not vendored: point BLE_SDK_DIR at a locally supplied, audited package;
# see firmware/tools/BLE_SDK_LAYOUT.md. Only new BLE targets may read it --
# ordinary (non-BLE) targets never depend on check-ble-sdk.
BLE_SDK_DIR ?= ../vendor/ch32v20x/EVT/EXAM/BLE/LIB
BLE_SYMBOL_CONTRACT ?= $(CURDIR)/tools/ble_symbol_contract.txt
CROSS_COMPILE ?= riscv-none-embed-
CC := $(CROSS_COMPILE)gcc
OBJCOPY := $(CROSS_COMPILE)objcopy
SIZE := $(CROSS_COMPILE)size
# Every handler installed in the vector table must be able to leave the trap
# with `mret`. This toolchain silently ignores WCH's
# `interrupt("WCH-Interrupt-fast")` attribute, which is how the baseband bridge
# shipped as a bare tail call into BB_IRQLibHandler and killed the board on the
# first radio interrupt. Run by every BLE image rule and by `check-ble-irq`.
IRQ_MRET_CHECK := python3 tools/check_irq_mret.py \
                  --objdump $(CROSS_COMPILE)objdump --readelf $(CROSS_COMPILE)readelf
# Vendor HAL/RTC.c defines RTCAlarm_IRQHandler in the same attribute-ignored
# shape. No image in this repo can enter it: the only code that enables
# RTCAlarm_IRQn is SLEEP_Init() in vendor HAL/SLEEP.c, nothing here calls it,
# and its code is therefore garbage-collected out of the image (verify with
# `nm <image>.elf | grep -i sleep`). Allowed explicitly, for the two images
# that compile the vendor HAL, so the exception shows up in every build log.
RTCALARM_IRQ_ALLOW := --allow RTCAlarm_IRQHandler
SRC := $(SDK_DIR)/EVT/EXAM/SRC
DEBUG := $(SDK_DIR)/EVT/EXAM/SRC/Debug
EXAMPLE := $(SDK_DIR)/EVT/EXAM/GPIO/GPIO_Toggle/User
BUILD := build
ifeq ($(NEARBY),1)
override BUILD := build/nearby
else ifneq ($(FIXED_PEER),)
override BUILD := build/partner-$(FIXED_PEER)
endif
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

# Target board profile: cirno (default) or reimu (2026-12-30 netlist).
# Passing BOARD=reimu selects Reimu's pin map, dual-chain 12-LED WS2812 driver,
# USART3 DMA bridge, 4 touch pads, no PA6 backlight, and "Reimu" USB strings.
BOARD ?= cirno
ifeq ($(BOARD),cirno)
BOARD_DEFS := -DBOARD_CIRNO
BOARD_PREFIX := cirno
SWDPINS ?= cirno
else ifeq ($(BOARD),reimu)
BOARD_DEFS := -DBOARD_REIMU
BOARD_PREFIX := reimu
SWDPINS ?= reimu
else
$(error BOARD must be cirno or reimu -- got '$(BOARD)')
endif

# Which MCU pins carry SWD on this board. Measured on 2026-09-28: driving each
# pin to a static level through the firmware makes the matching H1 pad follow
# exactly, and a real DAP transaction puts a clock on H1.7 and one data pulse per
# 110-clock frame on H1.9. That settles the disagreement between the two
# netlists in favour of PB13/PB15, which is what Netlist_CirnoMoePCB_..._2026-09-27
# wires to the header. See the "SWD 引脚已实测确认" section of AGENTS.md.
# SWDPINS=reimu selects PA5/PA7, the pair Netlist_ReimuMoePCB_..._2026-12-30 uses.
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
USB_DAP_NATIVE_RUNTIME_TARGET := $(BUILD)/$(BOARD_PREFIX)_usb_dap_native_runtime$(SWDPIN_SUFFIX)
DAP_DIR := dap
CMSIS_DIR := cmsis_dap
BLE_LINKER_SCRIPT := Link_ble.ld
BLE_SCHEDULER_SOURCE := $(BLE_SDK_DIR)/ble_task_scheduler.S
BLE_SDK_CPPFLAGS := -I$(BLE_SDK_DIR)
BLE_SDK_LDFLAGS := -L$(BLE_SDK_DIR) -lwchble -lgcc
BLE_SELFTEST_SYMBOL_FLAGS := \
    -Wl,--undefined=BLE_LibInit \
    -Wl,--undefined=TMOS_SystemProcess \
    -Wl,--undefined=TMOS_ProcessEventRegister \
    -Wl,--undefined=TMOS_IrqProcessRegister \
    -Wl,--undefined=GAPRole_PeripheralInit \
    -Wl,--undefined=GAPRole_CentralInit \
    -Wl,--undefined=GATTServApp_RegisterService \
    -Wl,--undefined=GATT_Notification \
    -Wl,--undefined=LLE_IRQLibHandler
BLE_ADAPTER_SOURCES := $(DAP_DIR)/moepcb_link_protocol.c \
                         $(DAP_DIR)/moepcb_ble_freestanding.c \
                         $(DAP_DIR)/moepcb_ble_wch_runtime.c \
                         $(DAP_DIR)/moepcb_ble_wch.c \
                         $(DAP_DIR)/moepcb_ble_profile.c \
                         $(DAP_DIR)/moepcb_ble_transport.c \
                         $(DAP_DIR)/moepcb_ble_peer.c \
                         $(DAP_DIR)/moepcb_ble_central.c \
                         $(DAP_DIR)/moepcb_wireless_link.c
BLE_ADAPTER_HEADERS := $(DAP_DIR)/moepcb_ble_config.h $(DAP_DIR)/moepcb_ble_wch.h \
                       $(DAP_DIR)/moepcb_ble_profile.h $(DAP_DIR)/moepcb_ble_transport.h \
                       $(DAP_DIR)/moepcb_ble_peer.h $(DAP_DIR)/moepcb_ble_central.h \
                       $(DAP_DIR)/moepcb_link_protocol.h $(DAP_DIR)/moepcb_wireless_link.h
BLE_ADAPTER_HEADERS += $(DAP_DIR)/moepcb_nearby.h $(DAP_DIR)/moepcb_partner.h
ifeq ($(NEARBY),1)
BLE_ADAPTER_SOURCES += $(DAP_DIR)/moepcb_ble_peerscan.c $(DAP_DIR)/moepcb_nearby.c
BLE_SDK_CPPFLAGS += -DMOEPCB_NEARBY -DMOEPCB_BLE_PEERSCAN
endif
ifneq ($(FIXED_PEER),)
BLE_SDK_CPPFLAGS += -DMOEPCB_FIXED_PEER=0x$(FIXED_PEER)ULL
endif

# The firmware reports its own build through CMSIS-DAP ID_DAP_Info(4), so "which
# image is on the board?" is a question the host can ask instead of infer from
# behaviour. That mistake has cost real time here: a bug was chased in code that
# had never been flashed, and the only symptom was that the fix "did not work".
#
# Falls back to a fixed string when git is unavailable (a tarball, a build in a
# container without .git), which keeps the build reproducible rather than
# failing or embedding a timestamp that would make every build differ.
FW_COMMIT := $(shell git -C $(CURDIR)/.. rev-parse --short=7 HEAD 2>/dev/null)
ifeq ($(FW_COMMIT),)
FW_COMMIT := unknown
endif
ifeq ($(shell git -C $(CURDIR)/.. diff --quiet 2>/dev/null && echo clean),clean)
FW_DIRTY :=
else
FW_DIRTY := +dirty
endif

# The firmware version string embeds the git commit so "which build is on the
# board?" is answerable by the host (ID_DAP_Info(4), firmware/tools/fw_version.py)
# instead of inferred from behaviour. That mistake has cost real time here: an
# image from before the fix was flashed and reported as the fix not working.
#
# Generated into a header rather than passed as -D, because make does not track
# CPPFLAGS changes: with a -D the string would silently stay at whatever the last
# full build saw, which is exactly the failure mode this is meant to prevent. A
# generated header is a real prerequisite, so changing the commit changes it and
# the objects that include it are rebuilt.
#
# Written only when the content actually changes, so a normal incremental build
# does not relink the world. Falls back to a fixed string when git is unavailable
# (a tarball, a container without .git), keeping the build reproducible instead
# of embedding a timestamp.
FW_COMMIT := $(shell git -C $(CURDIR)/.. rev-parse --short=7 HEAD 2>/dev/null)
ifeq ($(FW_COMMIT),)
FW_COMMIT := unknown
endif
ifeq ($(shell git -C $(CURDIR)/.. diff --quiet 2>/dev/null && echo clean),clean)
FW_DIRTY :=
else
FW_DIRTY := +dirty
endif
FW_VERSION_HDR := $(BUILD)/fw_version.h

CPPFLAGS := -DCH32V20x_D8W $(BOARD_DEFS) -I$(BUILD) -I. -I$(DAP_DIR) -I$(CMSIS_DIR) -I$(DEBUG) -I$(SRC)/Peripheral/inc -I$(SRC)/Core -I$(EXAMPLE)
$(FW_VERSION_HDR): FORCE | $(BUILD)
	@mkdir -p $(BUILD)
	@printf '#ifndef CIRNO_FW_VERSION_H\n#define CIRNO_FW_VERSION_H\n#define CIRNO_FW_VERSION "%s"\n#endif\n' '$(FW_COMMIT)$(FW_DIRTY)' > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@
	@rm -f $@.tmp

.PHONY: FORCE
FORCE:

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

.PHONY: all check check-sdk check-ble-sdk check-ble-link check-ble-irq clean daplink usb-hid-probe usb-hsi-probe usb-dap-isolation usb-dap-native usb-dap-native-runtime lights-touch lights-touch-hsi usb-dap-debug-a usb-dap-debug-b usb-dap-debug-c usb-dap-debug-d usb-dap-debug-e usb-dap-debug-f usb-dap-debug-g usb-dap-debug-h usb-dap-debug-i usb-dap-debug-j usb-dap-debug-k usb-dap-debug-l usb-dap-debug-n swd-selftest swd-selftest-reimu test-moepcb-link test-moepcb-ble-profile ble-link-selftest usb-dap-native-runtime-ble-peripheral usb-dap-native-runtime-ble-central ble-peripheral-pa-test ble-pa-gpio-test wch-broadcaster-at2401c moepcb-broadcaster-at2401c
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

MOEPCB_LINK_HOST_TEST := $(BUILD)/moepcb_link_protocol_host_test
MOEPCB_LINK_HOST_CC ?= cc
MOEPCB_LINK_HOST_CFLAGS ?= -std=c99 -Wall -Wextra -Werror -pedantic -fsanitize=address,undefined -fno-omit-frame-pointer

.PHONY: test-moepcb-link test-moepcb-ble-profile test-moepcb-ble-central test-moepcb-wireless-link test-moepcb-ble-adv test-moepcb-peer-link check-ble-link
test-moepcb-link: $(MOEPCB_LINK_HOST_TEST)
	PYTHONPATH=.. python3 -m unittest -v firmware.tools.test_moepcb_link_protocol
	python3 -m py_compile tools/moepcb_link_reference.py tools/test_moepcb_link_protocol.py
	$<

$(MOEPCB_LINK_HOST_TEST): $(DAP_DIR)/moepcb_link_protocol.c $(DAP_DIR)/moepcb_link_protocol.h tools/test_moepcb_link_protocol.c | $(BUILD)
	$(MOEPCB_LINK_HOST_CC) $(MOEPCB_LINK_HOST_CFLAGS) -I$(DAP_DIR) $(DAP_DIR)/moepcb_link_protocol.c tools/test_moepcb_link_protocol.c -o $@

MOEPCB_BLE_ADV_HOST_TEST := $(BUILD)/moepcb_ble_adv_host_test

test-moepcb-ble-adv: $(MOEPCB_BLE_ADV_HOST_TEST)
	$<

$(MOEPCB_BLE_ADV_HOST_TEST): $(DAP_DIR)/moepcb_ble_adv.c $(DAP_DIR)/moepcb_ble_adv.h tools/test_moepcb_ble_adv.c | $(BUILD)
	$(MOEPCB_LINK_HOST_CC) $(MOEPCB_LINK_HOST_CFLAGS) -I$(DAP_DIR) $(DAP_DIR)/moepcb_ble_adv.c tools/test_moepcb_ble_adv.c -o $@

MOEPCB_PEER_LINK_HOST_TEST := $(BUILD)/moepcb_peer_link_host_test

test-moepcb-peer-link: $(MOEPCB_PEER_LINK_HOST_TEST)
	$<

$(MOEPCB_PEER_LINK_HOST_TEST): $(DAP_DIR)/moepcb_peer_link.c $(DAP_DIR)/moepcb_peer_link.h $(DAP_DIR)/led_animation.h $(DAP_DIR)/touch_input.h tools/test_moepcb_peer_link.c | $(BUILD)
	$(MOEPCB_LINK_HOST_CC) $(MOEPCB_LINK_HOST_CFLAGS) -I$(DAP_DIR) -DMOEPCB_BLE_ROLE=MOEPCB_BLE_ROLE_PERIPHERAL $(DAP_DIR)/moepcb_peer_link.c tools/test_moepcb_peer_link.c -o $@

MOEPCB_DEVICE_ID_HOST_TEST := $(BUILD)/moepcb_device_id_host_test

.PHONY: test-moepcb-device-id
test-moepcb-device-id: $(MOEPCB_DEVICE_ID_HOST_TEST)
	$<

$(MOEPCB_DEVICE_ID_HOST_TEST): $(DAP_DIR)/moepcb_device_id.c $(DAP_DIR)/moepcb_device_id.h tools/test_moepcb_device_id.c | $(BUILD)
	$(MOEPCB_LINK_HOST_CC) $(MOEPCB_LINK_HOST_CFLAGS) -DMOEPCB_DEVICE_ID_HOST_TEST -I$(DAP_DIR) $(DAP_DIR)/moepcb_device_id.c tools/test_moepcb_device_id.c -o $@

MOEPCB_BLE_PROFILE_HOST_TEST := $(BUILD)/moepcb_ble_profile_host_test

test-moepcb-ble-profile: $(MOEPCB_BLE_PROFILE_HOST_TEST)
	$<

$(MOEPCB_BLE_PROFILE_HOST_TEST): $(DAP_DIR)/moepcb_ble_profile.c $(DAP_DIR)/moepcb_ble_transport.c $(DAP_DIR)/moepcb_ble_profile.h $(DAP_DIR)/moepcb_ble_transport.h $(DAP_DIR)/moepcb_ble_config.h tools/test_moepcb_ble_profile.c | $(BUILD)
	$(MOEPCB_LINK_HOST_CC) $(MOEPCB_LINK_HOST_CFLAGS) -I$(DAP_DIR) $(DAP_DIR)/moepcb_ble_profile.c $(DAP_DIR)/moepcb_ble_transport.c tools/test_moepcb_ble_profile.c -o $@

MOEPCB_BLE_CENTRAL_HOST_TEST := $(BUILD)/moepcb_ble_central_host_test

test-moepcb-ble-central: $(MOEPCB_BLE_CENTRAL_HOST_TEST)
	$<

$(MOEPCB_BLE_CENTRAL_HOST_TEST): $(DAP_DIR)/moepcb_ble_profile.c $(DAP_DIR)/moepcb_ble_transport.c $(DAP_DIR)/moepcb_ble_peer.c $(DAP_DIR)/moepcb_ble_central.c $(DAP_DIR)/moepcb_ble_profile.h $(DAP_DIR)/moepcb_ble_transport.h $(DAP_DIR)/moepcb_ble_peer.h $(DAP_DIR)/moepcb_ble_central.h $(DAP_DIR)/moepcb_ble_config.h tools/test_moepcb_ble_central.c | $(BUILD)
	$(MOEPCB_LINK_HOST_CC) $(MOEPCB_LINK_HOST_CFLAGS) -I$(DAP_DIR) $(DAP_DIR)/moepcb_ble_profile.c $(DAP_DIR)/moepcb_ble_transport.c $(DAP_DIR)/moepcb_ble_peer.c $(DAP_DIR)/moepcb_ble_central.c tools/test_moepcb_ble_central.c -o $@

MOEPCB_WIRELESS_LINK_HOST_TEST := $(BUILD)/moepcb_wireless_link_host_test

test-moepcb-wireless-link: $(MOEPCB_WIRELESS_LINK_HOST_TEST)
	$<

$(MOEPCB_WIRELESS_LINK_HOST_TEST): $(DAP_DIR)/moepcb_link_protocol.c $(DAP_DIR)/moepcb_ble_profile.c $(DAP_DIR)/moepcb_ble_transport.c $(DAP_DIR)/moepcb_ble_peer.c $(DAP_DIR)/moepcb_ble_central.c $(DAP_DIR)/moepcb_wireless_link.c $(DAP_DIR)/moepcb_link_protocol.h $(DAP_DIR)/moepcb_ble_profile.h $(DAP_DIR)/moepcb_ble_transport.h $(DAP_DIR)/moepcb_ble_peer.h $(DAP_DIR)/moepcb_ble_central.h $(DAP_DIR)/moepcb_wireless_link.h $(DAP_DIR)/moepcb_ble_config.h tools/test_moepcb_wireless_link.c | $(BUILD)
	$(MOEPCB_LINK_HOST_CC) $(MOEPCB_LINK_HOST_CFLAGS) -I$(DAP_DIR) $(DAP_DIR)/moepcb_link_protocol.c $(DAP_DIR)/moepcb_ble_profile.c $(DAP_DIR)/moepcb_ble_transport.c $(DAP_DIR)/moepcb_ble_peer.c $(DAP_DIR)/moepcb_ble_central.c $(DAP_DIR)/moepcb_wireless_link.c tools/test_moepcb_wireless_link.c -o $@

# Static review gate (bluetooth-wireless-link Task 6 Step 5): BLE-context
# code must never call into the existing service paths. The patterns below
# require an open paren so design comments may name the functions without
# tripping the gate. Ordinary runtime/VCP rules never compile these files.
.PHONY: check-ble-link
check-ble-link:
	@if rg -n --no-filename '(Delay_Ms|Delay_Us|WS2812_Show|USBFS_Endp_DataUp|DAP_ExecuteCommand|ADC_SoftwareStartConvCmd|ADC_GetConversionValue)[[:space:]]*\(' $(DAP_DIR)/moepcb_ble_wch.c $(DAP_DIR)/moepcb_ble_profile.c $(DAP_DIR)/moepcb_ble_transport.c $(DAP_DIR)/moepcb_ble_peer.c $(DAP_DIR)/moepcb_ble_central.c $(DAP_DIR)/moepcb_wireless_link.c $(DAP_DIR)/moepcb_ble_peerscan.c $(DAP_DIR)/moepcb_peer_link.c $(DAP_DIR)/moepcb_ble_central_runtime.c; then \
		echo "FAIL: forbidden call in BLE-context sources (see matches above)"; \
		exit 1; \
	fi
	@echo "check-ble-link: no forbidden BLE-callback calls"

# Vector-table trap-exit gate over the built BLE images. Each BLE *.elf rule
# runs the same check on the image it just linked; this target is for checking
# a tree that is already built. Build the images first.
# Recursive assignment on purpose: several of these target names are defined
# further down this file and some carry the SWDPINS variant.
BLE_IRQ_IMAGES = $(BLE_LINK_SELFTEST_TARGET).elf $(BLE_RUNTIME_BLE_PERIPHERAL_TARGET).elf \
                 $(BLE_RUNTIME_BLE_CENTRAL_TARGET).elf $(BLE_PA_TEST_TARGET).elf \
                 $(USB_DAP_NATIVE_RUNTIME_VCP_TARGET).elf \
                 $(USB_DAP_NATIVE_RUNTIME_OBSERVE_TARGET).elf
# These two compile the vendor HAL, so they carry its unreachable
# RTCAlarm_IRQHandler; see RTCALARM_IRQ_ALLOW.
BLE_IRQ_VENDOR_HAL_IMAGES = $(MOEPCB_BROADCASTER_TARGET).elf $(WCH_BROADCASTER_PA_TARGET).elf

.PHONY: check-ble-irq
check-ble-irq:
	@for f in $(BLE_IRQ_IMAGES) $(BLE_IRQ_VENDOR_HAL_IMAGES); do test -f $$f || { echo "check-ble-irq: $$f is not built" >&2; exit 1; }; done
	$(IRQ_MRET_CHECK) $(BLE_IRQ_IMAGES)
	$(IRQ_MRET_CHECK) $(RTCALARM_IRQ_ALLOW) $(BLE_IRQ_VENDOR_HAL_IMAGES)

# config_store.h claims the last 4 KiB page of the 256 KiB application region for
# the power-off memory record. An image that grows into it would have its settings
# wiped by every flash download -- and the erase happens before the settings are
# ever read, so it would present as "power-off memory stopped working" rather than
# as a size overflow. Run against every image that links config_store.c.
CONFIG_PAGE_IMAGES = $(USB_DAP_NATIVE_RUNTIME_TARGET).elf \
                     $(USB_DAP_NATIVE_RUNTIME_VCP_TARGET).elf \
                     $(USB_DAP_NATIVE_RUNTIME_DUAL_TARGET).elf \
                     $(USB_DAP_NATIVE_RUNTIME_MIDI_TARGET).elf

.PHONY: check-config-page
check-config-page:
	@found=0; for f in $(CONFIG_PAGE_IMAGES); do \
		if test -f $$f; then found=1; fi; \
	done; \
	test $$found = 1 || { echo "check-config-page: none of the images are built" >&2; exit 1; }
	python3 tools/check_config_page.py $$(for f in $(CONFIG_PAGE_IMAGES); do test -f $$f && echo $$f; done)

# docs/ref/MoePCB is a gitignored clone, so the numbers the moepcb-led-patterns
# skill quotes from it (including the reference's own bugs) can silently drift.
# Skips when the clone is absent.
.PHONY: check-moepcb-ref
check-moepcb-ref:
	python3 tools/check_moepcb_ref.py

clean:
	rm -f $(BUILD)/cirno_gpio_test.* $(BUILD)/cirno_h1_pinmap.* $(BUILD)/cirno_dap.* $(BUILD)/cirno_usb_hid_probe.* $(BUILD)/cirno_usb_dap_isolation.* $(BUILD)/cirno_usb_dap_native.* $(BUILD)/cirno_usb_dap_native_runtime*.* $(BUILD)/cirno_usb_dap_debug_*.* $(BUILD)/cirno_swd_selftest*.* $(MOEPCB_LINK_HOST_TEST) $(MOEPCB_BLE_PROFILE_HOST_TEST) $(MOEPCB_BLE_CENTRAL_HOST_TEST) $(MOEPCB_WIRELESS_LINK_HOST_TEST) $(MOEPCB_BLE_ADV_HOST_TEST) $(MOEPCB_PEER_LINK_HOST_TEST)
check-sdk:
	@test -f "$(SDK_DIR)/.git/HEAD" && test "$$(git -C "$(SDK_DIR)" rev-parse HEAD)" = "$(SDK_REVISION)" || \
	 test -f "$(SDK_DIR)/SDK_REVISION" && test "$$(cat "$(SDK_DIR)/SDK_REVISION")" = "$(SDK_REVISION)" || true

# BLE package gate (bluetooth-wireless-link Task 1). Deliberately not a
# prerequisite of any existing target: ordinary images must build with the
# package absent. Add it only to new BLE targets.
.PHONY: check-ble-sdk
check-ble-sdk:
	BLE_SYMBOL_CONTRACT="$(BLE_SYMBOL_CONTRACT)" python3 tools/check_ble_sdk.py "$(BLE_SDK_DIR)"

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
else ifeq ($(PATTERN),6)
PATTERN_DEFS := -DCIRNO_BOOT_PATTERN=LED_PATTERN_STAR_B
else
$(error PATTERN must be 0, 1, 2, 3, 4, 5 or 6 -- got '$(PATTERN)')
endif


USB_DAP_NATIVE_RUNTIME_SOURCES := $(DAP_DIR)/usb_dap_native_runtime_main.c \
                                   $(DAP_DIR)/usb_dap_native_runtime.c \
                                   $(DAP_DIR)/usb_dap_v2.c \
                                   $(DAP_DIR)/led_animation.c \
                                   $(DAP_DIR)/touch_input.c \
                                   $(DAP_DIR)/key_input.c \
                                   $(DAP_DIR)/panel_key.c \
                                   $(DAP_DIR)/moepcb_device_id.c \
                                   $(DAP_DIR)/config_store.c \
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

# The serial bridge adds three sources and needs the USART and DMA drivers.
# Kept out of the list above so the runtime image the bench log refers to
# keeps exactly the file set it had; only the vcp target below pulls them in.
# The bridge is the DMA one (RX = DMA1 Channel5, TX = bounded main-loop
# polling): ported from the vcp-dma-refactor branch, where it is hardware
# verified (10/10 loopback, baud switching, STCISP download).
USB_DAP_NATIVE_RUNTIME_VCP_SOURCES := $(DAP_DIR)/usb_cdc_acm.c \
                                      $(DAP_DIR)/uart_bridge.c \
                                      $(DAP_DIR)/uart_dma.c \
                                      $(SRC)/Peripheral/src/ch32v20x_usart.c \
                                      $(SRC)/Peripheral/src/ch32v20x_dma.c

# The panel key's radio tier. Compiled ONLY here: it is the strong definition of


# usb_personality.c is compiled into every image that links the USB driver, even
# where it only provides static inline constants (see usb_personality.h): the
# driver reads the live configuration through USB_Descriptor_Config(), and one
# translation unit must not disagree with the others about whether that is a
# function or an inline. In the single-personality images it emits no code at all.
USB_DAP_NATIVE_RUNTIME_HEADERS := $(DAP_DIR)/usb_personality.h \
                                  $(DAP_DIR)/usb_personality.c \
                                  $(DAP_DIR)/led_animation.h $(DAP_DIR)/web_sequence.h \
                                  $(DAP_DIR)/touch_input.h \
                                  $(DAP_DIR)/key_input.h \
                                  $(DAP_DIR)/panel_key.h \
                                  $(DAP_DIR)/moepcb_device_id.h $(DAP_DIR)/moepcb_control.h \
                                  $(DAP_DIR)/config_store.h \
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
#
# REIMU_MIDI_MODE is the third personality: the same EP3/EP4 pair presented as a
# USB-MIDI function instead of CMSIS-DAP v2 (usb_midi.h). It is layered ON TOP
# of REIMU_DAP_V2 rather than replacing it, because REIMU_DAP_V2 is what wires
# the endpoint pair in the driver; the MIDI flag is what removes the v2
# interface from the descriptor, drops usb_dap_v2.c from the source list and
# swaps in the Note On path. Only the usb-dap-native-runtime-midi rule may set
# it. Never pass it to an image that also links usb_dap_v2.c: two definitions of
# USB_DAP_V2_OnEp3Out would collide and the descriptor would describe neither.
RUNTIME_DEFS := -DREIMU_DAP_V2 -DMOEPCB_RUNTIME_DEVICE_ID

$(USB_DAP_NATIVE_RUNTIME_TARGET).elf: $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(USB_DAP_NATIVE_RUNTIME_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(USB_DAP_NATIVE_RUNTIME_TARGET).map -o $@
	$(SIZE) $@

$(USB_DAP_NATIVE_RUNTIME_TARGET).hex: $(USB_DAP_NATIVE_RUNTIME_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_NATIVE_RUNTIME_TARGET).bin: $(USB_DAP_NATIVE_RUNTIME_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# Lighting + touch only: the board as a decoration, not a probe. USB is never
# initialized, so nothing enumerates and no SWD pin is ever driven; re-flashing
# still works through wchisp's bootloader (4348:55e0). Same animation layer and
# the same touch driver as the runtime, so patterns, brightness levels and
# touch semantics are identical -- only the USB/DAP half is gone.
#   make lights-touch
#   make lights-touch PATTERN=2 BRIGHTNESS=2
#   make lights-touch LIGHTS_TOUCH_BACKLIGHT_HIGH=1
#   wchisp flash build/cirno_lights_touch.bin
# Backlight polarity is the one hardware fact that has never been measured; if
# the PA6 LED lights when it should be dark, add LIGHTS_TOUCH_BACKLIGHT_HIGH=1.
#
# The default image takes its 96 MHz from the 32 MHz crystal via the PLL (the
# SDK's SYSCLK_FREQ_96MHz_HSE). If X1 does not start, SetSysClock() gives up
# and the core stays on the 8 MHz HSI while SystemCoreClock still says 96 MHz:
# the WS2812 bit timing then comes out 12x too slow and the strip shows
# nothing sensible. lights-touch-hsi is the same image clocked from the
# internal oscillator (SYSCLK_FREQ_96MHz_HSI, same 96 MHz, no crystal), for a
# board whose crystal is missing or suspect. Same source, one file swapped --
# exactly the pair used by usb-dap-debug-i/j.
LIGHTS_TOUCH_TARGET := $(BUILD)/$(BOARD_PREFIX)_lights_touch
LIGHTS_TOUCH_HSI_TARGET := $(BUILD)/$(BOARD_PREFIX)_lights_touch_hsi

LIGHTS_TOUCH_BACKLIGHT_HIGH ?= 0
ifeq ($(LIGHTS_TOUCH_BACKLIGHT_HIGH),1)
LIGHTS_TOUCH_BACKLIGHT_DEFS := -DCIRNO_BACKLIGHT_ACTIVE_HIGH=1
else
LIGHTS_TOUCH_BACKLIGHT_DEFS :=
endif

# Touch threshold is the one number that has to be measured on the board
# (firmware/tools/TOUCH_SELFTEST.md). TOUCH_THRESHOLD sets all three pads;
# TOUCH_THRESHOLD_SKIRT / _CHEST / _HEAD override one pad each, which is the
# knob for a pad whose foil answers weaker than the others -- e.g. a head pad
# that only reaches 150 counts while the chest couples 260.
TOUCH_THRESHOLD ?= 200
TOUCH_TUNING_DEFS := -DTOUCH_THRESHOLD=$(TOUCH_THRESHOLD)
ifneq ($(TOUCH_THRESHOLD_SKIRT),)
TOUCH_TUNING_DEFS += -DTOUCH_THRESHOLD_SKIRT=$(TOUCH_THRESHOLD_SKIRT)
endif
ifneq ($(TOUCH_THRESHOLD_CHEST),)
TOUCH_TUNING_DEFS += -DTOUCH_THRESHOLD_CHEST=$(TOUCH_THRESHOLD_CHEST)
endif
ifneq ($(TOUCH_THRESHOLD_HEAD),)
TOUCH_TUNING_DEFS += -DTOUCH_THRESHOLD_HEAD=$(TOUCH_THRESHOLD_HEAD)
endif
# Dominance ratio for the "which pad is the finger on" arbitration (see
# touch_input.c). 3/2 means the leading pad must lead by 50% before it may
# fire while another pad is also over threshold; 1/1 lets the leader fire
# unconditionally. Only loosen it after reading the deltas with touch-selftest.
# Sensing-window knobs, for a pad whose node is slow (large copper, long trace
# over a ground pour): the sample-and-hold must finish sharing inside the ADC
# sample window, and the pull-up must finish charging the pad. Both are global
# because the ADC and the loop are shared; the numbers to pass are the SDK's
# own sample-time symbol, e.g. TOUCH_ADC_SAMPLE_TIME=ADC_SampleTime_239Cycles5.
ifneq ($(TOUCH_ADC_SAMPLE_TIME),)
TOUCH_TUNING_DEFS += -DTOUCH_ADC_SAMPLE_TIME=$(TOUCH_ADC_SAMPLE_TIME)
endif
# Per-pad polarity: POSITIVE (default, delta must rise) or EITHER (|delta|).
# The head pad on this board answers a firm press with a *negative* delta; see
# the TOUCH_POLARITY_* comment in touch_input.c for the measurement.
ifneq ($(TOUCH_POLARITY_SKIRT),)
TOUCH_TUNING_DEFS += -DTOUCH_POLARITY_SKIRT=$(TOUCH_POLARITY_SKIRT)
endif
ifneq ($(TOUCH_POLARITY_CHEST),)
TOUCH_TUNING_DEFS += -DTOUCH_POLARITY_CHEST=$(TOUCH_POLARITY_CHEST)
endif
ifneq ($(TOUCH_POLARITY_HEAD),)
TOUCH_TUNING_DEFS += -DTOUCH_POLARITY_HEAD=$(TOUCH_POLARITY_HEAD)
endif

# Per-pad window overrides. Empty means "the shared value above". A pad whose
# copper is long, large or next to a driven node needs its own numbers; on this
# board that is the head pad (see touch_input.c).
ifneq ($(TOUCH_ADC_SAMPLE_TIME_SKIRT),)
TOUCH_TUNING_DEFS += -DTOUCH_ADC_SAMPLE_TIME_SKIRT=$(TOUCH_ADC_SAMPLE_TIME_SKIRT)
endif
ifneq ($(TOUCH_ADC_SAMPLE_TIME_CHEST),)
TOUCH_TUNING_DEFS += -DTOUCH_ADC_SAMPLE_TIME_CHEST=$(TOUCH_ADC_SAMPLE_TIME_CHEST)
endif
ifneq ($(TOUCH_ADC_SAMPLE_TIME_HEAD),)
TOUCH_TUNING_DEFS += -DTOUCH_ADC_SAMPLE_TIME_HEAD=$(TOUCH_ADC_SAMPLE_TIME_HEAD)
endif
ifneq ($(TOUCH_CHARGE_DELAY_LOOPS_SKIRT),)
TOUCH_TUNING_DEFS += -DTOUCH_CHARGE_DELAY_LOOPS_SKIRT=$(TOUCH_CHARGE_DELAY_LOOPS_SKIRT)U
endif
ifneq ($(TOUCH_CHARGE_DELAY_LOOPS_CHEST),)
TOUCH_TUNING_DEFS += -DTOUCH_CHARGE_DELAY_LOOPS_CHEST=$(TOUCH_CHARGE_DELAY_LOOPS_CHEST)U
endif
ifneq ($(TOUCH_CHARGE_DELAY_LOOPS_HEAD),)
TOUCH_TUNING_DEFS += -DTOUCH_CHARGE_DELAY_LOOPS_HEAD=$(TOUCH_CHARGE_DELAY_LOOPS_HEAD)U
endif
ifneq ($(TOUCH_NEIGHBOUR_ISOLATION),)
TOUCH_TUNING_DEFS += -DTOUCH_NEIGHBOUR_ISOLATION=$(TOUCH_NEIGHBOUR_ISOLATION)
endif
ifneq ($(TOUCH_CHARGE_DELAY_LOOPS),)
TOUCH_TUNING_DEFS += -DTOUCH_CHARGE_DELAY_LOOPS=$(TOUCH_CHARGE_DELAY_LOOPS)U
endif
TOUCH_DOMINANCE_NUM ?= 3
TOUCH_DOMINANCE_DEN ?= 2
TOUCH_TUNING_DEFS += -DTOUCH_DOMINANCE_NUM=$(TOUCH_DOMINANCE_NUM)U \
                           -DTOUCH_DOMINANCE_DEN=$(TOUCH_DOMINANCE_DEN)U

.PHONY: lights-touch lights-touch-hsi
lights-touch: $(LIGHTS_TOUCH_TARGET).hex $(LIGHTS_TOUCH_TARGET).bin

lights-touch-hsi: $(LIGHTS_TOUCH_HSI_TARGET).hex $(LIGHTS_TOUCH_HSI_TARGET).bin

LIGHTS_TOUCH_COMMON_SOURCES := $(DAP_DIR)/lights_touch_main.c \
                               $(DAP_DIR)/led_animation.c \
                               $(DAP_DIR)/touch_input.c \
                               $(DAP_DIR)/key_input.c \
                               $(DAP_DIR)/panel_key.c \
                               $(DAP_DIR)/config_store.c \
                               $(DAP_DIR)/backlight.c \
                               $(DAP_DIR)/ws2812.c \
                               $(SRC)/Peripheral/src/ch32v20x_gpio.c \
                               $(SRC)/Peripheral/src/ch32v20x_rcc.c \
                               $(SRC)/Peripheral/src/ch32v20x_adc.c \
                               $(SRC)/Peripheral/src/ch32v20x_misc.c \
                               $(SRC)/Peripheral/src/ch32v20x_flash.c

LIGHTS_TOUCH_SOURCES := $(LIGHTS_TOUCH_COMMON_SOURCES) $(EXAMPLE)/system_ch32v20x.c
# HSI build: the SDK copy is replaced by the repo's HSI variant of the same
# file, so the two images differ only in the clock source.
LIGHTS_TOUCH_HSI_SOURCES := $(LIGHTS_TOUCH_COMMON_SOURCES) $(DAP_DIR)/system_ch32v20x_hsi.c

LIGHTS_TOUCH_HEADERS := $(DAP_DIR)/led_animation.h \
                        $(DAP_DIR)/touch_input.h \
                        $(DAP_DIR)/key_input.h \
                        $(DAP_DIR)/panel_key.h \
                        $(DAP_DIR)/config_store.h \
                        $(DAP_DIR)/backlight.h \
                        $(DAP_DIR)/ws2812.h

# PANEL_KEY_NO_RADIO: the key's press-duration tiers are shared with the
# runtime image (panel_key.c), but this image has neither a radio nor a USB
# second personality. Without the gate the long presses would be recognised and
# acknowledged with a backlight flash for a switch that does not exist here, so
# the two long tiers are compiled out of the gesture vocabulary instead. The
# image difference is deliberate and is what AGENTS.md documents.
LIGHTS_TOUCH_PANEL_DEFS := -DPANEL_KEY_NO_RADIO

$(LIGHTS_TOUCH_TARGET).elf: $(FW_VERSION_HDR) $(LIGHTS_TOUCH_SOURCES) $(STARTUP) $(LIGHTS_TOUCH_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) \
		$(LIGHTS_TOUCH_BACKLIGHT_DEFS) $(TOUCH_TUNING_DEFS) \
		$(LIGHTS_TOUCH_PANEL_DEFS) \
		$(LIGHTS_TOUCH_SOURCES) $(STARTUP) \
		$(DAP_LDFLAGS) -Wl,-Map=$(LIGHTS_TOUCH_TARGET).map -o $@
	$(SIZE) $@

$(LIGHTS_TOUCH_TARGET).hex: $(LIGHTS_TOUCH_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(LIGHTS_TOUCH_TARGET).bin: $(LIGHTS_TOUCH_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(LIGHTS_TOUCH_HSI_TARGET).elf: $(LIGHTS_TOUCH_HSI_SOURCES) $(STARTUP) $(LIGHTS_TOUCH_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) \
		$(LIGHTS_TOUCH_BACKLIGHT_DEFS) $(TOUCH_TUNING_DEFS) \
		$(LIGHTS_TOUCH_PANEL_DEFS) \
		$(LIGHTS_TOUCH_HSI_SOURCES) $(STARTUP) \
		$(DAP_LDFLAGS) -Wl,-Map=$(LIGHTS_TOUCH_HSI_TARGET).map -o $@
	$(SIZE) $@

$(LIGHTS_TOUCH_HSI_TARGET).hex: $(LIGHTS_TOUCH_HSI_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(LIGHTS_TOUCH_HSI_TARGET).bin: $(LIGHTS_TOUCH_HSI_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# Virtual serial port image. Same runtime, plus a CDC-ACM interface on EP5 OUT /
# EP6 IN / EP7 IN bridging USART3 (PB10 TX = H1.2, PB11 RX = H1.4 on the reimu
# board) to the host. It is a separate binary on purpose: adding a third
# interface changes the enumeration a host sees, and the plain runtime image is
# the one the bench log's results were measured on.
#   make usb-dap-native-runtime-vcp
#   wchisp flash build/cirno_usb_dap_native_runtime_vcp.bin
USB_DAP_NATIVE_RUNTIME_VCP_TARGET := $(BUILD)/$(BOARD_PREFIX)_usb_dap_native_runtime_vcp

.PHONY: usb-dap-native-runtime-vcp
usb-dap-native-runtime-vcp: $(USB_DAP_NATIVE_RUNTIME_VCP_TARGET).hex $(USB_DAP_NATIVE_RUNTIME_VCP_TARGET).bin

# USB-MIDI image. The VCP image with EP3/EP4 repurposed: CMSIS-DAP v1 (HID) and
# the virtual serial port stay exactly as they are, the CMSIS-DAP v2 vendor
# interface is replaced by a USB-MIDI function (Audio Control + MIDIStreaming),
# and an incoming Note On lights one LED. BLE, lights and touch are unchanged.
#
#   make usb-dap-native-runtime-midi
#   wchisp flash build/cirno_usb_dap_native_runtime_midi.bin
#
# This is still an experiment (step 3 of docs/superpowers/plans/
# 2026-10-26-panel-key-actions.md): the personality is chosen at build time, the
# panel key does not switch to it yet, and build.sh deliberately does not ship
# it. With no v2 interface, OpenOCD cannot talk to this image at all (its
# cmsis-dap driver needs the vendor bulk interface) and pyOCD falls back to the
# HID v1 transport.
USB_DAP_NATIVE_RUNTIME_MIDI_TARGET := $(BUILD)/$(BOARD_PREFIX)_usb_dap_native_runtime_midi
# usb_personality.c is in this list for its single-personality stub, not for a
# switch: this image has one personality and nothing to toggle to (its macros
# compile the real implementation out, leaving five static inline constants).
# It is here because usb_hid_probe_device.c now reads the configuration and the
# index-4 name through USB_Descriptor_Config()/USB_Personality_InterfaceName(),
# and a translation unit must see the same inline definitions as everyone else.
USB_DAP_NATIVE_RUNTIME_MIDI_SOURCES := $(DAP_DIR)/usb_midi.c

.PHONY: usb-dap-native-runtime-midi
usb-dap-native-runtime-midi: $(USB_DAP_NATIVE_RUNTIME_MIDI_TARGET).hex $(USB_DAP_NATIVE_RUNTIME_MIDI_TARGET).bin

$(USB_DAP_NATIVE_RUNTIME_MIDI_TARGET).elf: $(filter-out $(DAP_DIR)/dap_util.c $(DAP_DIR)/usb_dap_v2.c,$(USB_DAP_NATIVE_RUNTIME_SOURCES)) \
                                           $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) \
                                           $(USB_DAP_NATIVE_RUNTIME_MIDI_SOURCES) \
                                           $(BLE_ADAPTER_SOURCES) $(DAP_DIR)/moepcb_ble_irq.c \
                                           $(DAP_DIR)/moepcb_fault_report.c \
                                           $(SRC)/Peripheral/src/ch32v20x_flash.c \
                                           $(SRC)/Peripheral/src/ch32v20x_rtc.c \
                                           $(SRC)/Peripheral/src/ch32v20x_pwr.c \
                                           $(SRC)/Peripheral/src/ch32v20x_bkp.c \
                                           $(SRC)/Peripheral/src/ch32v20x_iwdg.c \
                                           $(DEBUG)/debug.c $(STARTUP) \
                                           $(USB_DAP_NATIVE_RUNTIME_HEADERS) \
                                           $(DAP_DIR)/usb_midi.h \
                                           $(DAP_DIR)/uart_dma.h \
                                           $(DAP_DIR)/moepcb_fault_report.h \
                                           $(BLE_SCHEDULER_SOURCE) $(BLE_LINKER_SCRIPT) Makefile | \
                                           $(BUILD) check-ble-sdk
	$(CC) $(CPPFLAGS) $(BLE_SDK_CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) \
		-DREIMU_CDC_VCP -DREIMU_MIDI_MODE -DMOEPCB_BLE_RUNTIME -DMOEPCB_LED_SYNC -DMOEPCB_BLE_ROLE=MOEPCB_BLE_ROLE_PERIPHERAL \
		-DMOEPCB_BLE_EXTERNAL_PA $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) \
		$(filter-out $(DAP_DIR)/dap_util.c $(DAP_DIR)/usb_dap_v2.c,$(USB_DAP_NATIVE_RUNTIME_SOURCES)) \
		$(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) \
		$(USB_DAP_NATIVE_RUNTIME_MIDI_SOURCES) $(BLE_ADAPTER_SOURCES) \
		$(DAP_DIR)/moepcb_ble_irq.c \
		$(DAP_DIR)/moepcb_fault_report.c \
		$(SRC)/Peripheral/src/ch32v20x_flash.c \
		$(SRC)/Peripheral/src/ch32v20x_rtc.c \
		$(SRC)/Peripheral/src/ch32v20x_pwr.c \
		$(SRC)/Peripheral/src/ch32v20x_bkp.c \
		$(SRC)/Peripheral/src/ch32v20x_iwdg.c $(DEBUG)/debug.c \
		$(BLE_SCHEDULER_SOURCE) $(STARTUP) -nostdlib \
		-T$(BLE_LINKER_SCRIPT) $(BLE_SDK_LDFLAGS) \
		-Wl,--gc-sections,-Map=$(USB_DAP_NATIVE_RUNTIME_MIDI_TARGET).map -o $@
	@if $(CROSS_COMPILE)nm $@ | grep -qE '^[0-9a-fA-F]+ [TtWw] USB_DAP_V2_(Service|OnEp3Out)$$'; then \
		echo "FAIL: the MIDI image linked the CMSIS-DAP v2 transport" >&2; \
		exit 1; \
	elif $(CROSS_COMPILE)nm $@ | grep -qE '^[0-9a-fA-F]+ [TtWw] USB_MIDI_OnEp3Out$$'; then \
		echo "PASS: USB+MIDI+VCP+BLE image carries USB-MIDI and no CMSIS-DAP v2 transport"; \
	else \
		echo "FAIL: the MIDI image has no USB_MIDI_OnEp3Out; it is not a MIDI image" >&2; \
		exit 1; \
	fi
	@if $(CROSS_COMPILE)nm -n $@ | awk '$$3 == "BB_IRQHandler" && $$2 ~ /^[Tt]$$/ { found = 1 } END { exit found ? 0 : 1 }'; then \
		echo "PASS: USB+MIDI+VCP+BLE runtime BB_IRQHandler is a strong definition"; \
	else \
		echo "FAIL: USB+MIDI+VCP+BLE runtime BB_IRQHandler is missing or weak" >&2; \
		exit 1; \
	fi
	$(IRQ_MRET_CHECK) $@
	$(SIZE) $@

$(USB_DAP_NATIVE_RUNTIME_MIDI_TARGET).hex: $(USB_DAP_NATIVE_RUNTIME_MIDI_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_NATIVE_RUNTIME_MIDI_TARGET).bin: $(USB_DAP_NATIVE_RUNTIME_MIDI_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# Dual-personality image: the VCP image with BOTH transports linked, and the
# panel key's >= 3 s tier switching between them at run time (usb_personality.h).
#
#   make usb-dap-native-runtime-dual
#   wchisp flash build/cirno_usb_dap_native_runtime_dual.bin
#
# Source list = the VCP image's, plus usb_midi.c (usb_dap_v2.c is already in it),
# the switch itself and the key tier that drives it. REIMU_DUAL_TRANSPORT is
# defined INSTEAD of REIMU_MIDI_MODE, not on top of it: that macro means "this
# image has no v2 interface", which is the opposite of what this one does. See
# usb_hid_probe_desc.c for the guard that refuses the combination.
#
# Not in build.sh's shipped list, and it should not be until the switch has been
# exercised on hardware: the re-enumeration path is the one thing in this image
# that can leave the board unenumerated, and a release that ships it by accident
# would take the probe offline for anyone who holds the button for three seconds.
#
# What the switch costs a host is documented in AGENTS.md and
# firmware/tools/MIDI_MODE.md: the device disconnects and comes back, so probe
# sessions, tty and MIDI ports all drop; Windows may want the v2 interface bound
# to WinUSB again after switching back.
# The dual target is now an ALIAS of the shipped VCP image, which carries both
# personalities itself. Keeping it as a separate build would mean shipping two
# images that differ only in a characterisation detail and can drift apart -- and
# then "which one is on the board?" becomes a question again, which is the class
# of mistake this repository has already paid for twice.
#
# Cost of merging, measured: 1260 bytes of text and 152 bytes of bss over the
# old single-personality VCP image (the second configuration descriptor, the
# USB-MIDI glue, and one personality byte compared per EP3 packet). The DAP hot
# path is otherwise byte-identical: USB_Descriptor_Config() is only consulted
# during enumeration, and the per-packet test is a single compare.
USB_DAP_NATIVE_RUNTIME_DUAL_TARGET := $(USB_DAP_NATIVE_RUNTIME_VCP_TARGET)
USB_DAP_NATIVE_RUNTIME_DUAL_SOURCES := $(DAP_DIR)/usb_midi.c \
                                       $(DAP_DIR)/usb_personality.c \

.PHONY: usb-dap-native-runtime-dual
usb-dap-native-runtime-dual: usb-dap-native-runtime-vcp

$(USB_DAP_NATIVE_RUNTIME_VCP_TARGET).elf: $(FW_VERSION_HDR) $(filter-out $(DAP_DIR)/dap_util.c,$(USB_DAP_NATIVE_RUNTIME_SOURCES)) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_DUAL_SOURCES) $(BLE_ADAPTER_SOURCES) $(DAP_DIR)/moepcb_peer_link.c $(DAP_DIR)/moepcb_ble_irq.c \
                                           $(DAP_DIR)/moepcb_fault_report.c \
                                           $(SRC)/Peripheral/src/ch32v20x_flash.c \
                                           $(SRC)/Peripheral/src/ch32v20x_rtc.c \
                                           $(SRC)/Peripheral/src/ch32v20x_pwr.c \
                                           $(SRC)/Peripheral/src/ch32v20x_bkp.c \
                                           $(SRC)/Peripheral/src/ch32v20x_iwdg.c \
                                           $(DEBUG)/debug.c $(STARTUP) \
                                           $(USB_DAP_NATIVE_RUNTIME_HEADERS) \
                                           $(DAP_DIR)/uart_dma.h \
                                           $(DAP_DIR)/moepcb_peer_link.h \
                                           $(DAP_DIR)/moepcb_fault_report.h \
                                           $(BLE_SCHEDULER_SOURCE) $(BLE_LINKER_SCRIPT) Makefile | \
                                           $(BUILD) check-ble-sdk
	$(CC) $(CPPFLAGS) $(BLE_SDK_CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) \
		-DREIMU_CDC_VCP -DREIMU_DUAL_TRANSPORT \
		-DMOEPCB_BLE_RUNTIME -DMOEPCB_LED_SYNC -DMOEPCB_BLE_ROLE=MOEPCB_BLE_ROLE_PERIPHERAL \
		-DMOEPCB_BLE_EXTERNAL_PA $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) \
		$(filter-out $(DAP_DIR)/dap_util.c,$(USB_DAP_NATIVE_RUNTIME_SOURCES)) \
		$(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_DUAL_SOURCES) $(BLE_ADAPTER_SOURCES) \
		$(DAP_DIR)/moepcb_peer_link.c \
		$(DAP_DIR)/moepcb_ble_irq.c \
		$(DAP_DIR)/moepcb_fault_report.c \
		$(SRC)/Peripheral/src/ch32v20x_flash.c \
		$(SRC)/Peripheral/src/ch32v20x_rtc.c \
		$(SRC)/Peripheral/src/ch32v20x_pwr.c \
		$(SRC)/Peripheral/src/ch32v20x_bkp.c \
		$(SRC)/Peripheral/src/ch32v20x_iwdg.c $(DEBUG)/debug.c \
		$(BLE_SCHEDULER_SOURCE) $(STARTUP) -nostdlib \
		-T$(BLE_LINKER_SCRIPT) $(BLE_SDK_LDFLAGS) \
		-Wl,--gc-sections,-Map=$(USB_DAP_NATIVE_RUNTIME_VCP_TARGET).map -o $@
	@if $(CROSS_COMPILE)nm -n $@ | awk '$$3 == "BB_IRQHandler" && $$2 ~ /^[Tt]$$/ { found = 1 } END { exit found ? 0 : 1 }'; then \
		echo "PASS: USB+VCP+BLE runtime BB_IRQHandler is a strong definition"; \
	else \
		echo "FAIL: USB+VCP+BLE runtime BB_IRQHandler is missing or weak" >&2; \
		exit 1; \
	fi
	$(IRQ_MRET_CHECK) $@
	$(SIZE) $@

$(USB_DAP_NATIVE_RUNTIME_VCP_TARGET).hex: $(USB_DAP_NATIVE_RUNTIME_VCP_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_NATIVE_RUNTIME_VCP_TARGET).bin: $(USB_DAP_NATIVE_RUNTIME_VCP_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# Touch telemetry image. Same USB device as the runtime (CMSIS-DAP v1 HID +
# CMSIS-DAP v2 vendor + CDC-ACM), same touch driver and tuning knobs, but the
# application layer is a text stream instead of a probe: one line per poll,
# read with firmware/tools/touch_telemetry.py. This exists because every touch
# number so far came from counting LEDs on the selftest bar.
#   make touch-telemetry TOUCH_ADC_SAMPLE_TIME_HEAD=ADC_SampleTime_239Cycles5
#   wchisp flash build/cirno_touch_telemetry.bin
TOUCH_TELEMETRY_TARGET := $(BUILD)/$(BOARD_PREFIX)_touch_telemetry

TOUCH_TELEMETRY_SOURCES := $(filter-out $(DAP_DIR)/usb_dap_native_runtime_main.c,$(USB_DAP_NATIVE_RUNTIME_SOURCES)) \
                           $(DAP_DIR)/touch_telemetry_main.c \
                           $(DAP_DIR)/usb_cdc_acm.c

.PHONY: touch-telemetry
touch-telemetry: $(TOUCH_TELEMETRY_TARGET).hex $(TOUCH_TELEMETRY_TARGET).bin

$(TOUCH_TELEMETRY_TARGET).elf: $(TOUCH_TELEMETRY_SOURCES) $(STARTUP) \
                               $(USB_DAP_NATIVE_RUNTIME_HEADERS) \
                               $(DAP_DIR)/touch_telemetry_main.c Link.ld Makefile | \
                               $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_CDC_VCP \
		$(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(TOUCH_TUNING_DEFS) \
		$(TOUCH_TELEMETRY_SOURCES) $(STARTUP) \
		$(DAP_LDFLAGS) -Wl,-Map=$(TOUCH_TELEMETRY_TARGET).map -o $@
	$(SIZE) $@

$(TOUCH_TELEMETRY_TARGET).hex: $(TOUCH_TELEMETRY_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(TOUCH_TELEMETRY_TARGET).bin: $(TOUCH_TELEMETRY_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# Peer-scan co-existence image. The VCP/runtime image plus a Central-role
# scan (firmware/dap/moepcb_ble_peerscan.c), so one firmware advertises and can
# hold a NUS link while it also receives peer advertisements. This is the
# experiment for the interactive LED effect and the regression baseline for
# "does a second role break the Peripheral?": flash it, run the ordinary NUS
# acceptance against it, and read the scan counters back with
# `ble_diag_read.py --observe`.
#   make usb-dap-native-runtime-observe
#   wchisp flash build/cirno_usb_dap_native_runtime_observe.bin
USB_DAP_NATIVE_RUNTIME_OBSERVE_TARGET := $(BUILD)/cirno_usb_dap_native_runtime_observe

.PHONY: usb-dap-native-runtime-observe
usb-dap-native-runtime-observe: $(USB_DAP_NATIVE_RUNTIME_OBSERVE_TARGET).hex $(USB_DAP_NATIVE_RUNTIME_OBSERVE_TARGET).bin

$(USB_DAP_NATIVE_RUNTIME_OBSERVE_TARGET).elf: $(filter-out $(DAP_DIR)/dap_util.c,$(USB_DAP_NATIVE_RUNTIME_SOURCES)) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(BLE_ADAPTER_SOURCES) $(DAP_DIR)/moepcb_ble_irq.c \
                                           $(DAP_DIR)/moepcb_fault_report.c \
                                           $(DAP_DIR)/moepcb_ble_peerscan.c $(DAP_DIR)/moepcb_ble_peerscan.h \
                                           $(SRC)/Peripheral/src/ch32v20x_flash.c \
                                           $(SRC)/Peripheral/src/ch32v20x_rtc.c \
                                           $(SRC)/Peripheral/src/ch32v20x_pwr.c \
                                           $(SRC)/Peripheral/src/ch32v20x_bkp.c \
                                           $(SRC)/Peripheral/src/ch32v20x_iwdg.c \
                                           $(DEBUG)/debug.c $(STARTUP) \
                                           $(USB_DAP_NATIVE_RUNTIME_HEADERS) $(DAP_DIR)/uart_dma.h \
                                           $(DAP_DIR)/moepcb_fault_report.h \
                                           $(BLE_SCHEDULER_SOURCE) $(BLE_LINKER_SCRIPT) Makefile | \
                                           $(BUILD) check-ble-sdk
	$(CC) $(CPPFLAGS) $(BLE_SDK_CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) \
		-DREIMU_CDC_VCP -DMOEPCB_BLE_RUNTIME -DMOEPCB_LED_SYNC -DMOEPCB_BLE_ROLE=MOEPCB_BLE_ROLE_PERIPHERAL \
		-DMOEPCB_BLE_EXTERNAL_PA -DMOEPCB_BLE_PEERSCAN $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) \
		$(filter-out $(DAP_DIR)/dap_util.c,$(USB_DAP_NATIVE_RUNTIME_SOURCES)) \
		$(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(BLE_ADAPTER_SOURCES) \
		$(DAP_DIR)/moepcb_ble_irq.c \
		$(DAP_DIR)/moepcb_ble_peerscan.c \
		$(DAP_DIR)/moepcb_fault_report.c \
		$(SRC)/Peripheral/src/ch32v20x_flash.c \
		$(SRC)/Peripheral/src/ch32v20x_rtc.c \
		$(SRC)/Peripheral/src/ch32v20x_pwr.c \
		$(SRC)/Peripheral/src/ch32v20x_bkp.c \
		$(SRC)/Peripheral/src/ch32v20x_iwdg.c $(DEBUG)/debug.c \
		$(BLE_SCHEDULER_SOURCE) $(STARTUP) -nostdlib \
		-T$(BLE_LINKER_SCRIPT) $(BLE_SDK_LDFLAGS) \
		-Wl,--gc-sections,-Map=$(USB_DAP_NATIVE_RUNTIME_OBSERVE_TARGET).map -o $@
	@if $(CROSS_COMPILE)nm -n $@ | awk '$$3 == "BB_IRQHandler" && $$2 ~ /^[Tt]$$/ { found = 1 } END { exit found ? 0 : 1 }'; then \
		echo "PASS: USB+VCP+BLE+PeerScan BB_IRQHandler is a strong definition"; \
	else \
		echo "FAIL: USB+VCP+BLE+PeerScan BB_IRQHandler is missing or weak" >&2; \
		exit 1; \
	fi
	$(IRQ_MRET_CHECK) $@
	$(SIZE) $@

$(USB_DAP_NATIVE_RUNTIME_OBSERVE_TARGET).hex: $(USB_DAP_NATIVE_RUNTIME_OBSERVE_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(USB_DAP_NATIVE_RUNTIME_OBSERVE_TARGET).bin: $(USB_DAP_NATIVE_RUNTIME_OBSERVE_TARGET).elf
	$(OBJCOPY) -O binary $< $@

# BLE build boundary. These variables are read only by BLE targets; ordinary
# images never depend on the external WCH package or BLE linker script.
BLE_LINK_SELFTEST_TARGET := $(BUILD)/cirno_ble_link_selftest
BLE_RUNTIME_BLE_PERIPHERAL_TARGET := $(BUILD)/cirno_usb_dap_native_runtime_ble_peripheral
BLE_RUNTIME_BLE_CENTRAL_TARGET := $(BUILD)/cirno_usb_dap_native_runtime_ble_central
BLE_PA_TEST_TARGET := $(BUILD)/cirno_ble_peripheral_pa_test
BLE_PA_GPIO_TEST_TARGET := $(BUILD)/cirno_ble_pa_gpio_test
WCH_BROADCASTER_PA_TARGET := $(BUILD)/cirno_wch_broadcaster_at2401c
WCH_BROADCASTER_DIR := $(SDK_DIR)/EVT/EXAM/BLE/Broadcaster
WCH_BROADCASTER_HAL_DIR := $(SDK_DIR)/EVT/EXAM/BLE/HAL
WCH_BROADCASTER_COMPAT_DIR := $(DAP_DIR)/wch_broadcaster_compat
MOEPCB_BROADCASTER_TARGET := $(BUILD)/cirno_moepcb_broadcaster_at2401c
BLE_SELFTEST_SOURCES := $(DAP_DIR)/moepcb_ble_link_selftest_main.c \
                        $(BLE_ADAPTER_SOURCES) \
                        $(EXAMPLE)/system_ch32v20x.c \
                        $(SRC)/Peripheral/src/ch32v20x_rcc.c
# BLE-only images need debug.c for Delay_Init(), the same way the VCP rule
# needs it: the BLE bring-up calls Delay_Us() while bringing up the crystal and
# the RTC. debug.c also defines Delay_Us(), so dap_util.c's copy has to go -
# exactly the filter-out the VCP target already applies. Without both halves
# these two targets do not link (Delay_Init undefined), which predates the
# crash-record work.
BLE_RUNTIME_BLE_SOURCES := $(filter-out $(DAP_DIR)/dap_util.c,$(USB_DAP_NATIVE_RUNTIME_SOURCES)) \
                           $(BLE_ADAPTER_SOURCES) \
                           $(DAP_DIR)/moepcb_ble_irq.c \
                           $(DAP_DIR)/moepcb_peer_link.c \
                           $(DAP_DIR)/moepcb_fault_report.c
BLE_RUNTIME_BLE_HARDWARE_SOURCES := $(SRC)/Peripheral/src/ch32v20x_flash.c \
                                    $(SRC)/Peripheral/src/ch32v20x_rtc.c \
                                    $(SRC)/Peripheral/src/ch32v20x_pwr.c \
                                    $(SRC)/Peripheral/src/ch32v20x_bkp.c \
                                    $(SRC)/Peripheral/src/ch32v20x_iwdg.c \
                                    $(DEBUG)/debug.c
BLE_RUNTIME_BLE_HEADERS := $(USB_DAP_NATIVE_RUNTIME_HEADERS) $(BLE_ADAPTER_HEADERS) \
                           $(DAP_DIR)/moepcb_peer_link.h \
                           $(DAP_DIR)/moepcb_fault_report.h
BLE_CENTRAL_RUNTIME_SOURCES := $(DAP_DIR)/moepcb_ble_central_runtime.c \
                               $(DAP_DIR)/moepcb_ble_adv.c
BLE_CENTRAL_RUNTIME_HEADERS := $(DAP_DIR)/moepcb_ble_central_runtime.h \
                               $(DAP_DIR)/moepcb_ble_adv.h
BLE_PA_TEST_SOURCES := $(DAP_DIR)/moepcb_ble_pa_test_main.c \
                       $(BLE_ADAPTER_SOURCES) \
                       $(DAP_DIR)/moepcb_ble_irq.c \
                       $(DEBUG)/debug.c \
                       $(EXAMPLE)/system_ch32v20x.c \
                       $(SRC)/Peripheral/src/ch32v20x_gpio.c \
                       $(SRC)/Peripheral/src/ch32v20x_rcc.c \
                       $(SRC)/Peripheral/src/ch32v20x_misc.c
BLE_PA_TEST_HARDWARE_SOURCES := $(SRC)/Peripheral/src/ch32v20x_flash.c \
                                $(SRC)/Peripheral/src/ch32v20x_rtc.c \
                                $(SRC)/Peripheral/src/ch32v20x_pwr.c \
                                $(SRC)/Peripheral/src/ch32v20x_bkp.c

.PHONY: ble-link-selftest
ble-link-selftest: $(BLE_LINK_SELFTEST_TARGET).elf

.PHONY: ble-peripheral-pa-test
ble-peripheral-pa-test: $(BLE_PA_TEST_TARGET).hex $(BLE_PA_TEST_TARGET).bin

.PHONY: ble-pa-gpio-test
ble-pa-gpio-test: $(BLE_PA_GPIO_TEST_TARGET).hex $(BLE_PA_GPIO_TEST_TARGET).bin

.PHONY: wch-broadcaster-at2401c
wch-broadcaster-at2401c: $(WCH_BROADCASTER_PA_TARGET).hex $(WCH_BROADCASTER_PA_TARGET).bin

.PHONY: moepcb-broadcaster-at2401c
moepcb-broadcaster-at2401c: $(MOEPCB_BROADCASTER_TARGET).hex $(MOEPCB_BROADCASTER_TARGET).bin

# Listed explicitly on purpose.  This used to base itself on
# WCH_BROADCASTER_PA_SOURCES, but that variable is defined further down in this
# file, so the ":=" forward reference expanded to the empty string and the
# MoEPCB image silently lost the WCH sources it meant to inherit.
# moepcb_ble_irq.c is mandatory here: without a strong BB_IRQHandler the startup
# file's weak stub wins and BLE radio interrupts are never dispatched.  That is
# also why the WCH example's ch32v20x_it.c is not in this list (it would
# duplicate the same handler).
MOEPCB_BROADCASTER_SOURCES := $(DAP_DIR)/moepcb_broadcaster_at2401c_main.c \
                              $(DAP_DIR)/moepcb_ble_irq.c \
                              $(DAP_DIR)/moepcb_ble_freestanding.c \
                              $(DAP_DIR)/wch_broadcaster_freestanding.c \
                              $(WCH_BROADCASTER_HAL_DIR)/MCU.c \
                              $(WCH_BROADCASTER_HAL_DIR)/RTC.c \
                              $(WCH_BROADCASTER_HAL_DIR)/SLEEP.c \
                              $(WCH_BROADCASTER_HAL_DIR)/KEY.c \
                              $(WCH_BROADCASTER_HAL_DIR)/LED.c \
                              $(DAP_DIR)/moepcb_broadcaster_task.c \
                              $(WCH_BROADCASTER_DIR)/APP/system_ch32v20x.c \
                              $(DEBUG)/debug.c \
                              $(SRC)/Peripheral/src/ch32v20x_flash.c \
                              $(SRC)/Peripheral/src/ch32v20x_gpio.c \
                              $(SRC)/Peripheral/src/ch32v20x_rcc.c \
                              $(SRC)/Peripheral/src/ch32v20x_rtc.c \
                              $(SRC)/Peripheral/src/ch32v20x_pwr.c \
                              $(SRC)/Peripheral/src/ch32v20x_bkp.c \
                              $(SRC)/Peripheral/src/ch32v20x_exti.c \
                              $(SRC)/Peripheral/src/ch32v20x_misc.c \
                              $(SRC)/Peripheral/src/ch32v20x_adc.c \
                              $(SRC)/Peripheral/src/ch32v20x_crc.c

$(MOEPCB_BROADCASTER_TARGET).elf: $(MOEPCB_BROADCASTER_SOURCES) \
                                  $(STARTUP) $(BLE_SCHEDULER_SOURCE) \
                                  $(WCH_BROADCASTER_HAL_DIR)/Link.ld \
                                  $(WCH_BROADCASTER_COMPAT_DIR)/CONFIG.h \
                                  $(WCH_BROADCASTER_COMPAT_DIR)/ch32v20x_conf.h \
                                  $(WCH_BROADCASTER_COMPAT_DIR)/wchble.H Makefile | \
                                  $(BUILD) check-ble-sdk
	$(CC) -I$(WCH_BROADCASTER_COMPAT_DIR) $(CPPFLAGS) $(BLE_SDK_CPPFLAGS) \
		-I$(WCH_BROADCASTER_DIR)/APP/include \
		-I$(WCH_BROADCASTER_DIR)/Profile/include \
		-I$(WCH_BROADCASTER_HAL_DIR)/include \
		$(DAP_CFLAGS) $(MOEPCB_BROADCASTER_SOURCES) \
		$(BLE_SCHEDULER_SOURCE) $(STARTUP) -nostdlib \
		-T$(WCH_BROADCASTER_HAL_DIR)/Link.ld $(BLE_SDK_LDFLAGS) \
		-Wl,--gc-sections,-Map=$(MOEPCB_BROADCASTER_TARGET).map -o $@
	@if $(CROSS_COMPILE)nm -n $@ | awk '$$3 == "BB_IRQHandler" && $$2 ~ /^[Tt]$$/ { found = 1 } END { exit found ? 0 : 1 }'; then \
		echo "PASS: MoEPCB broadcaster BB_IRQHandler is a strong definition"; \
	else \
		echo "FAIL: MoEPCB broadcaster BB_IRQHandler is missing or weak" >&2; \
		exit 1; \
	fi
	$(IRQ_MRET_CHECK) $(RTCALARM_IRQ_ALLOW) $@
	$(SIZE) $@

$(MOEPCB_BROADCASTER_TARGET).hex: $(MOEPCB_BROADCASTER_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(MOEPCB_BROADCASTER_TARGET).bin: $(MOEPCB_BROADCASTER_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(WCH_BROADCASTER_PA_TARGET).elf: $(WCH_BROADCASTER_PA_SOURCES) \
                                  $(STARTUP) $(BLE_SCHEDULER_SOURCE) \
                                  $(WCH_BROADCASTER_HAL_DIR)/Link.ld \
                                  $(WCH_BROADCASTER_COMPAT_DIR)/CONFIG.h \
                                  $(WCH_BROADCASTER_COMPAT_DIR)/wchble.H Makefile | \
                                  $(BUILD) check-ble-sdk
	$(CC) -I$(WCH_BROADCASTER_COMPAT_DIR) $(CPPFLAGS) $(BLE_SDK_CPPFLAGS) \
		-I$(WCH_BROADCASTER_DIR)/APP/include \
		-I$(WCH_BROADCASTER_DIR)/Profile/include \
		-I$(WCH_BROADCASTER_HAL_DIR)/include \
		$(DAP_CFLAGS) $(WCH_BROADCASTER_PA_SOURCES) \
		$(BLE_SCHEDULER_SOURCE) $(STARTUP) -nostdlib \
		-T$(WCH_BROADCASTER_HAL_DIR)/Link.ld $(BLE_SDK_LDFLAGS) \
		-Wl,--gc-sections,-Map=$(WCH_BROADCASTER_PA_TARGET).map -o $@
	$(IRQ_MRET_CHECK) $(RTCALARM_IRQ_ALLOW) $@
	$(SIZE) $@

$(WCH_BROADCASTER_PA_TARGET).hex: $(WCH_BROADCASTER_PA_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(WCH_BROADCASTER_PA_TARGET).bin: $(WCH_BROADCASTER_PA_TARGET).elf
	$(OBJCOPY) -O binary $< $@

.PHONY: usb-dap-native-runtime-ble-peripheral
usb-dap-native-runtime-ble-peripheral: $(BLE_RUNTIME_BLE_PERIPHERAL_TARGET).hex \
                                       $(BLE_RUNTIME_BLE_PERIPHERAL_TARGET).bin

.PHONY: usb-dap-native-runtime-ble-central
usb-dap-native-runtime-ble-central: $(BLE_RUNTIME_BLE_CENTRAL_TARGET).hex \
                                    $(BLE_RUNTIME_BLE_CENTRAL_TARGET).bin

# The central rule below is the radio half of the discovery/interaction path:
# scan for the NUS UUID, connect, discover the service/characteristics/CCCD,
# then run the same MoEPCB link the Peripheral image serves.
$(BLE_LINK_SELFTEST_TARGET).elf: $(BLE_SELFTEST_SOURCES) $(BLE_SCHEDULER_SOURCE) $(BLE_LINKER_SCRIPT) $(BLE_ADAPTER_HEADERS) Makefile | $(BUILD) check-ble-sdk
	$(CC) $(CPPFLAGS) $(BLE_SDK_CPPFLAGS) $(CFLAGS) $(BLE_SELFTEST_SOURCES) $(BLE_SCHEDULER_SOURCE) $(STARTUP) -nostdlib -T$(BLE_LINKER_SCRIPT) $(BLE_SDK_LDFLAGS) $(BLE_SELFTEST_SYMBOL_FLAGS) -Wl,--gc-sections,-Map=$(BLE_LINK_SELFTEST_TARGET).map -o $@
	$(IRQ_MRET_CHECK) $@
	$(SIZE) $@

$(BLE_LINK_SELFTEST_TARGET).hex: $(BLE_LINK_SELFTEST_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(BLE_LINK_SELFTEST_TARGET).bin: $(BLE_LINK_SELFTEST_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(BLE_RUNTIME_BLE_PERIPHERAL_TARGET).elf: $(BLE_RUNTIME_BLE_SOURCES) $(BLE_RUNTIME_BLE_HARDWARE_SOURCES) $(STARTUP) $(BLE_RUNTIME_BLE_HEADERS) $(BLE_SCHEDULER_SOURCE) $(BLE_LINKER_SCRIPT) Makefile | $(BUILD) check-ble-sdk
	$(CC) $(CPPFLAGS) $(BLE_SDK_CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DMOEPCB_BLE_RUNTIME -DMOEPCB_BLE_ROLE=MOEPCB_BLE_ROLE_PERIPHERAL -DMOEPCB_BLE_EXTERNAL_PA $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) $(BLE_RUNTIME_BLE_SOURCES) $(BLE_RUNTIME_BLE_HARDWARE_SOURCES) $(BLE_SCHEDULER_SOURCE) $(STARTUP) -nostdlib -T$(BLE_LINKER_SCRIPT) $(BLE_SDK_LDFLAGS) -Wl,--gc-sections,-Map=$(BLE_RUNTIME_BLE_PERIPHERAL_TARGET).map -o $@
	@if $(CROSS_COMPILE)nm -n $@ | awk '$$3 == "BB_IRQHandler" && $$2 ~ /^[Tt]$$/ { found = 1 } END { exit found ? 0 : 1 }'; then \
		echo "PASS: BLE BB_IRQHandler is a strong definition"; \
	else \
		echo "FAIL: BLE BB_IRQHandler is missing or weak" >&2; \
		exit 1; \
	fi
	$(IRQ_MRET_CHECK) $@
	$(SIZE) $@

# USB-free BLE bring-up image. It publishes the bring-up stage on PC0..PC3
# (low four bits, -DMOEPCB_BLE_DIAG_GPIO) because there is no USB to read it
# over. The normal VCP image records the same codes and serves them through
# CMSIS-DAP vendor command 0x80/0x12 -- see firmware/tools/BLE_DIAG.md.
$(BLE_PA_TEST_TARGET).elf: $(BLE_PA_TEST_SOURCES) $(BLE_PA_TEST_HARDWARE_SOURCES) $(STARTUP) $(BLE_ADAPTER_HEADERS) $(BLE_SCHEDULER_SOURCE) $(BLE_LINKER_SCRIPT) Makefile | $(BUILD) check-ble-sdk
	$(CC) $(CPPFLAGS) $(BLE_SDK_CPPFLAGS) $(DAP_CFLAGS) -DMOEPCB_BLE_RUNTIME -DMOEPCB_BLE_ROLE=MOEPCB_BLE_ROLE_PERIPHERAL -DMOEPCB_BLE_EXTERNAL_PA -DMOEPCB_BLE_DIAG_GPIO $(BLE_PA_TEST_SOURCES) $(BLE_PA_TEST_HARDWARE_SOURCES) $(BLE_SCHEDULER_SOURCE) $(STARTUP) -nostdlib -T$(BLE_LINKER_SCRIPT) $(BLE_SDK_LDFLAGS) -Wl,--gc-sections,-Map=$(BLE_PA_TEST_TARGET).map -o $@
	@if $(CROSS_COMPILE)nm -n $@ | awk '$$3 == "BB_IRQHandler" && $$2 ~ /^[Tt]$$/ { found = 1 } END { exit found ? 0 : 1 }'; then \
		echo "PASS: BLE PA test BB_IRQHandler is a strong definition"; \
	else \
		echo "FAIL: BLE PA test BB_IRQHandler is missing or weak" >&2; \
		exit 1; \
	fi
	$(IRQ_MRET_CHECK) $@
	$(SIZE) $@

$(BLE_PA_TEST_TARGET).hex: $(BLE_PA_TEST_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(BLE_PA_TEST_TARGET).bin: $(BLE_PA_TEST_TARGET).elf
	$(OBJCOPY) -O binary $< $@

BLE_PA_GPIO_TEST_SOURCES := $(DAP_DIR)/moepcb_ble_pa_gpio_test_main.c \
                             $(DEBUG)/debug.c \
                             $(EXAMPLE)/system_ch32v20x.c \
                             $(SRC)/Peripheral/src/ch32v20x_gpio.c \
                             $(SRC)/Peripheral/src/ch32v20x_rcc.c \
                             $(SRC)/Peripheral/src/ch32v20x_misc.c

WCH_BROADCASTER_PA_SOURCES := $(DAP_DIR)/wch_broadcaster_at2401c_main.c \
                              $(DAP_DIR)/moepcb_ble_freestanding.c \
                              $(DAP_DIR)/wch_broadcaster_freestanding.c \
                              $(DAP_DIR)/moepcb_ble_irq.c \
                              $(WCH_BROADCASTER_DIR)/APP/broadcaster.c \
                              $(WCH_BROADCASTER_COMPAT_DIR)/ch32v20x_it.c \
                              $(WCH_BROADCASTER_DIR)/APP/system_ch32v20x.c \
                              $(WCH_BROADCASTER_DIR)/Profile/devinfoservice.c \
                              $(WCH_BROADCASTER_HAL_DIR)/MCU.c \
                              $(WCH_BROADCASTER_HAL_DIR)/RTC.c \
                              $(WCH_BROADCASTER_HAL_DIR)/SLEEP.c \
                              $(WCH_BROADCASTER_HAL_DIR)/KEY.c \
                              $(WCH_BROADCASTER_HAL_DIR)/LED.c \
                              $(DEBUG)/debug.c \
                              $(SRC)/Peripheral/src/ch32v20x_adc.c \
                              $(SRC)/Peripheral/src/ch32v20x_bkp.c \
                              $(SRC)/Peripheral/src/ch32v20x_crc.c \
                              $(SRC)/Peripheral/src/ch32v20x_dbgmcu.c \
                              $(SRC)/Peripheral/src/ch32v20x_dma.c \
                              $(SRC)/Peripheral/src/ch32v20x_exti.c \
                              $(SRC)/Peripheral/src/ch32v20x_flash.c \
                              $(SRC)/Peripheral/src/ch32v20x_gpio.c \
                              $(SRC)/Peripheral/src/ch32v20x_i2c.c \
                              $(SRC)/Peripheral/src/ch32v20x_iwdg.c \
                              $(SRC)/Peripheral/src/ch32v20x_misc.c \
                              $(SRC)/Peripheral/src/ch32v20x_pwr.c \
                              $(SRC)/Peripheral/src/ch32v20x_rcc.c \
                              $(SRC)/Peripheral/src/ch32v20x_rtc.c \
                              $(SRC)/Peripheral/src/ch32v20x_spi.c \
                              $(SRC)/Peripheral/src/ch32v20x_tim.c \
                              $(SRC)/Peripheral/src/ch32v20x_usart.c \
                              $(SRC)/Peripheral/src/ch32v20x_wwdg.c

$(BLE_PA_GPIO_TEST_TARGET).elf: $(BLE_PA_GPIO_TEST_SOURCES) $(STARTUP) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(BLE_PA_GPIO_TEST_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(BLE_PA_GPIO_TEST_TARGET).map -o $@
	$(SIZE) $@

$(BLE_PA_GPIO_TEST_TARGET).hex: $(BLE_PA_GPIO_TEST_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(BLE_PA_GPIO_TEST_TARGET).bin: $(BLE_PA_GPIO_TEST_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(BLE_RUNTIME_BLE_CENTRAL_TARGET).elf: $(FW_VERSION_HDR) $(BLE_RUNTIME_BLE_SOURCES) $(BLE_CENTRAL_RUNTIME_SOURCES) $(BLE_RUNTIME_BLE_HARDWARE_SOURCES) $(STARTUP) $(BLE_RUNTIME_BLE_HEADERS) $(BLE_CENTRAL_RUNTIME_HEADERS) $(BLE_SCHEDULER_SOURCE) $(BLE_LINKER_SCRIPT) Makefile | $(BUILD) check-ble-sdk
	$(CC) $(CPPFLAGS) $(BLE_SDK_CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DMOEPCB_BLE_RUNTIME -DMOEPCB_BLE_CENTRAL_RUNTIME -DMOEPCB_LED_SYNC -DMOEPCB_BLE_ROLE=MOEPCB_BLE_ROLE_CENTRAL $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) $(BLE_RUNTIME_BLE_SOURCES) $(BLE_CENTRAL_RUNTIME_SOURCES) $(BLE_RUNTIME_BLE_HARDWARE_SOURCES) $(BLE_SCHEDULER_SOURCE) $(STARTUP) -nostdlib -T$(BLE_LINKER_SCRIPT) $(BLE_SDK_LDFLAGS) -Wl,--gc-sections,-Map=$(BLE_RUNTIME_BLE_CENTRAL_TARGET).map -o $@
	@if $(CROSS_COMPILE)nm -n $@ | awk '$$3 == "BB_IRQHandler" && $$2 ~ /^[Tt]$$/ { found = 1 } END { exit found ? 0 : 1 }'; then \
		echo "PASS: BLE BB_IRQHandler is a strong definition"; \
	else \
		echo "FAIL: BLE BB_IRQHandler is missing or weak" >&2; \
		exit 1; \
	fi
	$(IRQ_MRET_CHECK) $@
	$(SIZE) $@

$(BLE_RUNTIME_BLE_PERIPHERAL_TARGET).hex: $(BLE_RUNTIME_BLE_PERIPHERAL_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(BLE_RUNTIME_BLE_PERIPHERAL_TARGET).bin: $(BLE_RUNTIME_BLE_PERIPHERAL_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(BLE_RUNTIME_BLE_CENTRAL_TARGET).hex: $(BLE_RUNTIME_BLE_CENTRAL_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(BLE_RUNTIME_BLE_CENTRAL_TARGET).bin: $(BLE_RUNTIME_BLE_CENTRAL_TARGET).elf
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
# Same driver, live view per pad in a fixed 2 s cycle instead of "largest delta
# wins". Use when a press on one pad also lifts a neighbour and the hue flickers
# too fast to read a number.
TOUCH_SELFTEST_PADS_TARGET := $(BUILD)/cirno_touch_selftest_pads

.PHONY: touch-selftest touch-selftest-baseline touch-selftest-pads
touch-selftest: $(TOUCH_SELFTEST_TARGET).hex $(TOUCH_SELFTEST_TARGET).bin

touch-selftest-baseline: $(TOUCH_SELFTEST_BASELINE_TARGET).hex $(TOUCH_SELFTEST_BASELINE_TARGET).bin

touch-selftest-pads: $(TOUCH_SELFTEST_PADS_TARGET).hex $(TOUCH_SELFTEST_PADS_TARGET).bin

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
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(TOUCH_TUNING_DEFS) $(TOUCH_SELFTEST_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(TOUCH_SELFTEST_TARGET).map -o $@
	$(SIZE) $@

$(TOUCH_SELFTEST_TARGET).hex: $(TOUCH_SELFTEST_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(TOUCH_SELFTEST_TARGET).bin: $(TOUCH_SELFTEST_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(TOUCH_SELFTEST_BASELINE_TARGET).elf: $(TOUCH_SELFTEST_SOURCES) $(STARTUP) $(TOUCH_SELFTEST_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) -DTOUCH_SELFTEST_FROZEN_BASELINE $(TOUCH_TUNING_DEFS) $(TOUCH_SELFTEST_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(TOUCH_SELFTEST_BASELINE_TARGET).map -o $@
	$(SIZE) $@

$(TOUCH_SELFTEST_BASELINE_TARGET).hex: $(TOUCH_SELFTEST_BASELINE_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(TOUCH_SELFTEST_BASELINE_TARGET).bin: $(TOUCH_SELFTEST_BASELINE_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(TOUCH_SELFTEST_PADS_TARGET).elf: $(TOUCH_SELFTEST_SOURCES) $(STARTUP) $(TOUCH_SELFTEST_HEADERS) Link.ld Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) -DTOUCH_SELFTEST_PER_PAD $(TOUCH_TUNING_DEFS) $(TOUCH_SELFTEST_SOURCES) $(STARTUP) $(DAP_LDFLAGS) -Wl,-Map=$(TOUCH_SELFTEST_PADS_TARGET).map -o $@
	$(SIZE) $@

$(TOUCH_SELFTEST_PADS_TARGET).hex: $(TOUCH_SELFTEST_PADS_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(TOUCH_SELFTEST_PADS_TARGET).bin: $(TOUCH_SELFTEST_PADS_TARGET).elf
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
	python3 tools/check_moepcb_ref.py
	$(CC) $(CPPFLAGS) $(CFLAGS) -fsyntax-only $(SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) -fsyntax-only $(DAP_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) -fsyntax-only $(USB_HID_PROBE_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) -fsyntax-only $(USB_DAP_NATIVE_RUNTIME_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -fsyntax-only $(USB_DAP_NATIVE_RUNTIME_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_CDC_VCP -fsyntax-only $(USB_DAP_NATIVE_RUNTIME_SOURCES) $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(SWD_SELFTEST_CLOCK_DEFS) -fsyntax-only $(SWD_SELFTEST_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(SWD_SELFTEST_CLOCK_DEFS) -DSWD_PINS_REIMU -fsyntax-only $(SWD_SELFTEST_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(TOUCH_TUNING_DEFS) -fsyntax-only $(LIGHTS_TOUCH_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(TOUCH_TUNING_DEFS) -fsyntax-only $(LIGHTS_TOUCH_HSI_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(TOUCH_TUNING_DEFS) -fsyntax-only $(TOUCH_SELFTEST_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) -DTOUCH_SELFTEST_PER_PAD $(TOUCH_TUNING_DEFS) -fsyntax-only $(TOUCH_SELFTEST_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) -DTOUCH_SELFTEST_FROZEN_BASELINE -fsyntax-only $(TOUCH_SELFTEST_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_CDC_VCP $(TOUCH_TUNING_DEFS) -fsyntax-only $(TOUCH_TELEMETRY_SOURCES)
# The MIDI personality reuses every shared file the v2 image does, so it has to
# be syntax-checked with its own two flags: the descriptor has a third branch
# inside MyCfgDescr[] and usb_cdc_acm.h renumbers the serial pair under it. A
# check that only ever sees the v2 branch proves nothing about this one.
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_CDC_VCP -DREIMU_MIDI_MODE -fsyntax-only \
		$(filter-out $(DAP_DIR)/usb_dap_v2.c,$(USB_DAP_NATIVE_RUNTIME_SOURCES)) \
		$(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_MIDI_SOURCES) \
		
# ... and the run-time switch, which is a fourth shape: both personalities in one
# image. Its descriptor file compiles both arms of the configuration table and
# its driver has a dispatch neither single-personality build sees, so a check
# that only ever saw those two proves nothing about this one.
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) -DREIMU_CDC_VCP -DREIMU_DUAL_TRANSPORT -fsyntax-only \
		$(filter-out $(DAP_DIR)/dap_util.c,$(USB_DAP_NATIVE_RUNTIME_SOURCES)) \
		$(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) \
		$(USB_DAP_NATIVE_RUNTIME_DUAL_SOURCES)
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) -nostartfiles -fsyntax-only $(DAP_DIR)/h1_pinmap_main.c

.PHONY: nearby test-nearby
nearby:
	$(MAKE) NEARBY=1 usb-dap-native-runtime-vcp

test-nearby: | $(BUILD)
	$(MOEPCB_LINK_HOST_CC) $(MOEPCB_LINK_HOST_CFLAGS) -DMOEPCB_NEARBY -I$(DAP_DIR) $(DAP_DIR)/moepcb_nearby.c tools/test_nearby.c -o $(BUILD)/nearby_test
	$(BUILD)/nearby_test
	$(MOEPCB_LINK_HOST_CC) $(MOEPCB_LINK_HOST_CFLAGS) -DMOEPCB_NEARBY -DMOEPCB_BLE_ROLE=1 -I$(DAP_DIR) $(DAP_DIR)/moepcb_peer_link.c tools/test_moepcb_peer_link.c -o $(BUILD)/nearby_gate_test
	$(BUILD)/nearby_gate_test
	$(MOEPCB_LINK_HOST_CC) $(MOEPCB_LINK_HOST_CFLAGS) -DMOEPCB_FIXED_PEER=0x010203040506ULL -DMOEPCB_BLE_ROLE=1 -I$(DAP_DIR) $(DAP_DIR)/moepcb_peer_link.c tools/test_moepcb_peer_link.c -o $(BUILD)/partner_test
	$(BUILD)/partner_test

# =============================================================================
# Bootloader + OTA-enabled Application + Factory Merged Image (CH32V208WBU6)
# =============================================================================
# Flash map (480 KiB):
#   0x08000000 .. 0x08003FFF ( 16 KiB) Bootloader (USB HID recovery + Slot B->A swap)
#   0x08004000 .. 0x0803BFFF (224 KiB) Slot A (app-vcp, active firmware)
#   0x0803C000 .. 0x08073FFF (224 KiB) Slot B (OTA staging)
#   0x08076000 .. 0x08076FFF (  4 KiB) OTA metadata
#   0x08077000 .. 0x08077FFF (  4 KiB) Config store
BOOTLOADER_TARGET  := $(BUILD)/$(BOARD_PREFIX)_bootloader
APP_VCP_TARGET     := $(BUILD)/$(BOARD_PREFIX)_app_vcp
FACTORY_VCP_TARGET := $(BUILD)/$(BOARD_PREFIX)_factory_vcp
BOOTLOADER_LINKER  := Link_bootloader.ld
# Use BackupUpgrade_IAP startup (mstatus = 0x1888, MPP=11) instead of SRC/Startup
# (0x88, MPP=00): SRC drops main() into U-mode on mret, which traps on the app's
# first `csrw` in handle_reset when boot_jump_to_app() jumps via jalr.
BOOTLOADER_STARTUP := $(SDK_DIR)/EVT/EXAM/BLE/BackupUpgrade_IAP/Startup/startup_ch32v20x_D8W.S
BLE_APP_LINKER     := Link_ble_app.ld

BOOTLOADER_SOURCES := $(DAP_DIR)/bootloader_main.c \
                      $(DAP_DIR)/moepcb_boot_core.c \
                      $(DAP_DIR)/moepcb_ota.c \
                      $(DAP_DIR)/moepcb_device_id.c \
                      $(DAP_DIR)/moepcb_ble_freestanding.c \
                      $(DAP_DIR)/usb_hid_probe_device.c \
                      $(DAP_DIR)/usb_hid_probe_desc.c \
                      $(DEBUG)/debug.c \
                      $(EXAMPLE)/system_ch32v20x.c \
                      $(SRC)/Peripheral/src/ch32v20x_rcc.c \
                      $(SRC)/Peripheral/src/ch32v20x_gpio.c \
                      $(SRC)/Peripheral/src/ch32v20x_misc.c \
                      $(SRC)/Peripheral/src/ch32v20x_flash.c

BOOTLOADER_HEADERS := $(DAP_DIR)/moepcb_boot_meta.h \
                      $(DAP_DIR)/moepcb_boot_core.h \
                      $(DAP_DIR)/moepcb_ota.h \
                      $(DAP_DIR)/moepcb_device_id.h \
                      $(DAP_DIR)/usb_hid_probe_device.h \
                      $(DAP_DIR)/usb_hid_probe_desc.h \
                      $(DAP_DIR)/usb_hid_probe_class.h

.PHONY: bootloader app-vcp factory-vcp test-bootloader-ota
bootloader: $(BOOTLOADER_TARGET).hex $(BOOTLOADER_TARGET).bin
app-vcp: $(APP_VCP_TARGET).hex $(APP_VCP_TARGET).bin
factory-vcp: $(FACTORY_VCP_TARGET).bin

$(BOOTLOADER_TARGET).elf: $(FW_VERSION_HDR) $(BOOTLOADER_SOURCES) $(BOOTLOADER_HEADERS) $(BOOTLOADER_STARTUP) $(BOOTLOADER_LINKER) Makefile | $(BUILD) check-sdk
	$(CC) $(CPPFLAGS) $(DAP_CFLAGS) \
		-DMOEPCB_BOOTLOADER_IMAGE -DMOEPCB_RUNTIME_DEVICE_ID \
		$(BOOTLOADER_SOURCES) $(BOOTLOADER_STARTUP) -nostdlib -lgcc \
		-T$(BOOTLOADER_LINKER) \
		-Wl,--gc-sections,-Map=$(BOOTLOADER_TARGET).map -o $@
	$(IRQ_MRET_CHECK) $@
	python3 tools/check_cfg_desc.py --quiet $@
	$(SIZE) $@

$(BOOTLOADER_TARGET).hex: $(BOOTLOADER_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(BOOTLOADER_TARGET).bin: $(BOOTLOADER_TARGET).elf
	$(OBJCOPY) -O binary $< $@
	@sz=$$(stat -c %s $@); \
	if [ $$sz -gt 16384 ]; then \
		echo "FAIL: $@ is $$sz B (> 16384 B bootloader partition)" >&2; exit 1; \
	fi; \
	echo "PASS: $@ is $$sz B (<= 16384 B)"

$(APP_VCP_TARGET).elf: $(FW_VERSION_HDR) \
                       $(filter-out $(DAP_DIR)/dap_util.c,$(USB_DAP_NATIVE_RUNTIME_SOURCES)) \
                       $(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) \
                       $(USB_DAP_NATIVE_RUNTIME_DUAL_SOURCES) \
                       $(BLE_ADAPTER_SOURCES) \
                       $(DAP_DIR)/moepcb_peer_link.c \
                       $(DAP_DIR)/moepcb_ble_irq.c \
                       $(DAP_DIR)/moepcb_fault_report.c \
                       $(DAP_DIR)/moepcb_boot_core.c \
                       $(DAP_DIR)/moepcb_ota.c \
                       $(SRC)/Peripheral/src/ch32v20x_flash.c \
                       $(SRC)/Peripheral/src/ch32v20x_rtc.c \
                       $(SRC)/Peripheral/src/ch32v20x_pwr.c \
                       $(SRC)/Peripheral/src/ch32v20x_bkp.c \
                       $(SRC)/Peripheral/src/ch32v20x_iwdg.c \
                       $(DEBUG)/debug.c $(STARTUP) \
                       $(USB_DAP_NATIVE_RUNTIME_HEADERS) \
                       $(DAP_DIR)/moepcb_boot_meta.h \
                       $(DAP_DIR)/moepcb_boot_core.h \
                       $(DAP_DIR)/moepcb_ota.h \
                       $(DAP_DIR)/uart_dma.h \
                       $(DAP_DIR)/moepcb_peer_link.h \
                       $(DAP_DIR)/moepcb_fault_report.h \
                       $(BLE_SCHEDULER_SOURCE) $(BLE_APP_LINKER) Makefile | \
                       $(BUILD) check-ble-sdk
	$(CC) $(CPPFLAGS) $(BLE_SDK_CPPFLAGS) $(DAP_CFLAGS) $(RUNTIME_DEFS) \
		-DREIMU_CDC_VCP -DREIMU_DUAL_TRANSPORT \
		-DMOEPCB_BLE_RUNTIME -DMOEPCB_LED_SYNC -DMOEPCB_BLE_ROLE=MOEPCB_BLE_ROLE_PERIPHERAL \
		-DMOEPCB_BLE_EXTERNAL_PA \
		-DMOEPCB_OTA_ENABLE -DCIRNO_CONFIG_FLASH_ADDR=0x08077000U \
		$(PATTERN_DEFS) $(BRIGHTNESS_DEFS) $(SWDPIN_DEFS) \
		$(filter-out $(DAP_DIR)/dap_util.c,$(USB_DAP_NATIVE_RUNTIME_SOURCES)) \
		$(USB_DAP_NATIVE_RUNTIME_VCP_SOURCES) $(USB_DAP_NATIVE_RUNTIME_DUAL_SOURCES) $(BLE_ADAPTER_SOURCES) \
		$(DAP_DIR)/moepcb_peer_link.c \
		$(DAP_DIR)/moepcb_ble_irq.c \
		$(DAP_DIR)/moepcb_fault_report.c \
		$(DAP_DIR)/moepcb_boot_core.c \
		$(DAP_DIR)/moepcb_ota.c \
		$(SRC)/Peripheral/src/ch32v20x_flash.c \
		$(SRC)/Peripheral/src/ch32v20x_rtc.c \
		$(SRC)/Peripheral/src/ch32v20x_pwr.c \
		$(SRC)/Peripheral/src/ch32v20x_bkp.c \
		$(SRC)/Peripheral/src/ch32v20x_iwdg.c $(DEBUG)/debug.c \
		$(BLE_SCHEDULER_SOURCE) $(STARTUP) -nostdlib \
		-T$(BLE_APP_LINKER) $(BLE_SDK_LDFLAGS) \
		-Wl,--gc-sections,-Map=$(APP_VCP_TARGET).map -o $@
	$(IRQ_MRET_CHECK) $@
	python3 tools/check_cfg_desc.py --quiet $@
	$(SIZE) $@

$(APP_VCP_TARGET).hex: $(APP_VCP_TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(APP_VCP_TARGET).bin: $(APP_VCP_TARGET).elf
	$(OBJCOPY) -O binary $< $@
	@sz=$$(stat -c %s $@); \
	if [ $$sz -gt 229376 ]; then \
		echo "FAIL: $@ is $$sz B (> 229376 B Slot A partition)" >&2; exit 1; \
	fi; \
	echo "PASS: $@ is $$sz B (<= 229376 B)"

$(FACTORY_VCP_TARGET).bin: $(BOOTLOADER_TARGET).bin $(APP_VCP_TARGET).bin
	python3 -c 'import pathlib, sys; b = pathlib.Path(sys.argv[1]).read_bytes(); a = pathlib.Path(sys.argv[2]).read_bytes(); assert len(b) <= 16384 and len(a) <= 229376; pathlib.Path(sys.argv[3]).write_bytes(b + b"\xff" * (16384 - len(b)) + a); print(f"PASS: {sys.argv[3]} = {16384 + len(a)} B (boot {len(b)} B + pad + app {len(a)} B)")' \
		$(BOOTLOADER_TARGET).bin $(APP_VCP_TARGET).bin $@

test-bootloader-ota: | $(BUILD)
	$(MOEPCB_LINK_HOST_CC) $(MOEPCB_LINK_HOST_CFLAGS) -DMOEPCB_OTA_HOST_TEST -I$(DAP_DIR) \
		$(DAP_DIR)/moepcb_boot_core.c $(DAP_DIR)/moepcb_ota.c tools/test_bootloader_ota.c \
		-o $(BUILD)/bootloader_ota_host_test
	$(BUILD)/bootloader_ota_host_test
