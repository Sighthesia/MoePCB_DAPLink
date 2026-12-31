#include "moepcb_ota.h"
#include "moepcb_boot_core.h"

#include <stddef.h>

#if !defined(MOEPCB_OTA_HOST_TEST)
#include "ch32v20x.h"
#endif

static uint32_t get_u32_le(const uint8_t *p)
{
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8U) |
           ((uint32_t)p[2] << 16U) |
           ((uint32_t)p[3] << 24U);
}

static void put_u16_le(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8U) & 0xFFU);
}

static void put_u32_le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8U) & 0xFFU);
    p[2] = (uint8_t)((v >> 16U) & 0xFFU);
    p[3] = (uint8_t)((v >> 24U) & 0xFFU);
}

static uint16_t make_status(uint8_t *resp, uint16_t resp_cap, uint8_t op, uint8_t status)
{
    if (resp_cap < 3U)
    {
        return 0U;
    }
    resp[0] = MOEPCB_OTA_RSP_MAGIC;
    resp[1] = status;
    resp[2] = op;
    return 3U;
}

void MoEPCB_OtaInit(moepcb_ota_ctx_t *ctx,
                    const moepcb_flash_ops_t *flash,
                    uint8_t mode,
                    uint8_t board_id)
{
    if (ctx == NULL)
    {
        return;
    }
    ctx->flash          = flash;
    ctx->mode           = mode;
    ctx->board_id       = board_id;
    ctx->active         = 0U;
    ctx->reboot_pending = 0U;
    ctx->target_base    = (mode == MOEPCB_OTA_MODE_BOOTLOADER)
                              ? MOEPCB_SLOT_A_ADDR
                              : MOEPCB_SLOT_B_ADDR;
    ctx->slot_size      = MOEPCB_SLOT_A_SIZE;
    ctx->expected_size  = 0U;
    ctx->expected_crc32 = 0U;
    ctx->written        = 0U;
    ctx->erased_end     = 0U;
    ctx->page_buf_base  = 0xFFFFFFFFU;
    ctx->page_buf_len   = 0U;
}

static int ota_flush_page_buf(moepcb_ota_ctx_t *ctx)
{
    uint32_t i;
    uint32_t addr;
    uint32_t words[64];

    if (ctx->page_buf_len == 0U || ctx->page_buf_base == 0xFFFFFFFFU)
    {
        return 0;
    }

    /* Erase any 4 KiB pages covering this 256 B page. */
    while (ctx->erased_end < (ctx->page_buf_base + ctx->page_buf_len))
    {
        if (ctx->flash->erase_page(ctx->target_base + ctx->erased_end) != 0)
        {
            return -1;
        }
        ctx->erased_end += MOEPCB_FLASH_PAGE_SIZE;
    }

    /* Pad tail of partial final page with 0xFF. */
    for (i = ctx->page_buf_len; i < 256U; ++i)
    {
        ctx->page_buf[i] = 0xFFU;
    }
    for (i = 0U; i < 64U; ++i)
    {
        words[i] = get_u32_le(&ctx->page_buf[i * 4U]);
    }

    addr = ctx->target_base + ctx->page_buf_base;
    if ((ctx->flash->program_page_fast != NULL) && ((addr & 0xFFU) == 0U))
    {
        if (ctx->flash->program_page_fast(addr, words) != 0)
        {
            return -1;
        }
    }
    else
    {
        uint32_t wcount = ((uint32_t)ctx->page_buf_len + 3U) / 4U;
        for (i = 0U; i < wcount; ++i)
        {
            if (ctx->flash->program_word(addr + (i * 4U), words[i]) != 0)
            {
                return -1;
            }
        }
    }

    ctx->page_buf_base = 0xFFFFFFFFU;
    ctx->page_buf_len  = 0U;
    return 0;
}

uint8_t MoEPCB_OtaRebootPending(const moepcb_ota_ctx_t *ctx)
{
    return (ctx != NULL) ? ctx->reboot_pending : 0U;
}

