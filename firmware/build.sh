#!/usr/bin/env bash
#
# Build the images this board is actually shipped with, and drop every other
# artifact from build/.
#
# Three images are kept:
#   cirno_usb_dap_native_runtime_vcp  probe (CMSIS-DAP v1 + v2) + VCP + lights + touch
#   cirno_lights_touch                lighting + touch only, no USB
#   cirno_lights_touch_hsi            the same, clocked from the internal HSI
#
# Everything else (selftest/diagnostic/experiment images) is deleted, so that a
# stale .bin left over from a bench session can never be flashed by mistake.
# All of them are still reachable through their make targets; this script only
# decides what is left lying around.
#
# Usage:
#   firmware/build.sh                 # build the three, prune the rest
#   firmware/build.sh --no-prune      # build only, leave build/ alone
#   firmware/build.sh --prune-only    # prune only, no build
#
# Environment:
#   CROSS_COMPILE   toolchain prefix; auto-detected when unset
#   SDK_DIR         ch32v20x checkout; defaults to ../vendor/ch32v20x
#   PATTERN / BRIGHTNESS / TOUCH_*   forwarded to make, as usual
#
# fish:  ./firmware/build.sh
#
# Reference: openwch/ch32v20x (pinned by SDK_REVISION in the Makefile)
# https://github.com/openwch/ch32v20x

set -euo pipefail

HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
cd "$HERE"

BUILD_DIR="$HERE/build"
SDK_DIR="${SDK_DIR:-../vendor/ch32v20x}"

IMAGES=(
    cirno_usb_dap_native_runtime_vcp
    cirno_lights_touch
    cirno_lights_touch_hsi
)

# make targets, in build order. The VCP image goes last because its checks (the
# configuration descriptor walk and the vector-table mret gate) are the slowest
# and the ones most likely to fail.
TARGETS=(
    lights-touch
    lights-touch-hsi
    usb-dap-native-runtime-vcp
)

do_build=1
do_prune=1
for arg in "$@"; do
    case "$arg" in
        --no-prune) do_prune=0 ;;
        --prune-only) do_build=0 ;;
        -h|--help) sed -n '2,30p' "$HERE/$(basename -- "${BASH_SOURCE[0]}")" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "build.sh: unknown option '$arg' (try --help)" >&2; exit 2 ;;
    esac
done

# --- toolchain -------------------------------------------------------------
#
# The Makefile defaults to riscv-none-embed-, which this machine does not have.
# PlatformIO's riscv32-esp-elf is the same ISA/ABI (rv32imac/ilp32) and is what
# every measurement in docs/ was built with, so it is the fallback.
if [ -z "${CROSS_COMPILE:-}" ]; then
    if command -v riscv-none-embed-gcc >/dev/null 2>&1; then
        CROSS_COMPILE="riscv-none-embed-"
    elif [ -x "$HOME/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf-gcc" ]; then
        CROSS_COMPILE="$HOME/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf-"
    else
        echo "build.sh: no RISC-V toolchain found." >&2
        echo "  Install riscv-none-embed-, or set CROSS_COMPILE=<prefix>." >&2
        echo "  PlatformIO's riscv32-esp-elf is accepted and is what docs/ was built with." >&2
        exit 1
    fi
fi
export CROSS_COMPILE

if [ ! -d "$SDK_DIR" ]; then
    echo "build.sh: SDK_DIR '$SDK_DIR' does not exist." >&2
    echo "  git clone https://github.com/openwch/ch32v20x vendor/ch32v20x" >&2
    echo "  git -C vendor/ch32v20x checkout baef0054588f4826548429ff4e7a9257d752ef2f" >&2
    exit 1
fi

echo "toolchain: ${CROSS_COMPILE}gcc"
echo "sdk:       $SDK_DIR"
echo

