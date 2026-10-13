#include "moepcb_ble_wch.h"

/*
 * Project-owned link-boundary entry point.  It intentionally does not call
 * undocumented WCH APIs.  The BLE target remains gated until a supplied SDK,
 * reviewed adapter binding and confirmed BLE linker layout exist.
 */
int main(void)
{
    (void)MoEPCB_BleWchInit();
    for (;;)
    {
        MoEPCB_BleWchService((uint16_t)MOEPCB_BLE_SERVICE_BUDGET);
    }
}