uint16_t MoEPCB_OtaHandle(moepcb_ota_ctx_t *ctx,
                          uint16_t max_chunk,
                          const uint8_t *req,
                          uint16_t req_len,
                          uint8_t *resp,
                          uint16_t resp_cap)
{
    uint8_t op;

    if ((ctx == NULL) || (ctx->flash == NULL) || (req == NULL) ||
        (req_len < 1U) || (resp == NULL) || (resp_cap < 3U))
    {
        return make_status(resp, resp_cap, 0xFFU, MOEPCB_OTA_STATUS_BAD_ARG);
    }

    op = req[0];

    switch (op)
    {
    case MOEPCB_OTA_OP_INFO:
    {
        moepcb_boot_meta_t meta;
        uint8_t meta_valid = MoEPCB_BootMetaLoad(ctx->flash, &meta);
        if (resp_cap < 21U)
        {
            return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_BAD_ARG);
        }
        resp[0] = MOEPCB_OTA_RSP_MAGIC;
        resp[1] = MOEPCB_OTA_STATUS_OK;
        resp[2] = op;
        resp[3] = MOEPCB_OTA_PROTO_VERSION;
        resp[4] = ctx->mode;
        resp[5] = ctx->board_id;
        resp[6] = meta_valid ? meta.state : MOEPCB_OTA_STATE_IDLE;
        put_u32_le(&resp[7], ctx->slot_size);
        put_u16_le(&resp[11], max_chunk);
        put_u32_le(&resp[13], ctx->written);
        put_u32_le(&resp[17], ctx->expected_size);
        return 21U;
    }

    case MOEPCB_OTA_OP_BEGIN:
    {
        uint8_t board_id;
        uint32_t image_size;
        uint32_t image_crc32;

        if ((req_len < 11U) || (resp_cap < 9U))
        {
            return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_BAD_ARG);
        }
        if (req[1] != MOEPCB_OTA_AUTH_MAGIC)
        {
            return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_BAD_ARG);
        }
        board_id    = req[2];
        image_size  = get_u32_le(&req[3]);
        image_crc32 = get_u32_le(&req[7]);

        if (board_id != ctx->board_id)
        {
            return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_BAD_BOARD);
        }
        if (image_size == 0U)
        {
            return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_BAD_ARG);
        }
        if (image_size > ctx->slot_size)
        {
            return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_TOO_LARGE);
        }

        ctx->active         = 1U;
        ctx->expected_size  = image_size;
        ctx->expected_crc32 = image_crc32;
        ctx->written        = 0U;
        ctx->erased_end     = 0U;
        ctx->page_buf_base  = 0xFFFFFFFFU;
        ctx->page_buf_len   = 0U;

        resp[0] = MOEPCB_OTA_RSP_MAGIC;
        resp[1] = MOEPCB_OTA_STATUS_OK;
        resp[2] = op;
        put_u16_le(&resp[3], max_chunk);
        put_u32_le(&resp[5], ctx->slot_size);
        return 9U;
    }

    case MOEPCB_OTA_OP_DATA:
    {
        uint32_t offset;
        uint8_t len;
        const uint8_t *data;
        uint32_t i;

        if ((ctx->active == 0U))
        {
            return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_NOT_ACTIVE);
        }
        if ((req_len < 6U) || (resp_cap < 7U))
        {
            return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_BAD_ARG);
        }
        offset = get_u32_le(&req[1]);
        len    = req[5];
        data   = &req[6];

        if ((len == 0U) ||
            ((uint16_t)len > max_chunk) ||
            ((uint16_t)(6U + len) > req_len) ||
            ((offset & 3U) != 0U) ||
            (offset > ctx->expected_size) ||
            ((uint32_t)len > (ctx->expected_size - offset)))
        {
            return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_BAD_ARG);
        }

        /* Non-final chunks must be 4-byte aligned in length so word programming
         * never splits a word across two packets. */
        if (((offset + len) < ctx->expected_size) && ((len & 3U) != 0U))
        {
            return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_BAD_ARG);
        }

        /* Idempotent retry for retransmitted packets (e.g. BLE retries): if the
         * bytes are already received, compare against RAM buffer (if still
         * staged) or flash (if already flushed). */
        if ((offset + len) <= ctx->written)
        {
            uint8_t verify_buf[128];
            if (len > (uint8_t)sizeof(verify_buf))
            {
                return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_FLASH_ERR);
            }
            for (i = 0U; i < len; ++i)
            {
                uint32_t pos = offset + i;
                uint8_t got;
                if ((ctx->page_buf_base != 0xFFFFFFFFU) &&
                    (pos >= ctx->page_buf_base) &&
                    (pos < (ctx->page_buf_base + ctx->page_buf_len)))
                {
                    got = ctx->page_buf[pos - ctx->page_buf_base];
                }
                else
                {
                    if (ctx->flash->read(ctx->target_base + pos, &got, 1U) != 0)
                    {
                        return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_FLASH_ERR);
                    }
                }
                verify_buf[i] = got;
            }
            for (i = 0U; i < len; ++i)
            {
                if (verify_buf[i] != data[i])
                {
                    return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_BAD_OFFSET);
                }
            }
            resp[0] = MOEPCB_OTA_RSP_MAGIC;
            resp[1] = MOEPCB_OTA_STATUS_OK;
            resp[2] = op;
            put_u32_le(&resp[3], ctx->written);
            return 7U;
        }

        if (offset != ctx->written)
        {
            return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_BAD_OFFSET);
        }

        /* Buffer incoming bytes into 256 B page_buf; flush each full 256 B page
         * with one FLASH_ProgramPage_Fast() call. */
        {
            uint32_t rem = len;
            uint32_t src_off = 0U;
            while (rem > 0U)
            {
                uint32_t cur = offset + src_off;
                uint32_t space;
                uint32_t copy;

                if (ctx->page_buf_base == 0xFFFFFFFFU)
                {
                    ctx->page_buf_base = cur & ~0xFFU;
                    ctx->page_buf_len  = 0U;
                }
                space = 256U - (uint32_t)ctx->page_buf_len;
                copy = (rem < space) ? rem : space;
                for (i = 0U; i < copy; ++i)
                {
                    ctx->page_buf[ctx->page_buf_len + i] = data[src_off + i];
                }
                ctx->page_buf_len = (uint16_t)(ctx->page_buf_len + copy);
                src_off += copy;
                rem -= copy;

                if (ctx->page_buf_len == 256U)
                {
                    if (ota_flush_page_buf(ctx) != 0)
                    {
                        return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_FLASH_ERR);
                    }
                }
            }
        }

        ctx->written += len;

        resp[0] = MOEPCB_OTA_RSP_MAGIC;
        resp[1] = MOEPCB_OTA_STATUS_OK;
        resp[2] = op;
        put_u32_le(&resp[3], ctx->written);
        return 7U;
    }

    case MOEPCB_OTA_OP_COMMIT:
    {
        uint32_t image_size;
        uint32_t image_crc32;
        uint32_t actual_crc;
        uint32_t first_word = 0xFFFFFFFFU;
        moepcb_boot_meta_t meta;

        if (ctx->active == 0U)
        {
            return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_NOT_ACTIVE);
        }
        if ((req_len < 9U) || (resp_cap < 7U))
        {
            return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_BAD_ARG);
        }
        image_size  = get_u32_le(&req[1]);
        image_crc32 = get_u32_le(&req[5]);

        if ((image_size != ctx->expected_size) ||
            (image_size != ctx->written) ||
            (image_crc32 != ctx->expected_crc32))
        {
            return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_BAD_ARG);
        }

        /* Flush the final partial 256 B page before CRC check. */
        if (ota_flush_page_buf(ctx) != 0)
        {
            ctx->active = 0U;
            return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_FLASH_ERR);
        }

        if ((ctx->flash->read(ctx->target_base, (uint8_t *)&first_word, 4U) != 0) ||
            (first_word == 0xFFFFFFFFU) || (first_word == 0x00000000U))
        {
            ctx->active = 0U;
            return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_BAD_IMAGE);
        }

        actual_crc = MoEPCB_Crc32Flash(ctx->flash, ctx->target_base, image_size);
        if (actual_crc != image_crc32)
        {
            ctx->active = 0U;
            resp[0] = MOEPCB_OTA_RSP_MAGIC;
            resp[1] = MOEPCB_OTA_STATUS_CRC_MISMATCH;
            resp[2] = op;
            put_u32_le(&resp[3], actual_crc);
            return 7U;
        }

        (void)MoEPCB_BootMetaLoad(ctx->flash, &meta);
        meta.board_id    = ctx->board_id;
        meta.image_size  = image_size;
        meta.image_crc32 = image_crc32;
        meta.attempts    = 0U;
        if (ctx->mode == MOEPCB_OTA_MODE_BOOTLOADER)
        {
            meta.state = MOEPCB_OTA_STATE_CONFIRMED;
            meta.sequence += 1U;
        }
        else
        {
            meta.state = MOEPCB_OTA_STATE_PENDING;
        }

        if (!MoEPCB_BootMetaSave(ctx->flash, &meta))
        {
            ctx->active = 0U;
            return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_FLASH_ERR);
        }

        ctx->active = 0U;
        resp[0] = MOEPCB_OTA_RSP_MAGIC;
        resp[1] = MOEPCB_OTA_STATUS_OK;
        resp[2] = op;
        put_u32_le(&resp[3], actual_crc);
        return 7U;
    }

    case MOEPCB_OTA_OP_ABORT:
        ctx->active         = 0U;
        ctx->written        = 0U;
        ctx->expected_size  = 0U;
        ctx->expected_crc32 = 0U;
        ctx->erased_end     = 0U;
        ctx->page_buf_base  = 0xFFFFFFFFU;
        ctx->page_buf_len   = 0U;
        return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_OK);

    case MOEPCB_OTA_OP_REBOOT:
    {
        uint8_t mode;
        if ((req_len < 3U) || (resp_cap < 4U) || (req[1] != MOEPCB_OTA_AUTH_MAGIC))
        {
            return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_BAD_ARG);
        }
        mode = req[2];
        if (mode > 1U)
        {
            return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_BAD_ARG);
        }
        ctx->reboot_pending = (mode == 1U) ? 2U : 1U;
        resp[0] = MOEPCB_OTA_RSP_MAGIC;
        resp[1] = MOEPCB_OTA_STATUS_OK;
        resp[2] = op;
        resp[3] = mode;
        return 4U;
    }

    default:
        return make_status(resp, resp_cap, op, MOEPCB_OTA_STATUS_UNKNOWN_OP);
    }
}

