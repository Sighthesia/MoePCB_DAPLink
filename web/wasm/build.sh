#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
clang --target=wasm32 -DMOEPCB_RUNTIME_DEVICE_ID -Iwasm -I../firmware/dap -Oz -nostdlib -Wl,--no-entry -Wl,--export=step -Wl,--export=sequence -Wl,--export=LED_Animation_WebSequence \
  -Wl,--export=LED_Animation_Init -Wl,--export=LED_Animation_SetPattern \
  -Wl,--export=LED_Animation_SetBrightness -Wl,--export=LED_Animation_SetAngry \
  -Wl,--export=LED_Animation_Acknowledge wasm/preview.c -o public/effects.wasm
clang --target=wasm32 -Iwasm -Oz -nostdlib -Wl,--no-entry -Wl,--export=step -Wl,--export=LED_Animation_Init wasm/reimu.c -o public/reimu.wasm
