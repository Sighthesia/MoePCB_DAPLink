# 2026-12-15 LED transition / 100 Hz activity smoothing (ad25dd6)

## Host-verified behaviour

`python3 -m unittest firmware/tools/test_led_transitions.py` (7 tests) compiles the real
`led_animation.c` and samples the written RGB every 10 ms frame:

- charge ramp: continuous between the 100 ms touch levels, max RGB step 8/frame, no flat run > 4 frames during the rise;
- charge entry: fades in from the normal pattern over many frames (no hard cut);
- held charge: max RGB step 1/frame (stable warm spatial hue wave, no random flicker);
- release burst: peak > 150, max RGB step <= 16/frame, returns to base;
- remote charge drop: smooth fade back to base;
- brightness transitions: gaming 1->3 / 3->0 monotonic over >8 changing frames, <=10 levels/frame, settles within 35 frames;
- icy brightness transition: eases despite the 50 Hz reference-chase hold beat, <=3 levels/frame.

All host suites run together: 73 tests pass (`test_led_brightness`, `test_led_icy_star`,
`test_led_transitions`, `test_panel_key`, `test_key_input`). `make check` and
`make test-nearby` pass; nearby image reports `ad25dd6`.

## Hardware

Both boards flashed `ad25dd6` (two wchisp `Verify OK`), runtime version query reports
`ad25dd6`. A recorded activity overlay excursion on 3-2.2
(`hw_a_activity_event.csv`, 95 samples at ~10 ms):

- rise 25 -> 234 over ~0.58 s, max per-frame RGB delta +4..6;
- decay 234 -> 25 over ~0.15 s (crossfade), max per-frame RGB delta 14;
- no single-frame cut or 0/255 flash.

Local head-charge and brightness transitions on 3-2.3 were not captured in the same run
because that board re-enumerated mid-monitoring; those are covered by the host harness.