# --- build -----------------------------------------------------------------
if [ "$do_build" -eq 1 ]; then
    # The firmware version header carries the git commit and is a prerequisite of
    # the image rules, so it has to exist before anything includes DAP.h. It is
    # generated first and explicitly: `make check` only runs -fsyntax-only and
    # would otherwise either fail on the missing include or leave a header from a
    # previous commit in place, which is how "the fix does not work" turned out to
    # mean "the image is older than the source" more than once.
    echo "== make build/fw_version.h"
    make -s SDK_DIR="$SDK_DIR" CROSS_COMPILE="$CROSS_COMPILE" build/fw_version.h

    # make check is the crate-wide syntax gate plus the moepcb-reference drift
    # check; it is cheap and it is the gate that keeps the LED docs honest.
    echo "== make check"
    make -s SDK_DIR="$SDK_DIR" CROSS_COMPILE="$CROSS_COMPILE" check

    for target in "${TARGETS[@]}"; do
        echo "== make $target"
        make -s SDK_DIR="$SDK_DIR" CROSS_COMPILE="$CROSS_COMPILE" "$target"
    done

    echo
    echo "== verify"
    # The configuration descriptor is hand counted and a wrong wTotalLength is a
    # host-side "descriptor error" that names nothing useful. Walk it out of the
    # ELF before this image can be flashed.
    #
    # The runtime image carries BOTH personalities now (DAP v2 and USB-MIDI), so
    # the checker validates two tables rather than one. It prints which one
    # failed, because "descriptor error" alone cannot tell them apart.
    python3 tools/check_cfg_desc.py --quiet "build/${IMAGES[0]}.elf"
    # Every installed handler must be able to leave its trap with mret; this
    # toolchain ignores WCH's interrupt attribute and the baseband bridge would
    # otherwise kill the board on the first radio interrupt.
    python3 tools/check_irq_mret.py \
        --objdump "${CROSS_COMPILE}objdump" --readelf "${CROSS_COMPILE}readelf" \
        "build/${IMAGES[0]}.elf"
    echo
fi

# --- prune -----------------------------------------------------------------
if [ "$do_prune" -eq 1 ]; then
    echo "== prune build/ (keeping only the shipped images)"
    shopt -s nullglob
    removed=0
    for path in "$BUILD_DIR"/*; do
        base="$(basename -- "$path")"
        case "$base" in
            # Shipped images: .elf/.bin/.hex/.map
            cirno_usb_dap_native_runtime_vcp.*|\
            cirno_lights_touch.*|\
            cirno_lights_touch_hsi.*)
                continue
                ;;
            # Host-side unit-test binaries. Not board images, and not produced
            # by this script, but they cost a rebuild to reproduce.
            moepcb_*_host_test)
                continue
                ;;
            # The generated version header. Not a board image either, but
            # removing it makes the next incremental build regenerate it and
            # therefore relink every image -- and, worse, a build that only
            # checks syntax would then fail on the missing include.
            fw_version.h|fw_version.h.tmp)
                continue
                ;;
        esac
        rm -rf -- "$path"
        echo "  removed $base"
        removed=$((removed + 1))
    done
    shopt -u nullglob
    [ "$removed" -eq 0 ] && echo "  nothing to remove"
    echo
fi

# --- summary ---------------------------------------------------------------
echo "== shipped images"
for name in "${IMAGES[@]}"; do
    bin="$BUILD_DIR/$name.bin"
    if [ -f "$bin" ]; then
        printf '  %-8s %s\n' "$(stat -c %s "$bin") B" "build/$name.bin"
    else
        printf '  %-8s %s\n' "MISSING" "build/$name.bin"
    fi
done

cat <<'EOF'

flash (chip must be in the 4348:55e0 bootloader):
  wchisp flash firmware/build/cirno_usb_dap_native_runtime_vcp.bin   # probe + VCP
  wchisp flash firmware/build/cirno_lights_touch.bin                 # lights + touch only
  wchisp flash firmware/build/cirno_lights_touch_hsi.bin             # ... when X1 is suspect
EOF
