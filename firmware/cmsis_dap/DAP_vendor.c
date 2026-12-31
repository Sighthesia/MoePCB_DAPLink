/*
 * Copyright (c) 2013-2017 ARM Limited. All rights reserved.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Licensed under the Apache License, Version 2.0 (the License); you may
 * not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an AS IS BASIS, WITHOUT
 * WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * ----------------------------------------------------------------------
 *
 * $Date:        1. December 2017
 * $Revision:    V2.0.0
 *
 * Project:      CMSIS-DAP Source
 * Title:        DAP_vendor.c CMSIS-DAP Vendor Commands
 *
 *---------------------------------------------------------------------------*/

#include "DAP_config.h"
#include "DAP.h"
#include "moepcb_fault_report.h"
#include "config_store.h"
#include "led_animation.h"
#ifdef MOEPCB_NEARBY
#include "moepcb_nearby.h"
#endif
#include "panel_key.h"
#include "touch_input.h"
#include "key_input.h"
#include "moepcb_control.h"
#ifdef MOEPCB_OTA_ENABLE
#include "moepcb_ota.h"
#endif

/* Touch telemetry is present only in the runtime image. Keep these weak so
 * every other image that shares DAP_vendor.c still links without pulling the
 * ADC touch driver in. */
extern uint16_t Touch_Input_Baseline(uint8_t pad) __attribute__((weak));
extern uint16_t Touch_Input_Raw(uint8_t pad) __attribute__((weak));
extern int32_t Touch_Input_Delta(uint8_t pad) __attribute__((weak));
extern uint8_t Touch_Input_Active(uint8_t pad) __attribute__((weak));
extern uint8_t Touch_Input_Pressed(uint8_t pad) __attribute__((weak));

/* 丢包计数器由 USB 运行时实现（firmware/dap/usb_dap_native_runtime.c），
 * 但本文件被 usb-hsi-probe 等**不带运行时**的目标共用，直接 include 会链接失败。
 * 用弱符号：不带运行时的目标链接时取地址 0，报 0，与「没丢过包」不可区分 ——
 * 但那些目标本来就不跑 USB DAP，判据只在运行镜像上有意义。 */
extern uint32_t DAP_Native_Runtime_GetDroppedRequests(void) __attribute__((weak));
extern uint32_t DAP_Native_Runtime_GetDroppedResponses(void) __attribute__((weak));

/* BLE 启动遥测只在带 WCH BLE runtime 的镜像里存在（firmware/dap/moepcb_ble_wch_runtime.c）。
 * 同样用弱符号：纯 USB 镜像链接时取地址 0，应答里 flags=0。
 * 声明要与 moepcb_ble_wch.h 里的原型一致，所以这里不用 include（那个头会把
 * BLE 编译边界拖进来），只重复原型。 */
extern uint8_t MoEPCB_BleWchDiagStage(void) __attribute__((weak));
extern int32_t MoEPCB_BleWchDiagDetail(void) __attribute__((weak));
extern uint32_t MoEPCB_BleWchDiagUpdates(void) __attribute__((weak));
extern int32_t MoEPCB_BleWchState(void) __attribute__((weak)); /* moepcb_ble_state_t */
/* 链路计数器由 wireless link 模块提供（moepcb_wireless_link.c）。 */
extern uint32_t MoEPCB_WirelessLinkDiag(uint8_t index) __attribute__((weak));
/* 对端扫描遥测只在 observe 镜像里存在（moepcb_ble_peerscan.c）。 */
extern uint32_t MoEPCB_BlePeerScanDiag(uint8_t index) __attribute__((weak));
/* Central 角色 discovery/GATT 绑定只在 central 镜像里存在
 * （moepcb_ble_central_runtime.c）。 */
extern uint32_t MoEPCB_BleCentralRuntimeDiag(uint8_t index) __attribute__((weak));
/* 板间会话计数器（moepcb_peer_link.c），peripheral/central 镜像都有。 */
extern uint32_t MoEPCB_PeerLinkDiag(uint8_t index) __attribute__((weak));
extern void MoEPCB_PeerLinkRequestWink(void) __attribute__((weak));
extern void LED_Animation_DebugPixels(uint8_t *out18) __attribute__((weak));

/* Crash/hang record (firmware/dap/moepcb_fault_report.c). Same weak-symbol
 * arrangement: images that do not carry the record module answer with a
 * single 0 byte instead of a payload. */
extern uint32_t MoEPCB_FaultReportSnapshot(uint8_t *out) __attribute__((weak));
extern void MoEPCB_FaultReportRequestClear(void) __attribute__((weak));

static uint8_t ble_diag_available(void)
{
    return (MoEPCB_BleWchDiagStage != 0) && (MoEPCB_BleWchDiagDetail != 0) &&
           (MoEPCB_BleWchDiagUpdates != 0) && (MoEPCB_BleWchState != 0);
}

/* 响应用 12 字节固定长度，首字节是 magic，主机端按 magic 定位（见
 * firmware/tools/ble_diag_read.py），这样即使传输层多插长度字节也能解。
 *   [0]  0x5A magic
 *   [1]  stage            最后进入的初始化阶段码
 *   [2]  flags            bit0 = BLE runtime 存在
 *   [3]  state            MoEPCB_BleWchState()（0=OFFLINE..6=ERROR）
 *   [4..7]  detail        int32 LE，该阶段被拒绝的原始返回码
 *   [8..11] updates       uint32 LE，记录过多少次阶段码 */
static void ble_diag_snapshot(uint8_t *response)
{
    int32_t detail = 0;
    uint32_t updates = 0U;
    uint8_t stage = 0U;
    uint8_t state = 0U;
    uint8_t flags = 0U;

    if (ble_diag_available())
    {
        stage = MoEPCB_BleWchDiagStage();
        detail = MoEPCB_BleWchDiagDetail();
        state = (uint8_t)MoEPCB_BleWchState();
        updates = MoEPCB_BleWchDiagUpdates();
        flags = 0x01U;
    }
    response[0] = 0x5AU;
    response[1] = stage;
    response[2] = flags;
    response[3] = state;
    response[4] = (uint8_t)((uint32_t)detail & 0xFFU);
    response[5] = (uint8_t)(((uint32_t)detail >> 8) & 0xFFU);
    response[6] = (uint8_t)(((uint32_t)detail >> 16) & 0xFFU);
    response[7] = (uint8_t)(((uint32_t)detail >> 24) & 0xFFU);
    response[8] = (uint8_t)(updates & 0xFFU);
    response[9] = (uint8_t)((updates >> 8) & 0xFFU);
    response[10] = (uint8_t)((updates >> 16) & 0xFFU);
    response[11] = (uint8_t)((updates >> 24) & 0xFFU);
}

