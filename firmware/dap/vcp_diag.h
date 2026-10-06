/* vcp_diag.h - host-side driver for the vcp_diag.c self report.
 *
 * The report rides the serial port this firmware has already proven works, so
 * reading it needs no oscilloscope. See dap/vcp_diag.c for why each field is
 * there and what each combination means.
 *
 * REIMU_CDC_DIAG only.
 */
#ifdef REIMU_CDC_DIAG

#ifndef REIMU_VCP_DIAG_H
#define REIMU_VCP_DIAG_H

#include "ch32v20x.h"

/* Build one report and queue it on the serial port. Rate limited by main-loop
 * pass count, not by a clock: see the note in vcp_diag.c. */
extern void VCP_Diag_Run(void);

#endif /* REIMU_VCP_DIAG_H */
#endif /* REIMU_CDC_DIAG */