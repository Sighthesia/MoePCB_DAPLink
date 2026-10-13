# Task 2 Report: MoEPCB standalone frame protocol review fixes

- Status: **Complete**
- Date: 2026-10-13
- Branch: `feat/moepcb-ble-wireless`
- Base implementation reviewed: `2381121 feat(bluetooth): add MoEPCB wireless frame codec`

## Review findings fixed

1. **Multi-frame input loss** — added `MoEPCB_LinkParserFeedConsumed()`, which returns the caller-owned byte count consumed for exactly one emitted frame. The C parser keeps a bounded replay buffer for bytes discovered during recovery; callers repeat with `data + consumed` to drain the same input buffer without dropping later frames.
2. **CRC/invalid-candidate resynchronization** — C and Python now scan a completed bad candidate for the next `0x4D 0x50` SOF, replay that suffix, and preserve a trailing `0x4D` across fragments. This covers bad CRCs, unsupported versions, invalid lengths, nested SOFs, and split SOF pairs.
3. **Reproducible C host behavior test** — added `firmware/tools/test_moepcb_link_protocol.c`; it covers CRC, 192-byte payload / 202-byte frame limits, fragmented input, multiple frames, CRC recovery, split trailing SOF recovery, and sequence behavior.
4. **Connection reset contract** — documented and aligned C/Python semantics. `0x80` on the first frame of a new generation clears the sequence window, increments generation, and accepts that frame as NEW. Retransmitting the same flagged sequence remains DUPLICATE and does not increment generation again.
5. **Sequence edge cases** — added explicit initialization/reset APIs, 8-bit wrap coverage, and exact half-range `0x80` stale behavior.

## Files changed

- `firmware/dap/moepcb_link_protocol.h/.c`
- `firmware/tools/moepcb_link_reference.py`
- `firmware/tools/test_moepcb_link_protocol.py`
- `firmware/tools/test_moepcb_link_protocol.c`
- `firmware/Makefile` — reproducible `test-moepcb-link` host target
- `docs/superpowers/specs/2026-10-12-bluetooth-wireless-link-design.md` — reset-flag contract

No wire-format fields or constants changed. The C implementation remains freestanding, allocation-free, bounded, and BLE/USB independent.

## Commands and outputs

| Command | Result |
|---|---|
| `make test-moepcb-link` from `firmware/` | exit 0; Python **18 tests OK**, `py_compile` exit 0, C host harness prints `moepcb_link_protocol C host tests: PASS` |
| `python3 -m unittest -v firmware/tools/test_moepcb_link_protocol.py` | exit 0; **18 tests OK** |
| `cc -std=c99 -Wall -Wextra -Werror -pedantic -fsanitize=address,undefined -fno-omit-frame-pointer -Ifirmware/dap firmware/dap/moepcb_link_protocol.c firmware/tools/test_moepcb_link_protocol.c -o /tmp/opencode/moepcb_link_protocol_host_test_san && /tmp/opencode/moepcb_link_protocol_host_test_san` | exit 0; `moepcb_link_protocol C host tests: PASS` |
| `python3 -m py_compile firmware/tools/moepcb_link_reference.py firmware/tools/test_moepcb_link_protocol.py` | exit 0 |
| `git diff --check` | exit 0; no whitespace errors |

## Round 2 review fix

The scoped re-review found that the public legacy `MoEPCB_LinkParserFeed()` wrapper
still discarded the consumed-byte result. It could therefore emit the first frame
from a multi-frame buffer and silently drop the trailing bytes. The unsafe wrapper
and declaration were removed; `MoEPCB_LinkParserFeedConsumed()` is now the only
public feed API and its contract requires callers to advance by `consumed` until
the input fragment is drained. The C regression now calls that public API with two
back-to-back frames in one buffer and asserts both emitted frames and both consumed
lengths.

## Round 2 commands and outputs

| Command | Result |
|---|---|
| `make -C firmware test-moepcb-link` | exit 0; Python **18 tests OK**, `py_compile` exit 0, C host harness prints `moepcb_link_protocol C host tests: PASS` |
| `rg -n "MoEPCB_LinkParserFeed\\b" firmware docs/superpowers/plans/2026-10-12-bluetooth-wireless-link.md` | exit 1; no unsafe legacy API declaration, definition, or caller remains |
| `git diff --check` | exit 0; no whitespace errors |

## Commit

- Initial review fixes committed with conventional message `fix(bluetooth): harden link parser recovery`.
- Round 2 API-hazard fix committed with conventional message `fix(bluetooth): remove unsafe parser feed API`.
