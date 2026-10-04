# 烧录流程（STM32H750 target）

> 当前状态见 `docs/CURRENT_STATE.md`。本文件只讲**怎么烧、怎么判成功**。

- 最后实测：2026-10-04

---

## 1. 前置条件

| # | 条件 | 检查方式 |
|---|---|---|
| 1 | 无残留 openocd/pyocd 进程 | `ps -eo pid,comm,args \| grep -Ei "openocd\|pyocd"` 必须为空 |
| 2 | 探针 serial 用 `pyocd list` 现场取 | 不要写死 Horco 的 ID（插拔会变） |
| 3 | 一次只有一块探针的 SWD 线接在 target | 见 `docs/PROBES.md` |
| 4 | 烧录固件用 `-O connect_mode=attach` / `adapter speed 100` | 见下方命令 |
| 5 | 目标是 STM32H750VBT6 | `DPIDR=0x6BA02477`，`0x5C001000=0x20036450` |

---

## 2. ELF 身份

⚠️ **该 ELF 不在本仓库。** 本仓库 `firmware/build/*.elf` 全部是 CH32V208（RISC-V）产物，与 target 无关。

```
路径   /home/Sighthesia/0_Files/Producing/Hardware/MCU/STM32/
       STM32H750VBT6_NUEDC-arm-controller/build/MinSizeRel/STM32H750VBT6_NUEDC.elf
大小   407396 bytes
sha256 d1a898016da97f31e06786daec3705a4a3d7992f3d1a958715dcd34b453c8e6f
reset  0x08000004 = 0x0800F761
镜像   0x08000000 .. 0x080142C0 = 82944 bytes = 81 pages
```

同名 ELF 在目标工程下有 4 个变体，**只有 `arm-controller/build/MinSizeRel` 的 reset 向量是 `0x0800F761`**。其余三个分别是 `0x0800e9e5` / `0x0800a395` / `0x08008e79`，不要混用。

---

## 3. OpenOCD 烧录

```bash
timeout -k 10 180 openocd -d4 -s /usr/share/openocd/scripts \
  -f interface/cmsis-dap.cfg -c "adapter serial 0123456789" \
  -c "transport select swd" -f target/stm32h7x.cfg -c "adapter speed 100" \
  -c "gdb_port disabled" -c "tcl_port disabled" -c "telnet_port disabled" \
  -c "init" -c "program /home/Sighthesia/0_Files/Producing/Hardware/MCU/STM32/STM32H750VBT6_NUEDC-arm-controller/build/MinSizeRel/STM32H750VBT6_NUEDC.elf verify reset exit"
```

`adapter serial 0123456789` **必须写**，否则 OpenOCD 会自动挑第一块探针。

**成功判据（按顺序全部要出现）**：

```
Info : Using CMSIS-DAPv2 interface with VID:PID=0x1a86:0x8019, serial=0123456789
Info : SWD DPIDR 0x6ba02477
Info : [stm32h7x.cpu0] Cortex-M7 r1p1 processor detected
User : ** Programming Started **
Info : stm32x_probe(): Bank (0) size is 128 kb, base address is 0x08000000
User : ** Programming Finished **
User : ** Verify Started **
User : ** Verified OK **
User : ** Resetting Target **
```

判据强度：`Verified OK` 才算完成。**仅读到 DPIDR 不算成功。** 2026-10-04 实测 RC=0，0 Error / 0 Warning。

---

## 4. pyOCD 烧录

### 4.1 验证写入能力（推荐）

```bash
timeout -k 10 180 pyocd load -e chip -O connect_mode=attach \
  --probe 0123456789 --target stm32h750xx --freq 100000 \
  /home/Sighthesia/0_Files/Producing/Hardware/MCU/STM32/STM32H750VBT6_NUEDC-arm-controller/build/MinSizeRel/STM32H750VBT6_NUEDC.elf
```

**成功判据**：

```
I Erased chip, programmed 82944 bytes (81 pages), identical 0 bytes (0 pages) at 2.05 kB/s
```

三个数字都要看：`Erased chip`（真擦除）、`programmed` **非零**、`identical 0 bytes`（没有页被跳过）。

### 4.2 ⚠️ 默认行为不是写入

```bash
# 去掉 -e chip
timeout -k 10 180 pyocd load -O connect_mode=attach --probe 0123456789 \
  --target stm32h750xx --freq 100000 <ELF>
```

输出：

```
I Erased 0 bytes (0 sectors), programmed 0 bytes (0 pages), identical 82944 bytes (81 pages) at 7.14 kB/s
```

**`identical` 表示目标内容本就与镜像相同，pyocd 跳过了擦除与编程。**
这只证明**校验**能力，**不能判定写入能力**。要测写入必须用 `-e chip`。

> 历史文档把这条 `identical` 记成「烧录校验通过」，属于误判 —— 它从未写入过任何字节。

### 4.3 相关选项

`pyocd load --help`（0.45.1）：

| 选项 | 说明 |
|---|---|
| `-e, --erase {auto,chip,sector}` | 擦除方式，默认 `sector` |
| `--trust-crc` | 按页 CRC 跳过已匹配页。**不要加**，否则连校验都不算 |
| `--no-reset` | 禁止烧完复位 |
| `--verify` | **该版本不存在此选项**，校验是内建默认行为 |

---

## 5. 烧录后确认

```bash
timeout -k 10 90 pyocd cmd -u 0123456789 -t stm32h750xx -f 100000 -M attach \
  -c "read32 0x08000000 16" -c "read32 0xE000EDFC 4"
```

期望：

```
08000000:  20020000 0800f761 0800ec11 0800ec13
e000edfc:  01000000
```

- 向量表须与 ELF `.isr_vector` 逐位一致
- `DHCSR` 的 `S_HALT`(bit17)=0 表示 target 未停在 halt

> 用 `attach` 模式做只读复查，不要用会 halt 的模式。

---

## 6. 参数说明

| 参数 | 不加会怎样 |
|---|---|
| `-O connect_mode=attach` / pyocd 默认 `halt` | pyocd 先 `safe_reset_and_halt()`，其 `assert` 在本探针的 nRESET 通路上不满足 → AssertionError |
| `--freq 100000` / `adapter speed 100` | 历史记录：跑几秒后 `No ACK` / `FAULT ACK`。**该上限本轮未复测** |
| `adapter serial <id>` | OpenOCD 自动挑第一块探针，可能挑到没接 SWD 线的那块 |
| `-e chip`（仅 pyocd） | 只校验不写入，见 4.2 |

---

## 7. 未覆盖的路径

- 首次烧入**与当前不同**的镜像（`-e chip` 已在同镜像上验证过，中断恢复未验证）
- `-e sector` / `-e auto` 的行为
- `--trust-crc` 的行为
- 200 kHz 及以上时钟

以上均未验证，不要假设可用。