static uint32_t dap_drop_count(uint32_t (*fn)(void))
{
    return (fn != 0) ? fn() : 0U;
}

//**************************************************************************************************
/**
\defgroup DAP_Vendor_Adapt_gr Adapt Vendor Commands
\ingroup DAP_Vendor_gr
@{

The file DAP_vendor.c provides template source code for extension of a Debug Unit with
Vendor Commands. Copy this file to the project folder of the Debug Unit and add the
file to the MDK-ARM project under the file group Configuration.
*/

/** Process DAP Vendor Command and prepare Response Data
\param request   pointer to request data
\param response  pointer to response data
\return          number of bytes in response (lower 16 bits)
                 number of bytes in request (upper 16 bits)
*/
/* --- 本板自证用：SWDIO 引脚状态诊断（2026-10-02 加） --------------------
 *
 * 为什么需要它：目标在我们的探针上一次都没有接管过总线（应答窗口里 SWDIO 被拉低
 * 0 / 1371 个样本，而 XRDAP 参考探针是 449 / 894）。请求帧、时钟、线复位都已核对
 * 正确，剩下的唯一疑点是**周转期间 SWDIO 到底有没有真的变成高阻输入**。
 *
 * 为什么必须用固件自证而不是从外面量：`SWJ_Sequence` 只有 SET/CLR，
 * `SWD_Transfer` 的释放只持续几个时钟，目标不驱动时线上就没有边沿。
 * 而释放态与推挽态的**电平**都是 3.3 V，从外面分不开 —— 只有**边沿**能分开：
 *   推挽     -> ns 级上升沿
 *   40k 上拉 + 10M 探头 + ~20pF -> tau ≈ 0.8 µs
 * 三个数量级的差别，一眼可辨。要看到边沿，就得让引脚在释放态停留足够久，
 * 而这只有固件自己能做到。
 *
 * 命令格式：[0x80, 子命令, 参数...]
 *   0x00 RELEASE          释放 SWDIO（输入 + 内部上拉）并**保持**，跨 USB 包不恢复
 *   0x01 READ             读回 CFGLR / CFGHR / INDR / ODR 并解出 nibble 与电平
 *   0x02 RESTORE          收回推挽（DAP_SWD_SLEW_BITS）
 *   0x03 DRIVE_HIGH       推挽驱高
 *   0x04 DRIVE_LOW        推挽驱低
 *   0x05 LOW_THEN_RELEASE 参数 = 低电平保持微秒数（uint16 LE）。
 *                         固件自己产生那条上升沿，示波器只需抓这一个沿的形状
 *
 * 应答：[0x80, 子命令回显, ...负载...]
 *   0x11 TOUCH_SNAPSHOT 读三路 baseline/raw/delta/active/pressed
 */

#define SWDIO_DIAG_RELEASE          0x00U
#define SWDIO_DIAG_READ             0x01U
#define SWDIO_DIAG_RESTORE          0x02U
#define SWDIO_DIAG_DRIVE_HIGH       0x03U
#define SWDIO_DIAG_DRIVE_LOW        0x04U
#define SWDIO_DIAG_LOW_THEN_RELEASE 0x05U
#define SWDIO_DIAG_REF_RELEASE      0x06U   /* 参照脚 PA9(H1.2)：配置成输入+上拉并保持 */
#define SWDIO_DIAG_REF_READ         0x07U   /* 参照脚寄存器读回 */
#define SWDIO_DIAG_REF_LOW_RELEASE  0x08U   /* 参照脚：驱低 N us 后释放，固件自造上升沿 */
#define SWDIO_DIAG_REF_DRIVE_LOW    0x09U   /* 参照脚：推挽驱低 */
#define SWDIO_DIAG_REF_DRIVE_HIGH   0x0AU   /* 参照脚：推挽驱高 —— 用来判「针插对了没有」和「R6 贴了没有」 */
#define SWDIO_DIAG_SET_SAMPLE       0x0BU   /* 设 SWDIO 采样偏移（下降沿后的短延时）*/
#define SWDIO_DIAG_GET_SAMPLE       0x0CU   /* 读回当前采样偏移 */
#define SWDIO_DIAG_FILL_START       0x0DU   /* 开启自持续流量（主循环里发，不经 USB） */
#define SWDIO_DIAG_FILL_STOP        0x0EU   /* 停止 */
#define SWDIO_DIAG_FILL_STATUS      0x0FU   /* 读回发了多少次 + 最近一次 ACK */
#define SWDIO_DIAG_DROP_STATUS      0x10U   /* 读回请求/响应丢包计数 —— 改 DAP_PACKET_COUNT 的判据 */
#define TOUCH_DIAG_SNAPSHOT          0x11U   /* 读三路触摸遥测快照 */
#define BLE_DIAG_STAGE               0x12U   /* 读 BLE 启动阶段码（见 moepcb_ble_wch.h） */
#define BLE_FAULT_RECORD             0x13U   /* 读崩溃/卡死记录（见 moepcb_fault_report.h） */
#define BLE_FAULT_RECORD_CLEAR       0x14U   /* 清记录并重启回正常路径 */
#define BLE_DIAG_LINK_STATS          0x15U   /* 读链路/传输计数器（见 moepcb_wireless_link.c） */
#define BLE_DIAG_PEER_SCAN           0x16U   /* 读对端扫描遥测（见 moepcb_ble_peerscan.c） */
#define BLE_DIAG_CENTRAL             0x1DU   /* 读 Central discovery/GATT 遥测 */
#define BLE_DIAG_PEER_LINK           0x1EU   /* 读板间会话计数器 */
#define BLE_PEER_WINK                0x1FU   /* 触发一次板间 WINK（无需触摸） */
#define LED_SYNC_PIXELS              0x20U   /* 被动读取实际 RGB（不触发活动灯） */
#define BLE_DIAG_SYNC                0x21U   /* 读板间帧同步状态/offset/delay/frame */
#define CONFIG_DIAG_READ             0x17U   /* 读断电记忆页原始字节（见 config_store.h） */
#define CONFIG_DIAG_WRITE            0x18U   /* 强制写一次并回报两个 flash 状态码 */
#define CONFIG_DIAG_REGS             0x19U   /* 读 FLASH->STATR/CTLR（等待前/后） */
#define CONFIG_DIAG_STATE            0x1AU   /* 保存计数器 + 内存中的实时设置 */
#define LED_DIAG_STATE               0x1BU   /* 灯效渲染实时值（见 led_animation.h） */
#define KEY_DIAG_CLEAR_LATCHES       0x1CU   /* 清按键锁存（配合 0x1B 用） */
#define MOEPCB_DEVICE_ID             0x22U   /* 读取六字节工厂设备标识 */
#define MOEPCB_LED_CONTROL           0x23U   /* 临时设置图案/亮度/定位 */

