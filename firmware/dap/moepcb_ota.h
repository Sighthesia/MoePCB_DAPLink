#ifndef MOEPCB_OTA_H
#define MOEPCB_OTA_H

#include <stdint.h>
#include "moepcb_boot_meta.h"

/* Unified OTA protocol shared across:
 *   1. USB WebHID in App mode         (vendor subcommand 0x29 -> writes Slot B)
 *   2. BLE NUS in App mode            (peer command 0x32      -> writes Slot B)
 *   3. USB WebHID in Bootloader mode  (vendor subcommand 0x29 -> writes Slot A)
 *
 * Request layout (after transport prefix):
 *   [0]      ota_op (MOEPCB_OTA_OP_*)
 *   [1..]    op-specific payload
 *
 * Response layout (after transport prefix):
 *   [0]      0x69 (MOEPCB_OTA_RSP_MAGIC)
 *   [1]      status (MOEPCB_OTA_STATUS_*)
 *   [2]      ota_op echo
 *   [3..]    op-specific payload
 */

#define MOEPCB_OTA_PROTO_VERSION    1U
#define MOEPCB_OTA_RSP_MAGIC        0x69U
#define MOEPCB_OTA_AUTH_MAGIC       0xA5U

#define MOEPCB_OTA_MODE_APP         0U /* Staging into Slot B */
#define MOEPCB_OTA_MODE_BOOTLOADER  1U /* Direct recovery into Slot A */

#define MOEPCB_OTA_OP_INFO          0x00U
#define MOEPCB_OTA_OP_BEGIN         0x01U
#define MOEPCB_OTA_OP_DATA          0x02U
#define MOEPCB_OTA_OP_COMMIT        0x03U
#define MOEPCB_OTA_OP_ABORT         0x04U
#define MOEPCB_OTA_OP_REBOOT        0x05U

#define MOEPCB_OTA_STATUS_OK            0x00U
#define MOEPCB_OTA_STATUS_BAD_ARG       0x01U
#define MOEPCB_OTA_STATUS_BAD_BOARD     0x02U
#define MOEPCB_OTA_STATUS_TOO_LARGE     0x03U
#define MOEPCB_OTA_STATUS_NOT_ACTIVE    0x04U
#define MOEPCB_OTA_STATUS_BAD_OFFSET    0x05U
#define MOEPCB_OTA_STATUS_FLASH_ERR     0x06U
#define MOEPCB_OTA_STATUS_CRC_MISMATCH  0x07U
#define MOEPCB_OTA_STATUS_BAD_IMAGE     0x08U
#define MOEPCB_OTA_STATUS_UNKNOWN_OP    0x09U

/* Max firmware bytes per OTA_DATA packet for each transport:
 *   USB HID 64B report: [0x80, 0x29, 0x02, off(4), len(1)] = 8 B header -> 56 B left; use 48 B (4-byte aligned).
 *   BLE NUS 192B link:  [0x32, 0x02, off(4), len(1)]       = 7 B header -> use 128 B (4-byte aligned). */
#define MOEPCB_OTA_USB_MAX_CHUNK    48U
#define MOEPCB_OTA_BLE_MAX_CHUNK    128U

typedef struct {
    const moepcb_flash_ops_t *flash;
    uint8_t  mode;          /* MOEPCB_OTA_MODE_APP or MOEPCB_OTA_MODE_BOOTLOADER */
    uint8_t  board_id;      /* MOEPCB_THIS_BOARD_ID */
    uint8_t  active;        /* 1 while a download session is open */
    uint8_t  reboot_pending;/* 0 = none, 1 = normal reboot, 2 = reboot to DFU */
    uint32_t target_base;   /* MOEPCB_SLOT_B_ADDR (App) or MOEPCB_SLOT_A_ADDR (Boot) */
    uint32_t slot_size;     /* MOEPCB_SLOT_A_SIZE (224 KiB) */
    uint32_t expected_size;
    uint32_t expected_crc32;
    uint32_t written;
    uint32_t erased_end;    /* Relative offset up to which pages have been erased */
    /* 256-byte staging buffer so USB (48 B) / BLE (128 B) writes flush in a
     * single CH32V20x FLASH_ProgramPage_Fast() pulse instead of 12/32 word writes. */
    uint32_t page_buf_base; /* Relative offset of buffered 256 B page (0xFFFFFFFF if none) */
    uint16_t page_buf_len;  /* Bytes currently valid in page_buf (0..256) */
    uint8_t  page_buf[256] __attribute__((aligned(4)));
} moepcb_ota_ctx_t;

void MoEPCB_OtaInit(moepcb_ota_ctx_t *ctx,
                    const moepcb_flash_ops_t *flash,
                    uint8_t mode,
                    uint8_t board_id);

/* Handle one OTA command.
 * max_chunk: transport chunk limit (e.g. MOEPCB_OTA_USB_MAX_CHUNK or MOEPCB_OTA_BLE_MAX_CHUNK).
 * Returns response length written into resp (always >= 3 when resp_cap >= 3). */
uint16_t MoEPCB_OtaHandle(moepcb_ota_ctx_t *ctx,
                          uint16_t max_chunk,
                          const uint8_t *req,
                          uint16_t req_len,
                          uint8_t *resp,
                          uint16_t resp_cap);

/* Returns 0 if no reboot requested, 1 for normal reboot, 2 for DFU reboot. */
uint8_t MoEPCB_OtaRebootPending(const moepcb_ota_ctx_t *ctx);

/* Singleton helper for firmware runtime (USB + BLE share the same OTA session). */
moepcb_ota_ctx_t *MoEPCB_OtaGlobal(void);
void MoEPCB_OtaGlobalInit(uint8_t mode);

/* Request deferred reboot helpers (called from main loop after USB/BLE reply drains). */
void MoEPCB_BootExecuteReboot(uint8_t to_dfu);

#endif /* MOEPCB_OTA_H */
