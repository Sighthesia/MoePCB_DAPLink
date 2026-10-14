#include "moepcb_ble_wch.h"

/*
 * The WCH package is now present outside Git and passes check-ble-sdk. The
 * runtime API binding is still intentionally fail-closed in this module until
 * its clock, MAC, heap, IRQ, and GATT lifecycle are implemented and reviewed.
 * The queue and lifecycle behavior remains host-testable.
 */

static volatile moepcb_ble_state_t g_state = MOEPCB_BLE_OFFLINE;
static volatile int32_t g_last_error;
static volatile uint32_t g_error_count;
static volatile uint32_t g_dropped_event_count;
static volatile uint32_t g_connection_generation;
static volatile uint16_t g_queue_head;
static volatile uint16_t g_queue_tail;
static uint16_t g_retry_calls;
static moepcb_ble_wch_event_callback_t g_event_callback;
static moepcb_ble_wch_event_t g_event_queue[MOEPCB_BLE_EVENT_QUEUE_DEPTH];

static void copy_event(moepcb_ble_wch_event_t *destination,
                       const moepcb_ble_wch_event_t *source)
{
    uint16_t index;

    destination->type = source->type;
    destination->status = source->status;
    destination->connection_handle = source->connection_handle;
    destination->data_len = source->data_len;
    for (index = 0U; index < MOEPCB_BLE_EVENT_PAYLOAD_MAX; index++)
    {
        destination->data[index] = source->data[index];
    }
}

static uint16_t queue_next(uint16_t index)
{
    index++;
    if (index >= MOEPCB_BLE_EVENT_QUEUE_DEPTH)
    {
        index = 0U;
    }
    return index;
}

static void record_error(int32_t error)
{
    g_last_error = error;
    g_error_count++;
}

static int fail_initialization(void)
{
    g_state = MOEPCB_BLE_ERROR;
    g_retry_calls = 0U;
    record_error(MOEPCB_BLE_WCH_INIT_BLOCKED);
    return MOEPCB_BLE_WCH_INIT_BLOCKED;
}

int MoEPCB_BleWchInit(void)
{
    g_state = MOEPCB_BLE_INITIALIZING;
    g_last_error = 0;
    g_retry_calls = 0U;

#ifdef MOEPCB_BLE_RUNTIME
    if (MoEPCB_BleWchRuntimeInit() == 0)
    {
        g_state = (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_PERIPHERAL)
                      ? MOEPCB_BLE_ADVERTISING
                      : MOEPCB_BLE_SCANNING;
        return 0;
    }
#endif
    /*
     * BLOCKED: do not add RTC/LSI, BLE clock, MAC, MEM_BUF, IRQ or library
     * calls until the runtime adapter is implemented and reviewed. Returning
     * is deliberate: USB DAP/LED code must remain serviceable.
     */
    return fail_initialization();
}

int MoEPCB_BleWchQueueEventFromIsr(const moepcb_ble_wch_event_t *event)
{
    uint16_t next;

    if (event == 0)
    {
        record_error(-3);
        return -1;
    }
    if (event->data_len > MOEPCB_BLE_EVENT_PAYLOAD_MAX)
    {
        record_error(-4);
        return -1;
    }

    next = queue_next(g_queue_head);
    if (next == g_queue_tail)
    {
        g_dropped_event_count++;
        record_error(-5);
        return -1;
    }

    /* Single producer (IRQ) / single consumer (main loop) queue boundary. */
    copy_event(&g_event_queue[g_queue_head], event);
    g_queue_head = next;
    return 0;
}

void MoEPCB_BleWchSetEventCallback(moepcb_ble_wch_event_callback_t callback)
{
    g_event_callback = callback;
}

static void apply_event_state(const moepcb_ble_wch_event_t *event)
{
    switch ((moepcb_ble_event_type_t)event->type)
    {
        case MOEPCB_BLE_EVENT_ADVERTISING:
            g_state = MOEPCB_BLE_ADVERTISING;
            break;
        case MOEPCB_BLE_EVENT_SCANNING:
            g_state = MOEPCB_BLE_SCANNING;
            break;
        case MOEPCB_BLE_EVENT_CONNECTING:
            g_state = MOEPCB_BLE_CONNECTING;
            break;
        case MOEPCB_BLE_EVENT_CONNECTED:
            g_state = MOEPCB_BLE_CONNECTED;
            g_connection_generation++;
            break;
        case MOEPCB_BLE_EVENT_DISCONNECTED:
#if (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_PERIPHERAL)
            g_state = MOEPCB_BLE_ADVERTISING;
#elif (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_CENTRAL)
            g_state = MOEPCB_BLE_SCANNING;
#else
            g_state = MOEPCB_BLE_OFFLINE;
#endif
            break;
        case MOEPCB_BLE_EVENT_ERROR:
            g_state = MOEPCB_BLE_ERROR;
            record_error(event->status != 0U ? (int32_t)event->status : -6);
            break;
        case MOEPCB_BLE_EVENT_RX_DATA:
        case MOEPCB_BLE_EVENT_TX_COMPLETE:
        case MOEPCB_BLE_EVENT_NONE:
            break;
        default:
            record_error(-7);
            break;
    }
}

void MoEPCB_BleWchService(uint16_t budget)
{
    uint16_t processed = 0U;

#ifdef MOEPCB_BLE_RUNTIME
    MoEPCB_BleWchRuntimeService();
#endif

    if (g_state == MOEPCB_BLE_ERROR)
    {
        if (g_retry_calls < MOEPCB_BLE_INIT_RETRY_BACKOFF_CALLS)
        {
            g_retry_calls++;
        }
        else
        {
            (void)MoEPCB_BleWchInit();
        }
    }

    while ((processed < budget) && (g_queue_tail != g_queue_head))
    {
        moepcb_ble_wch_event_t event;

        copy_event(&event, &g_event_queue[g_queue_tail]);
        g_queue_tail = queue_next(g_queue_tail);
        apply_event_state(&event);
        if (g_event_callback != 0)
        {
            g_event_callback(&event);
        }
        processed++;
    }
}

moepcb_ble_state_t MoEPCB_BleWchState(void)
{
    return g_state;
}

uint32_t MoEPCB_BleWchErrorCount(void)
{
    return g_error_count;
}

uint32_t MoEPCB_BleWchConnectionGeneration(void)
{
    return g_connection_generation;
}

uint32_t MoEPCB_BleWchDroppedEventCount(void)
{
    return g_dropped_event_count;
}

int32_t MoEPCB_BleWchLastError(void)
{
    return g_last_error;
}