static uint8_t touch_diag_available(void)
{
  return (Touch_Input_Baseline != 0) &&
         (Touch_Input_Raw != 0) &&
         (Touch_Input_Delta != 0) &&
         (Touch_Input_Active != 0) &&
         (Touch_Input_Pressed != 0);
}

static void touch_diag_put_u16(uint8_t **out, uint16_t value)
{
  *(*out)++ = (uint8_t)(value & 0xFFU);
  *(*out)++ = (uint8_t)((value >> 8) & 0xFFU);
}

static void touch_diag_put_s16(uint8_t **out, int32_t value)
{
  if (value > 32767) value = 32767;
  if (value < -32768) value = -32768;
  touch_diag_put_u16(out, (uint16_t)(int16_t)value);
}

static void touch_diag_snapshot(uint8_t *response)
{
  uint8_t pad;
  uint8_t *out = response;

  *out++ = touch_diag_available() ? 1U : 0U;
  *out++ = 3U;
  for (pad = 0U; pad < 3U; ++pad)
  {
    if (touch_diag_available())
    {
      touch_diag_put_u16(&out, Touch_Input_Baseline(pad));
      touch_diag_put_u16(&out, Touch_Input_Raw(pad));
      touch_diag_put_s16(&out, Touch_Input_Delta(pad));
      *out++ = Touch_Input_Active(pad);
      *out++ = Touch_Input_Pressed(pad);
    }
    else
    {
      touch_diag_put_u16(&out, 0U);
      touch_diag_put_u16(&out, 0U);
      touch_diag_put_s16(&out, 0);
      *out++ = 0U;
      *out++ = 0U;
    }
  }
}

/* 自持续流量状态。
 *
 * ## 为什么必须有这个
 *
 * 实测单次 DAP_Transfer 的 USB 往返是 **16.15 ms**，而一次 SWD 传送在线上只有
 * 436 us（46 个时钟 x 9.47 us @105.6 kHz）。**总线占用率 2.7%。**
 * 示波器的导出切片只有窗口的一半，5 ms 的切片只能罩住约 19% 的周期，
 * 实测连续三次抓取全都只框到 9 个时钟（46 个被截断后的样子）。
 *
 * 降低占用率要改固件里的固定开销，**但刷机期间没有 SWD 流量可抓** —— 死锁。
 * 所以改成：主机发一条命令开启，之后**主循环自己不停地发**，
 * 不经过 USB，占用率接近 100%，抓取窗口里必然有完整传送。
 *
 * 注意这只改主循环，不碰 USB 状态机，也不碰 DAP 命令层。
 */
static volatile uint32_t swdio_fill_active = 0U;
static volatile uint32_t swdio_fill_count  = 0U;
static volatile uint8_t  swdio_fill_last_ack = 0xFFU;

/* 反复投递式读 DPIDR：0x02 投递读 offset 0x00，0x0E 取回。
 * ACK 不为 OK 时 DAP.c:821 会 break，所以线上每次只有第一个 op 真的发了
 * （实测 response[1] = 0），一次循环 = 一个 46 时钟的传送。 */
void DAP_Vendor_Fill_Service(void);

void DAP_Vendor_Fill_Service(void)
{
    static const uint8_t req[] = { ID_DAP_Transfer, 0x00U, 0x02U,
                                   0x02U /* DP 读 offset 0x00 = DPIDR，投递 */,
                                   0x0EU /* DP 读 offset 0x0C = RDBUFF，取回 */ };
    uint8_t resp[8];

    if (!swdio_fill_active) {
        return;
    }
    if (DAP_Data.debug_port != DAP_PORT_SWD) {
        DAP_Data.debug_port = DAP_PORT_SWD;
        PORT_SWD_SETUP();
    }
    DAP_ExecuteCommand(req, resp);
    swdio_fill_last_ack = resp[2] & 0x07U;
    swdio_fill_count++;
}

/* 参照脚 PA9：R6(100R) -> H1.2，运行固件从不碰它（只有独立的针脚映射镜像 h1_pinmap_main.c
 * 用过）。它和 SWDIO 走的是同一种路（100R 串联电阻 + 排针 + 线），
 * 所以拿它当「CH32V20x 的内部上拉到底有多快」的参照。 */
#define REF_GPIO     GPIOA
#define REF_PIN      GPIO_Pin_9
#define REF_PIN_NUM  9U
#define REF_SHIFT    (REF_PIN_NUM * 4U)   /* pin 9 在 CFGLR（0-7），但 9>7 —— 实际要 -8，见下 */
#define REF_SHIFT_C  (((REF_PIN_NUM) < 8U) ? ((REF_PIN_NUM) * 4U) : (((REF_PIN_NUM) - 8U) * 4U))
__STATIC_FORCEINLINE volatile uint32_t *ref_cfg_reg(void) {
  return ((REF_PIN_NUM) < 8U) ? &GPIOA->CFGLR : &GPIOA->CFGHR;
}

#define SWDIO_DIAG_STATE_RELEASED   0x00U
#define SWDIO_DIAG_STATE_DRIVEN     0x01U

/* 释放态由哪一步造成的，写在这里是为了让 READ 的输出能说明「谁释放的」。
 * 0 = 本诊断命令释放的，1 = SWD_Transfer 的周转释放的。 */
static uint8_t swdio_diag_released_by_diag = 0U;

/* 忙等微秒。CPU_CLOCK 是配置里的系统主频，用于把延时换算成循环数。
 * 只用于产生一条干净的上升沿，精度不重要。 */
extern volatile uint32_t SWDIO_SAMPLE_OFFSET;

static void swdio_diag_delay_us(uint32_t us) {
  volatile uint32_t n;
  while (us--) {
    n = (CPU_CLOCK / 12000000U);
    while (n--) { __NOP(); }
  }
}

