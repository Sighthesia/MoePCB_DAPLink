/* vcp_push_test.h - see dap/vcp_push_test.c.
 *
 * REIMU_CDC_PUSH_TEST only.
 */
#ifdef REIMU_CDC_PUSH_TEST

#ifndef REIMU_VCP_PUSH_TEST_H
#define REIMU_VCP_PUSH_TEST_H

#include "ch32v20x.h"

/* Push one PUSH-prefixed frame if enough service passes have gone by. Drains the
 * host's writes into a sink so the RX ring never backs up. */
extern void VCP_Push_Test_Run(void);

#endif /* REIMU_VCP_PUSH_TEST_H */
#endif /* REIMU_CDC_PUSH_TEST */