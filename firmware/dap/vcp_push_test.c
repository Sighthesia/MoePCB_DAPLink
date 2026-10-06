/* vcp_push_test.c - does the bridge push when nobody asked it to?
 *
 * The bisection so far has produced a contradiction:
 *
 *   bypass   pushes whatever the host wrote, then reads it back -> 9/10
 *   selftest unconditionally fills the USART1 TX ring            -> PA9 flat
 *   diag     unconditionally pushes its own 20-byte record       -> 0 bytes
 *
 * bypass and diag go through the identical path -- USB_CDC_PushTx() into the
 * class-layer TX ring, drained by USB_CDC_Service() onto EP6. The only
 * difference is *who supplies the bytes*: bypass takes them from the host's
 * write, diag from its own buffer. Since bypass works and diag does not, the
 * failure is either in the diag path specifically, or in the "push without a
 * preceding host write" shape in general.
 *
 * This image isolates that by making bypass periodic instead of reactive. Same
 * file, same call, same ring, same endpoint -- the single variable is whether a
 * host write happened first. It reads nothing and answers nothing:
 *
 *   bytes appear  -> pushing without a host write works, so the fault is inside
 *                    diag (its rate limiter, or something it touches)
 *   silence       -> pushing on a timer does not work at all, and the 9/10 from
 *                    bypass is entirely about the host-write round trip
 *
 * REIMU_CDC_PUSH_TEST only. Nothing else links this file.
 */
#ifdef REIMU_CDC_PUSH_TEST

#include "ch32v20x.h"
#include "usb_cdc_acm.h"
#include "vcp_diag.h"

#define PUSH_MAGIC0  0x50U
#define PUSH_MAGIC1  0x55U
#define PUSH_MAGIC2  0x53U
#define PUSH_MAGIC3  0x48U   /* "PUSH" */

/* One packet every N main-loop passes. The main loop is a tight spin, so this is
 * a bounded interval without depending on any timer -- and the whole point of
 * the image is to find out whether an untimed push works, so a rate limiter that
 * could itself be the bug would be a poor place to start. */
#define PUSH_PASSES  2000U

static uint8_t  frame[32];
static uint32_t passes;

static void build_frame(uint32_t seq)
{
    uint32_t i;

    frame[0] = PUSH_MAGIC0;
    frame[1] = PUSH_MAGIC1;
    frame[2] = PUSH_MAGIC2;
    frame[3] = PUSH_MAGIC3;
    for (i = 0; i < 24U; i++)
    {
        frame[4U + i] = (uint8_t)(i * 7U);
    }
    frame[28] = (uint8_t)(seq);
    frame[29] = (uint8_t)(seq >> 8);
    frame[30] = (uint8_t)(seq >> 16);
    frame[31] = (uint8_t)(seq >> 24);
}

void VCP_Push_Test_Run(void)
{
    static uint32_t seq;

    build_frame(seq++);

    /* Drain whatever the host sent anyway, so the endpoint direction and the
     * ring discipline are exercised exactly as they are in the working image.
     * The bytes are discarded: this test is about pushing, not echoing. */
    for (;;)
    {
        static uint8_t sink[64];
        uint16_t got = USB_CDC_RxTake(sink, sizeof(sink));
        if (got == 0U)
        {
            break;
        }
    }

    if (++passes < PUSH_PASSES)
    {
        return;
    }
    passes = 0U;

    (void)USB_CDC_PushTx(frame, sizeof(frame));
}

#endif /* REIMU_CDC_PUSH_TEST */