static void swdio_diag_report(uint8_t *response) {
  uint32_t cfglr = SWDIO_GPIO->CFGLR;
  uint32_t cfghr = SWDIO_GPIO->CFGHR;
  uint32_t indr  = SWDIO_GPIO->INDR;
  uint32_t outdr = SWDIO_GPIO->OUTDR;
  uint32_t clk_shift = ((SWCLK_PIN_NUM < 8U) ? SWCLK_PIN_NUM : (SWCLK_PIN_NUM - 8U)) * 4U;
  volatile uint32_t *clk_cfg = (SWCLK_PIN_NUM < 8U) ? &SWCLK_GPIO->CFGLR : &SWCLK_GPIO->CFGHR;

  response[0] = swdio_diag_released_by_diag;             /* 谁释放的：0=诊断命令 1=SWD_Transfer */
  response[1] = (uint8_t)((cfghr >> SWDIO_CFG_SHIFT()) & 0xFU);  /* SWDIO 的 CFG nibble */
  response[2] = (uint8_t)((*clk_cfg >> clk_shift) & 0xFU);       /* SWCLK 的 CFG nibble */
  response[3] = (uint8_t)((indr  & SWDIO_PIN) ? 1U : 0U);       /* SWDIO 实际电平 */
  response[4] = (uint8_t)((indr  & SWCLK_PIN) ? 1U : 0U);       /* SWCLK 实际电平 */
  response[5] = (uint8_t)((outdr & SWDIO_PIN) ? 1U : 0U);       /* OUTDR 位 = 上拉/下拉方向 */
  response[6] = (uint8_t)(cfglr & 0xFFU);
  response[7] = (uint8_t)((cfglr >> 8) & 0xFFU);
  response[8] = (uint8_t)(cfghr & 0xFFU);
  response[9] = (uint8_t)((cfghr >> 8) & 0xFFU);
  response[10] = (uint8_t)(indr & 0xFFU);
  response[11] = (uint8_t)((indr >> 8) & 0xFFU);
  response[12] = (uint8_t)(outdr & 0xFFU);
  response[13] = (uint8_t)((outdr >> 8) & 0xFFU);
}

static void ref_release(void) {
  /* 与 PIN_SWDIO_OUT_DISABLE() 完全同构，只是换到 PA9。
   * 顺序也一样：先 BSHR 把 ODR 置 1（选上拉），再改 CFG nibble 成 0x8。 */
  REF_GPIO->BSHR = REF_PIN;
  volatile uint32_t *c = ref_cfg_reg();
  *c = (*c & ~(0xFUL << REF_SHIFT_C)) | (0x8UL << REF_SHIFT_C);
}

static void ref_drive_low(void) {
  volatile uint32_t *c = ref_cfg_reg();
  *c = (*c & ~(0xFUL << REF_SHIFT_C)) | (0x3UL << REF_SHIFT_C); /* 推挽 */
  REF_GPIO->BCR = REF_PIN;
}

static void ref_drive_high(void) {
  volatile uint32_t *c = ref_cfg_reg();
  *c = (*c & ~(0xFUL << REF_SHIFT_C)) | (0x3UL << REF_SHIFT_C); /* 推挽 */
  REF_GPIO->BSHR = REF_PIN;
}

static void ref_report(uint8_t *response) {
  uint32_t indr = GPIOA->INDR;
  uint32_t outdr = GPIOA->OUTDR;
  response[0] = (uint8_t)((*ref_cfg_reg() >> REF_SHIFT_C) & 0xFU);
  response[1] = (uint8_t)((indr & REF_PIN) ? 1U : 0U);
  response[2] = (uint8_t)((outdr & REF_PIN) ? 1U : 0U);
}

