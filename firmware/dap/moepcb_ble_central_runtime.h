#ifndef MOEPCB_BLE_CENTRAL_RUNTIME_H
#define MOEPCB_BLE_CENTRAL_RUNTIME_H

#include <stdint.h>

/*
 * WCH V1.4 Central-role binding for the project-owned Central state machine
 * (moepcb_ble_central.c).  This is the radio half the state machine documents
 * as "SDK-bound": scan start/re-arm, link establishment, GATT client
 * discovery, MTU/CCCD setup, NUS RX notifications and NUS TX writes.
 *
 * The module owns its own TMOS task so the Peripheral runtime task in
 * moepcb_ble_wch_runtime.c stays untouched: GAP events, GATT messages and the
 * timers all address this task.  It is compiled only by the Central runtime
 * target (-DMOEPCB_BLE_ROLE=MOEPCB_BLE_ROLE_CENTRAL).
 *
 * Sequencing (load-bearing, from the vendor CentPeri/Central examples):
 *   BLE_LibInit + TMOS timer -> GAPRole_CentralInit()
 *   -> this init: GATT_InitClient, GATT_RegisterForInd, GGS/GATTServApp,
 *      bond parameters, then queue the start event
 *   -> GAPRole_CentralStartDevice()
 *   -> GAP_DEVICE_INIT_DONE_EVENT / fallback timer
 *   -> GAPRole_CentralStartDiscovery()
 *   -> GAP_DEVICE_INFO_EVENT with the NUS UUID + MoEPCB name
 *   -> GAPRole_CentralEstablishLink()
 *   -> GATT_DiscPrimaryServiceByUUID -> GATT_DiscAllChars ->
 *      GATT_DiscAllCharDescs -> write CCCD
 *   -> READY (the project state machine's MoEPCB_BleCentralConnected())
 *
 * Read it back over CMSIS-DAP vendor command 0x80/0x1D (15 u32):
 *
 *   python3 firmware/tools/ble_diag_read.py --central
 */

/* Status words use this sentinel until the step is actually attempted; a
 * bStatus_t is one byte wide, so a real status can never collide with it. */
#define MOEPCB_BLE_CENTRAL_RUNTIME_NOT_ATTEMPTED 0xFFFFFFFFUL

/* Number of u32 words published by the vendor readout (magic + 15 * 4 = 61
 * bytes, still inside one 64-byte CMSIS-DAP packet). */
#define MOEPCB_BLE_CENTRAL_RUNTIME_DIAG_COUNT 15U

enum {
    MOEPCB_BLE_CENTRAL_DIAG_TASK = 0,       /* TMOS task id, or sentinel     */
    MOEPCB_BLE_CENTRAL_DIAG_START,          /* GAPRole_CentralStartDevice()  */
    MOEPCB_BLE_CENTRAL_DIAG_SCAN,           /* last CentralStartDiscovery()  */
    MOEPCB_BLE_CENTRAL_DIAG_INIT_DONE,      /* GAP_DEVICE_INIT_DONE_EVENT    */
    MOEPCB_BLE_CENTRAL_DIAG_DEVICE_INFO,    /* GAP_DEVICE_INFO_EVENT         */
    MOEPCB_BLE_CENTRAL_DIAG_DISCOVERY,      /* GAP_DEVICE_DISCOVERY_EVENT    */
    MOEPCB_BLE_CENTRAL_DIAG_MATCHES,        /* NUS UUID + name matches       */
    MOEPCB_BLE_CENTRAL_DIAG_CONNECT_TRIES,  /* CentralEstablishLink calls    */
    MOEPCB_BLE_CENTRAL_DIAG_CONNECTED,      /* successful links              */
    MOEPCB_BLE_CENTRAL_DIAG_CONNECT_FAILED, /* create-link failures          */
    MOEPCB_BLE_CENTRAL_DIAG_TERMINATED,     /* link-terminated events        */
    MOEPCB_BLE_CENTRAL_DIAG_GATT_ERRORS,    /* ATT_ERROR_RSP total           */
    MOEPCB_BLE_CENTRAL_DIAG_NOTIFY,         /* NUS notifications received    */
    MOEPCB_BLE_CENTRAL_DIAG_MTU,            /* negotiated ATT MTU            */
    MOEPCB_BLE_CENTRAL_DIAG_STATE,          /* moepcb_ble_central_state_t    */
};

/*
 * Initialize the Central role binding.  Call after GAPRole_CentralInit() and
 * after the TMOS timer is running.  Returns 0 when the start event was queued,
 * -1 when the task or a stack registration failed (the status words say
 * which).  Failures never spin: the USB/DAP side stays serviceable.
 */
int MoEPCB_BleCentralRuntimeInit(void);

/* One word of the readout; out-of-range indexes return 0. */
uint32_t MoEPCB_BleCentralRuntimeDiag(uint8_t index);

/* Last RSSI reported by the Central role (0 until the first read completes). */
int8_t MoEPCB_BleCentralRuntimeRssi(void);

#endif /* MOEPCB_BLE_CENTRAL_RUNTIME_H */
