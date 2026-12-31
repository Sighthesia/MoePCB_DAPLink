# Cirno Bootloader 上机验收结论（2026-12-31，已收尾）

> 状态：**已闭环并上机验收通过。** Cirno 真板运行 `cirno_factory_vcp.bin`（`5037133+dirty`），USB OTA 全量往返、DFU 恢复往返、搬运中断恢复与 BLE MTU=247 均已实测通过。

## 根因与修复

1. **向量表 LMA/VMA 不一致**：`Link_bootloader.ld` 原将 `ALIGN(1024)` 写在 section 头，仅对齐 VMA；改为 section 内 `. = ALIGN(1024);`。
2. **U-mode 跳转导致 App 起不来**：`SRC/Startup/startup_ch32v20x_D8W.S` 设置 `mstatus = 0x88`（`MPP=00`），`mret` 后 bootloader `main()` 落在 U-mode，直接 `jalr 0x4000` 后 App 在 `handle_reset` 首条 `csrw 0xbc0, t0` 即触发非法指令陷阱。`firmware/Makefile` 已切至 `EVT/EXAM/BLE/BackupUpgrade_IAP/Startup/startup_ch32v20x_D8W.S`（`mstatus = 0x1888`，`MPP=11`）。
3. **搬运期间未喂 `IWDG`**：App 启动的 4.0 s `IWDG` 在软复位后不停止。已在 `moepcb_boot_core.c` 的 `MoEPCB_Crc32Flash()`、`copy_slot_b_to_a()`、`hw_flash_program_page_fast()` 中加入 `IWDG->CTLR = 0xAAAAU`。
4. **USB OTA 提速**：新增 256 B `FLASH_ProgramPage_Fast` 与 `page_buf[256]` 暂存缓冲（`moepcb_ota.c`）。
5. **BLE 链路参数**：`moepcb_ble_wch_runtime.c` 调整为 `BLE_BUFF_MAX_LEN=251U`、`BLE_BUFF_NUM=8U`、`BLE_TX_NUM_EVENT=4U`、`BLE_MEMHEAP_SIZE=10K`，连接建立时请求 7.5–15 ms 间隔；`ota_flash.py` 增加 `_acquire_mtu()` 与非末片无应答写入。

## 实测结果（Cirno 真板）

| 项 | 结果 |
|---|---|
| USB 枚举 / pyOCD | ✅ `1a86:8019` `Cirno DAPLink`（4 接口，`3DF91C7A4EE0`） |
| DFU 往返 | ✅ `--enter-dfu` → `Cirno DAPLink Bootloader`（`boot-5037133+dirty`）→ `--reboot` → App |
| 搬运中断恢复 | ✅ 搬运被打断后 Slot B + `PENDING` 保留，刷入新 bootloader 后自动完成 B→A 并报 `State=CONFIRMED` |
| USB 全量 OTA | ✅ 208,736 B：**3m49s（0.88 KB/s）→ 12.94 s（~16 KB/s，提速 ~18.6×）**，搬运 + 重启 < 4 s |
| BLE NUS OTA | ✅ `--ble --info` 通，BlueZ 协商 `MTU=247`，10×128 B 从 15.01 s 降至 **6.83–7.61 s** |
| 宿主回归 | ✅ `test-bootloader-ota` 6/6 PASS |

## 后续可选项（非阻塞）

- Reimu 实板验证（已编过）。
- `web/` 端在有 `node_modules` 环境下完成 `npm run build` 及真机 WebHID / Web Bluetooth 验证。
- BLE 滑动窗口连发（当前单帧停等约 700 ms/包，全量约 18 min）。