uint32_t DAP_ProcessVendorCommand(const uint8_t *request, uint8_t *response) {
  uint32_t num = (1U << 16) | 1U;
  uint8_t  sub;

  *response++ = *request;        // copy Command ID
  /* 子命令在字节 1。此刻 request 仍指向字节 0（`*response++ = *request` 不动指针，
   * 推进发生在下面的 `switch (*request++)`），所以必须按位置取 request[1]。
   * 写成 `sub = *request` 或 `sub = request[0]` 都会拿到命令 ID 自己（0x80），
   * 内层 switch 落 default 应答 ID_DAP_Invalid —— 现象是回 `80 ff`。 */
  sub = request[1];

  switch (*request++) {          // first byte in request is Command ID
    case ID_DAP_Vendor0:
      switch (sub) {
        case SWDIO_DIAG_RELEASE:
          num += 1U << 16;
          PIN_SWDIO_OUT_DISABLE();
          swdio_diag_released_by_diag = 1U;
          *response++ = SWDIO_DIAG_STATE_RELEASED;
          num++;
          break;

        case SWDIO_DIAG_READ:
          num += 1U << 16;
          swdio_diag_report(response);
          response += 14U;
          num += 14U;
          break;

        case SWDIO_DIAG_RESTORE:
          num += 1U << 16;
          PIN_SWDIO_OUT_ENABLE();
          swdio_diag_released_by_diag = 0U;
          *response++ = SWDIO_DIAG_STATE_DRIVEN;
          num++;
          break;

        case SWDIO_DIAG_DRIVE_HIGH:
          num += 1U << 16;
          PIN_SWDIO_OUT_ENABLE();
          PIN_SWDIO_OUT(1U);
          swdio_diag_released_by_diag = 0U;
          *response++ = SWDIO_DIAG_STATE_DRIVEN;
          num++;
          break;

        case SWDIO_DIAG_DRIVE_LOW:
          num += 1U << 16;
          PIN_SWDIO_OUT_ENABLE();
          PIN_SWDIO_OUT(0U);
          swdio_diag_released_by_diag = 0U;
          *response++ = SWDIO_DIAG_STATE_DRIVEN;
          num++;
          break;

        case SWDIO_DIAG_LOW_THEN_RELEASE:
          num += 3U << 16;
          {
            /* request 布局：[0]=命令ID(0x80) [1]=子命令 [2]=保持低字节 [3]=保持高字节。
             * 之前写成 request[0]|request[1]<<8，读到的是 0x80|(子命令<<8)，
             * 于是 edge 实际保持 1408 us、ref-edge(50) 实际保持 2176 us ——
             * 现象是「示波器窗口里只有下降沿，释放发生在窗口之外」。 */
            uint32_t us = (uint32_t)request[2] | ((uint32_t)request[3] << 8);
            if (us == 0U) us = 200U;
            PIN_SWDIO_OUT_ENABLE();
            PIN_SWDIO_OUT(0U);
            swdio_diag_delay_us(us);
            PIN_SWDIO_OUT_DISABLE();
            swdio_diag_released_by_diag = 1U;
          }
          *response++ = SWDIO_DIAG_STATE_RELEASED;
          num++;
          break;

        case SWDIO_DIAG_REF_RELEASE:
          num += 1U << 16;
          RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);
          ref_release();
          *response++ = 0U;
          num++;
          break;

        case SWDIO_DIAG_REF_READ:
          num += 1U << 16;
          ref_report(response);
          response += 3U;
          num += 3U;
          break;

        case SWDIO_DIAG_REF_LOW_RELEASE:
          num += 3U << 16;
          {
            /* request 布局：[0]=命令ID(0x80) [1]=子命令 [2]=保持低字节 [3]=保持高字节。
             * 之前写成 request[0]|request[1]<<8，读到的是 0x80|(子命令<<8)，
             * 于是 edge 实际保持 1408 us、ref-edge(50) 实际保持 2176 us ——
             * 现象是「示波器窗口里只有下降沿，释放发生在窗口之外」。 */
            uint32_t us = (uint32_t)request[2] | ((uint32_t)request[3] << 8);
            if (us == 0U) us = 200U;
            RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);
            ref_drive_low();
            swdio_diag_delay_us(us);
            ref_release();
          }
          *response++ = 0U;
          num++;
          break;

        case SWDIO_DIAG_REF_DRIVE_HIGH:
          num += 1U << 16;
          RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);
          ref_drive_high();
          *response++ = 0U;
          num++;
          break;

        case SWDIO_DIAG_REF_DRIVE_LOW:
          num += 1U << 16;
          RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);
          ref_drive_low();
          *response++ = 0U;
          num++;
          break;

        case SWDIO_DIAG_SET_SAMPLE:
          num += 5U << 16;
          SWDIO_SAMPLE_OFFSET = (uint32_t)request[1] |
                                ((uint32_t)request[2] << 8) |
                                ((uint32_t)request[3] << 16) |
                                ((uint32_t)request[4] << 24);
          response[0] = (uint8_t)(SWDIO_SAMPLE_OFFSET & 0xFFU);
          response[1] = (uint8_t)((SWDIO_SAMPLE_OFFSET >> 8) & 0xFFU);
          response[2] = (uint8_t)((SWDIO_SAMPLE_OFFSET >> 16) & 0xFFU);
          response[3] = (uint8_t)((SWDIO_SAMPLE_OFFSET >> 24) & 0xFFU);
          response += 4U;
          num += 4U;
          break;

        case SWDIO_DIAG_FILL_START:
          num += 2U << 16;
          /* 先配好 SWD：主循环里的自持续流量不走 DAP_Connect，
           * 所以这里把时钟和周转一次性设好。 */
          RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_GPIOB, ENABLE);
          {
            static const uint8_t clk[] = { ID_DAP_SWJ_Clock,
                                           0x40U, 0x86U, 0x01U, 0x00U }; /* 100 kHz */
            static const uint8_t cfg[] = { ID_DAP_SWD_Configure, 0x00U };
            uint8_t r2[4];
            DAP_Data.debug_port = DAP_PORT_SWD;
            PORT_SWD_SETUP();
            DAP_ExecuteCommand(clk, r2);
            DAP_ExecuteCommand(cfg, r2);
          }
          swdio_fill_count  = 0U;
          swdio_fill_active = 1U;
          response[0] = 1U;
          response[1] = 0U;
          response += 2U;
          num += 2U;
          break;

        case SWDIO_DIAG_FILL_STOP:
          num += 1U << 16;
          swdio_fill_active = 0U;
          *response++ = 0U;
          num++;
          break;

        case SWDIO_DIAG_FILL_STATUS:
          num += 6U << 16;
          response[0] = (uint8_t)(swdio_fill_active ? 1U : 0U);
          response[1] = (uint8_t)(swdio_fill_last_ack & 0x07U);
          response[2] = (uint8_t)(swdio_fill_count & 0xFFU);
          response[3] = (uint8_t)((swdio_fill_count >> 8) & 0xFFU);
          response[4] = (uint8_t)((swdio_fill_count >> 16) & 0xFFU);
          response[5] = (uint8_t)((swdio_fill_count >> 24) & 0xFFU);
          response += 6U;
          num += 6U;
          break;

        case SWDIO_DIAG_GET_SAMPLE:
          num += 1U << 16;
          *response++ = (uint8_t)(SWDIO_SAMPLE_OFFSET & 0xFFU);
          *response++ = (uint8_t)((SWDIO_SAMPLE_OFFSET >> 8) & 0xFFU);
          num += 2U;
          break;

        case SWDIO_DIAG_DROP_STATUS:
          /* 读回三个丢包计数器。改 DAP_PACKET_COUNT 时唯一的判据就是这个：
           * 声明的流水线深度如果超出实际吃下的量，会真丢包，
           * 那比慢更糟。跑一轮 openocd 之后这里必须是 0。
           * 纯寄存器读，不经 SWD 传输，SWD 已坏时照样能问。 */
          num += 8U << 16;
          {
            uint32_t dr = dap_drop_count(DAP_Native_Runtime_GetDroppedRequests);
            uint32_t dd = dap_drop_count(DAP_Native_Runtime_GetDroppedResponses);
            response[0] = (uint8_t)(dr & 0xFFU);
            response[1] = (uint8_t)((dr >> 8) & 0xFFU);
            response[2] = (uint8_t)((dr >> 16) & 0xFFU);
            response[3] = (uint8_t)((dr >> 24) & 0xFFU);
            response[4] = (uint8_t)(dd & 0xFFU);
            response[5] = (uint8_t)((dd >> 8) & 0xFFU);
            response[6] = (uint8_t)((dd >> 16) & 0xFFU);
            response[7] = (uint8_t)((dd >> 24) & 0xFFU);
          }
          response += 8U;
          num += 8U;
          break;

        case TOUCH_DIAG_SNAPSHOT:
          /* Response payload:
           *   [0]    available (1 in the runtime image)
           *   [1]    pad count (3)
           *   [2..]  per pad: baseline u16, raw u16, delta s16,
           *          active u8, pressed u8; all integers little-endian.
           * The 26-byte payload fits both the HID and bulk DAP packets. */
          num += 1U << 16;
          touch_diag_snapshot(response);
          response += 26U;
          num += 26U;
          break;

        case BLE_DIAG_STAGE:
          /* 纯寄存器读，不经 SWD，也不经 BLE 主循环 —— BLE 卡死时照样能问。
           * 布局见上面的 ble_diag_snapshot()。12 字节负载两个包型都装得下。 */
          num += 1U << 16;
          ble_diag_snapshot(response);
          response += 12U;
          num += 12U;
          break;

        case BLE_DIAG_LINK_STATS:
          /* 链路/传输计数器，用于判断「帧没到 parser」还是「响应没发出去」。
           * 负载：magic 0x5B + 15 个 u32 LE（索引表见
           * MoEPCB_WirelessLinkDiag()）。61 字节，仍在 64 字节包内。 */
          num += 1U << 16;
          if (MoEPCB_WirelessLinkDiag != 0)
          {
            uint8_t index;
            response[0] = 0x5BU;
            for (index = 0U; index < 15U; index++)
            {
              uint32_t value = MoEPCB_WirelessLinkDiag(index);
              response[1U + index * 4U] = (uint8_t)(value & 0xFFU);
              response[2U + index * 4U] = (uint8_t)((value >> 8) & 0xFFU);
              response[3U + index * 4U] = (uint8_t)((value >> 16) & 0xFFU);
              response[4U + index * 4U] = (uint8_t)((value >> 24) & 0xFFU);
            }
            response += 61U;
            num += 61U;
          }
          else
          {
            *response++ = 0U;
            num += 1U;
          }
          break;

        case BLE_DIAG_PEER_SCAN:
          /* 对端扫描（Central 角色 discovery）的状态与计数，用于回答
           * 「同一镜像能否既在广播/被连接、又收到对端广播」。负载：
           * magic 0x5C + 15 个 u32 LE（索引表见 moepcb_ble_peerscan.h）。
           * observe 镜像以外的镜像里
           * MoEPCB_BlePeerScanDiag() 为弱符号 0，回一个 0 字节。 */
          num += 1U << 16;
          if (MoEPCB_BlePeerScanDiag != 0)
          {
            uint8_t index;
            response[0] = 0x5CU;
            for (index = 0U; index < 15U; index++)
            {
              uint32_t value = MoEPCB_BlePeerScanDiag(index);
              response[1U + index * 4U] = (uint8_t)(value & 0xFFU);
              response[2U + index * 4U] = (uint8_t)((value >> 8) & 0xFFU);
              response[3U + index * 4U] = (uint8_t)((value >> 16) & 0xFFU);
              response[4U + index * 4U] = (uint8_t)((value >> 24) & 0xFFU);
            }
            response += 61U;
            num += 61U;
          }
          else
          {
            *response++ = 0U;
            num += 1U;
          }
          break;

        case BLE_DIAG_CENTRAL:
          /* Central 角色 discovery/GATT 绑定状态与计数，负载：
           * magic 0x5D + 15 个 u32 LE（索引表见
           * moepcb_ble_central_runtime.h）。非 central 镜像回一个 0 字节。 */
          num += 1U << 16;
          if (MoEPCB_BleCentralRuntimeDiag != 0)
          {
            uint8_t index;
            response[0] = 0x5DU;
            for (index = 0U; index < 15U; index++)
            {
              uint32_t value = MoEPCB_BleCentralRuntimeDiag(index);
              response[1U + index * 4U] = (uint8_t)(value & 0xFFU);
              response[2U + index * 4U] = (uint8_t)((value >> 8) & 0xFFU);
              response[3U + index * 4U] = (uint8_t)((value >> 16) & 0xFFU);
              response[4U + index * 4U] = (uint8_t)((value >> 24) & 0xFFU);
            }
            response += 61U;
            num += 61U;
          }
          else
          {
            *response++ = 0U;
            num += 1U;
          }
          break;

        case BLE_DIAG_PEER_LINK:
          /* 板间会话计数器，负载：magic 0x5E + 15 个 u32 LE（索引表见
           * moepcb_peer_link.c）。没有会话层的镜像回一个 0 字节。 */
          num += 1U << 16;
          if (MoEPCB_PeerLinkDiag != 0)
          {
            uint8_t index;
            response[0] = 0x5EU;
            for (index = 0U; index < 15U; index++)
            {
              uint32_t value = MoEPCB_PeerLinkDiag(index);
              response[1U + index * 4U] = (uint8_t)(value & 0xFFU);
              response[2U + index * 4U] = (uint8_t)((value >> 8) & 0xFFU);
              response[3U + index * 4U] = (uint8_t)((value >> 16) & 0xFFU);
              response[4U + index * 4U] = (uint8_t)((value >> 24) & 0xFFU);
            }
            response += 61U;
            num += 61U;
          }
          else
          {
            *response++ = 0U;
            num += 1U;
          }
          break;

        case BLE_PEER_WINK:
          /* 触发一次板间 WINK，用于无人接触焊盘时验收交互链路。
           * 负载 1 字节：1 = 已排入，0 = 本镜像没有会话层。 */
          num += 1U << 16;
          if (MoEPCB_PeerLinkRequestWink != 0)
          {
            MoEPCB_PeerLinkRequestWink();
            *response++ = 1U;
          }
          else
          {
            *response++ = 0U;
          }
          num += 1U;
          break;

        case BLE_FAULT_RECORD:
          /* 复位后仍可读的崩溃/卡死记录（.noinit，见 moepcb_fault_report.h）。
           * 负载 40 字节，布局：
           *   magic, kind, fingerprint, mcause, mepc, mtval  u32 LE
           *   heartbeat, stage, boots, resets                 u32 LE
           * 记录没被写过（或本镜像不带记录模块）时回一个 0 字节。
           * 同样纯内存读，不进 BLE 路径：正是「主循环死了」时唯一能问的东西。 */
          num += 1U << 16;
          {
            uint32_t n = 0U;
            if (MoEPCB_FaultReportSnapshot != 0)
            {
              n = MoEPCB_FaultReportSnapshot(response);
              if (n > MOEPCB_FAULT_PAYLOAD_LEN)
              {
                n = (uint32_t)MOEPCB_FAULT_PAYLOAD_LEN;
              }
            }
            if (n == 0U)
            {
              response[0] = 0U;
              n = 1U;
            }
            response += n;
            num += n;
          }
          break;

        case BLE_FAULT_RECORD_CLEAR:
          /* 只置标志：真正的清记录+重启在主循环里做，否则应答还没发出去
           * 板子就已经复位了。应答 [0x80, 1] 表示请求已被接受。 */
          num += 1U << 16;
          if (MoEPCB_FaultReportRequestClear != 0)
          {
            MoEPCB_FaultReportRequestClear();
            *response++ = 1U;
          }
          else
          {
            *response++ = 0U;
          }
          num++;
          break;

        case CONFIG_DIAG_READ:
          /* 断电记忆页的原始 24 字节。判读见 firmware/tools/CONFIG_STORE.md：
           * 全 0xFF = 从没写进去；magic 对但 CRC 错 = 写了一半；
           * 读得通 = 写进去了，问题在别处。 */
          num += 1U << 16;
          {
            uint8_t raw[24];
            uint32_t n = Config_Store_RawRead(raw, (uint32_t)sizeof(raw));
            uint32_t index;

            for (index = 0U; index < n; ++index)
            {
              response[index] = raw[index];
            }
            response += n;
            num += n;
          }
          break;

        case CONFIG_DIAG_WRITE:
          /* 强制擦+写一次，把「擦除被拒」和「编程被拒」分开回报。
           * 应答：[erase_status, program_status] 各一字节（0 = 成功），
           * 后接写后回读的 24 字节。 */
          num += 1U << 16;
          {
            uint32_t program_status = 0U;
            int32_t erase_status = Config_Store_ForceWrite(&program_status);
            uint8_t raw[24];
            uint32_t n = Config_Store_RawRead(raw, (uint32_t)sizeof(raw));
            uint32_t index;

            response[0] = (uint8_t)erase_status;
            response[1] = (uint8_t)program_status;
            for (index = 0U; index < n; ++index)
            {
              response[2U + index] = raw[index];
            }
            response += 2U + n;
            num += 2U + n;
          }
          break;

        case CONFIG_DIAG_REGS:
          /* FLASH->STATR / CTLR，等待前和等待后各一份，外加等待的返回值。
           * 判读：STATR bit0 = BSY。若等待前后 BSY 都是 1，说明标志真的卡住；
           * 若等待前 1、等待后 0 但返回 TIMEOUT，则是驱动自己的记账问题。 */
          num += 1U << 16;
          {
            uint32_t before[2] = { 0U, 0U };
            uint32_t after[3] = { 0U, 0U, 0U };
            uint8_t index;

            Config_Store_FlashRegs(before, after);
            for (index = 0U; index < 2U; ++index)
            {
              response[index] = (uint8_t)(before[index] & 0xFFU);
              response[2U + index] = (uint8_t)(after[index] & 0xFFU);
            }
            response[4] = (uint8_t)(after[2] & 0xFFU);
            response += 5U;
            num += 5U;
          }
          break;

        case KEY_DIAG_CLEAR_LATCHES:
          num += 1U << 16;
          Key_Input_DebugClearLatches();
          break;