/* ---- Global singleton & hardware reboot ---------------------------------- */

static moepcb_ota_ctx_t g_ota_ctx;

moepcb_ota_ctx_t *MoEPCB_OtaGlobal(void)
{
    return &g_ota_ctx;
}

#if !defined(MOEPCB_OTA_HOST_TEST)

void MoEPCB_OtaGlobalInit(uint8_t mode)
{
    MoEPCB_OtaInit(&g_ota_ctx, MoEPCB_BootDefaultFlashOps(), mode, MOEPCB_THIS_BOARD_ID);
}

void MoEPCB_BootExecuteReboot(uint8_t to_dfu)
{
    moepcb_boot_mailbox_t *mb = (moepcb_boot_mailbox_t *)MOEPCB_BOOT_MAILBOX_ADDR;
    if (to_dfu != 0U)
    {
        mb->magic     = MOEPCB_BOOT_MAILBOX_DFU;
        mb->magic_inv = MOEPCB_BOOT_MAILBOX_DFU_INV;
        mb->arg0      = 0U;
        mb->arg1      = 0U;
    }
    else
    {
        mb->magic     = 0U;
        mb->magic_inv = 0U;
    }
    NVIC_SystemReset();
    while (1)
    {
    }
}

#endif /* !MOEPCB_OTA_HOST_TEST */
