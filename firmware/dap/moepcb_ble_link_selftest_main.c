#include "moepcb_ble_wch.h"
#include "wchble.h"

/* Required by the WCH scheduler glue. The runtime adapter owns the storage
 * and assigns the library's LLE_IRQLibHandler address during initialization. */
extern uint32_t g_LLE_IRQLibHandlerLocation;

/*
 * Link-boundary entry point. It references the reviewed WCH V1.4 API without
 * initializing radio hardware; runtime initialization remains a later task.
 */
static int ble_link_contract_probe(void)
{
    static void (*const process)(void) = TMOS_SystemProcess;
    static bStatus_t (*const init)(bleConfig_t *) = BLE_LibInit;
    static tmosTaskID (*const register_task)(pTaskEventHandlerFn) = TMOS_ProcessEventRegister;
    static void (*const irq_handler)(void) = LLE_IRQLibHandler;

    return (process != 0 && init != 0 && register_task != 0 && irq_handler != 0) ? 0 : 1;
}

int main(void)
{
    if (ble_link_contract_probe() != 0)
    {
        for (;;)
        {
        }
    }
    (void)MoEPCB_BleWchInit();
    for (;;)
    {
        MoEPCB_BleWchService((uint16_t)MOEPCB_BLE_SERVICE_BUDGET);
    }
}