#ifdef MOEPCB_NEARBY
        case 0x24U: /* Passive connectionless discovery telemetry. */
        {
          uint32_t values[] = {nearby.reports, nearby.updates, nearby.errors,
                               nearby.origin, LED_Animation_SyncMillis()};
          *response++ = 0x66;
          *response++ = nearby.role;
          *response++ = nearby.seen;
          *response++ = nearby.style;
          for (unsigned i = 0; i < 6; ++i)
            *response++ = nearby.seen ? nearby.peer[i] : 0;
          for (unsigned i = 0; i < 5; ++i)
            for (unsigned shift = 0; shift < 32; shift += 8)
              *response++ = (uint8_t)(values[i] >> shift);
          num += (1U << 16) | 30U;
          break;
        }
#endif
        case BLE_DIAG_SYNC:
          /* 同步状态：magic 0x61 + sync_state, offset(s32), delay(u32),
           * frame(u32)，共 17 字节。索引 15..18 见 moepcb_peer_link.h。 */
          num += 1U << 16;
          if (MoEPCB_PeerLinkDiag != 0)
          {
            uint8_t index;
            response[0] = 0x61U;
            for (index = 0U; index < 4U; index++)
            {
              uint32_t value = MoEPCB_PeerLinkDiag((uint8_t)(15U + index));
              response[1U + index * 4U] = (uint8_t)(value & 0xFFU);
              response[2U + index * 4U] = (uint8_t)((value >> 8) & 0xFFU);
              response[3U + index * 4U] = (uint8_t)((value >> 16) & 0xFFU);
              response[4U + index * 4U] = (uint8_t)((value >> 24) & 0xFFU);
            }
            response += 17U;
            num += 17U;
          }
          else
          {
            *response++ = 0U;
            num += 1U;
          }
          break;

        case LED_SYNC_PIXELS:
          /* Passive pixel sample for synchronized-frame acceptance. Unlike 0x1B,
           * this command carries only the six drawn RGB triples and its request
           * is filtered by DAP_Activity_Note(), so reading it does not alter the
           * pixels being measured. */
          num += 1U << 16;
          if (LED_Animation_DebugPixels != 0)
          {
            LED_Animation_DebugPixels(response);
            response += 18U;
            num += 18U;
#ifdef MOEPCB_LED_SYNC
            /* Preserve the RGB prefix. UINT32_MAX means no synced output. */
            uint32_t frame = LED_Animation_LastSyncFrame();
            *response++ = 0x62U;
            for (unsigned shift = 0; shift < 32; shift += 8)
                *response++ = (uint8_t)(frame >> shift);
            num += 5U;
#endif
          }
          else
          {
            *response++ = 0U;
            num += 1U;
          }
          break;

#ifdef MOEPCB_RUNTIME_DEVICE_ID
#ifdef MOEPCB_LED_SYNC
        case 0x28U: /* bounded RAM-only sequence */
          response[0] = 0x68;
          response[1] = (request[1] == 0xA5 && request[2] == 1) ?
              LED_Animation_WebSequence(request + 3) : 0;
          num += (53U << 16) | 2U;
          break;
        case 0x25U: /* local preferences */
        case 0x26U: /* compare and save */
        case 0x27U: /* end preview */
          Panel_Key_Web(request, response);
          num += ((sub == 0x26U ? 15U : 1U) << 16) | 13U;
          break;
#endif
        case MOEPCB_DEVICE_ID:
          MoEPCB_IdentityReply(response);
          num += (1U << 16) | 8U;
          break;

        case MOEPCB_LED_CONTROL:
          /* request now points at the subcommand, not the command ID. */
          MoEPCB_LightReply(request + 2, request[1] == 0xA5U, response);
          num += (6U << 16) | 4U;
          break;
#endif
#ifdef MOEPCB_OTA_ENABLE
        case 0x29U: /* Unified OTA firmware update (Slot B staging) */
        {
          uint16_t rsp_len = MoEPCB_OtaHandle(MoEPCB_OtaGlobal(),
                                              MOEPCB_OTA_USB_MAX_CHUNK,
                                              request + 1,
                                              62U,
                                              response,
                                              63U);
          num += (63U << 16) | (uint32_t)rsp_len;
          break;
        }
#endif

        case LED_DIAG_STATE:
          /* 「灯效不动」已经排查了五轮，每一轮都是靠宿主仿真论证代码正确，
           * 而宿主仿真只能证明代码对，证明不了板子在跑这份代码——两者的现象
           * 完全一样。这条命令直接把 LedUpdate() 真正读的那批变量取出来。
           * 负载 20 字节：0..13 见 led_animation.h 的 LED_Animation_DebugState，
           * 14..19 见 key_input.h 的 Key_Input_DebugState。 */
          num += 1U << 16;
          /* 低 16 位是应答长度，初值只有 1（echo 字节）。不在这里加上负载长度，
           * 传输层就只发回 1 字节，主机看到的是「echo 之后什么都没有」，和
           * 「命令不认识」一模一样 —— 正是这个漏加让 0x1B 看起来没实现。 */
          LED_Animation_DebugState(response);
          Key_Input_DebugState(response + 14);
          LED_Animation_DebugPixels(response + 20);
          Key_Input_DebugLatches(response + 38);
          /* Cleared only when the host asks (0x1C). Clearing on every read made
           * the two fields contradict each other in the very sample that
           * reported them, and threw away the one piece of evidence -- "the pin
           * was high at some point" -- that the whole latch exists to keep. */
          response += 42U;
          num += 42U;
          break;

        case CONFIG_DIAG_STATE:
          /* 「设置不落盘」有两种完全不同的原因：写路径根本没被调到，还是调到了但
           * 失败/被跳过。原始页面读不出这个区别，计数器可以。
           * 负载 12 字节：
           *   [0..3]   entered   Save() 被调用次数
           *   [4..7]   written   真正擦+编程的次数（越过“内容相同”判断）
           *   [8..11]  succeeded 其中成功的次数
           * 后接 8 字节：last_status, remember_enabled, pattern, brightness,
           * usb_personality, touch_locked, ble_advertising, 0。 */
          num += 1U << 16;
          {
            uint32_t entered = 0U;
            uint32_t written = 0U;
            uint32_t succeeded = 0U;
            uint32_t last_status = 0U;
            const cirno_config_t *live;
            uint8_t index;

            Config_Store_Counters(&entered, &written, &succeeded, &last_status);
            response[0]  = (uint8_t)(entered & 0xFFU);
            response[1]  = (uint8_t)((entered >> 8) & 0xFFU);
            response[2]  = (uint8_t)((entered >> 16) & 0xFFU);
            response[3]  = (uint8_t)((entered >> 24) & 0xFFU);
            response[4]  = (uint8_t)(written & 0xFFU);
            response[5]  = (uint8_t)((written >> 8) & 0xFFU);
            response[6]  = (uint8_t)((written >> 16) & 0xFFU);
            response[7]  = (uint8_t)((written >> 24) & 0xFFU);
            response[8]  = (uint8_t)(succeeded & 0xFFU);
            response[9]  = (uint8_t)((succeeded >> 8) & 0xFFU);
            response[10] = (uint8_t)((succeeded >> 16) & 0xFFU);
            response[11] = (uint8_t)((succeeded >> 24) & 0xFFU);

            live = Panel_Key_Settings();
            response[12] = (uint8_t)last_status;
            response[13] = (live != 0) ? live->remember_enabled : 0xFFU;
            response[14] = (live != 0) ? live->pattern : 0xFFU;
            response[15] = (live != 0) ? live->brightness : 0xFFU;
            response[16] = (live != 0) ? live->usb_personality : 0xFFU;
            response[17] = (live != 0) ? live->touch_locked : 0xFFU;
            response[18] = (live != 0) ? live->ble_advertising : 0xFFU;
            response[19] = (uint8_t)Panel_Key_SettingsLoaded();
            /* The live lock, which is NOT the same as settings.touch_locked:
             * the short press toggles the lock directly and only mirrors it into
             * the record when memory is on. Reporting the record field alone
             * makes a working button look dead. */
            response[20] = Touch_Input_Locked();
            response[21] = Panel_Key_MenuOpen();
            /* The key's own state. Without this, "the menu never opened" cannot
             * be told apart from "the button is not being read at all", and both
             * look like a broken save path from the page. */
            response[22] = Key_Input_Active();
            response[23] = (uint8_t)Panel_Key_LastAction();
            (void)index;
            response += 24U;
            num += 24U;
          }
          break;

        default:
          *response++ = ID_DAP_Invalid;
          num++;
          break;
      }
      break;

    case ID_DAP_Vendor1:  break;
    case ID_DAP_Vendor2:  break;
    case ID_DAP_Vendor3:  break;
    case ID_DAP_Vendor4:  break;
    case ID_DAP_Vendor5:  break;
    case ID_DAP_Vendor6:  break;
    case ID_DAP_Vendor7:  break;
    case ID_DAP_Vendor8:  break;
    case ID_DAP_Vendor9:  break;
    case ID_DAP_Vendor10: break;
    case ID_DAP_Vendor11: break;
    case ID_DAP_Vendor12: break;
    case ID_DAP_Vendor13: break;
    case ID_DAP_Vendor14: break;
    case ID_DAP_Vendor15: break;
    case ID_DAP_Vendor16: break;
    case ID_DAP_Vendor17: break;
    case ID_DAP_Vendor18: break;
    case ID_DAP_Vendor19: break;
    case ID_DAP_Vendor20: break;
    case ID_DAP_Vendor21: break;
    case ID_DAP_Vendor22: break;
    case ID_DAP_Vendor23: break;
    case ID_DAP_Vendor24: break;
    case ID_DAP_Vendor25: break;
    case ID_DAP_Vendor26: break;
    case ID_DAP_Vendor27: break;
    case ID_DAP_Vendor28: break;
    case ID_DAP_Vendor29: break;
    case ID_DAP_Vendor30: break;
    case ID_DAP_Vendor31: break;
  }

  return (num);
}

///@}
